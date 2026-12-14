// Complete bottom-up chart, certified inside scorer, and Section 9 symbolic operations.
#include "gfc_engine.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <random>
#include <stdexcept>

namespace gfc {

namespace {

// Helper: interval multiply-add: dst += a * b (directed rounding)
inline void interval_add_mul(Interval& dst, const Interval& a, const Interval& b, mpfr_t tmp) {
    mpfr_mul(tmp, a.lo, b.lo, MPFR_RNDD);
    mpfr_add(dst.lo, dst.lo, tmp, MPFR_RNDD);
    mpfr_mul(tmp, a.hi, b.hi, MPFR_RNDU);
    mpfr_add(dst.hi, dst.hi, tmp, MPFR_RNDU);
}

inline void interval_add_mul3(Interval& dst, const Interval& a, const Interval& b, const Interval& c,
                              mpfr_t tmp1, mpfr_t tmp2) {
    mpfr_mul(tmp1, a.lo, b.lo, MPFR_RNDD);
    mpfr_mul(tmp2, tmp1, c.lo, MPFR_RNDD);
    mpfr_add(dst.lo, dst.lo, tmp2, MPFR_RNDD);

    mpfr_mul(tmp1, a.hi, b.hi, MPFR_RNDU);
    mpfr_mul(tmp2, tmp1, c.hi, MPFR_RNDU);
    mpfr_add(dst.hi, dst.hi, tmp2, MPFR_RNDU);
}

inline void interval_add(Interval& dst, const Interval& a) {
    mpfr_add(dst.lo, dst.lo, a.lo, MPFR_RNDD);
    mpfr_add(dst.hi, dst.hi, a.hi, MPFR_RNDU);
}

// Lexicographical comparison of preorder ground rule ID sequences for Viterbi tie-breaking.
void collect_preorder(const ParseNode& node, std::vector<uint32_t>& out) {
    out.push_back(node.rule_id);
    for (const auto& ch : node.children) collect_preorder(ch, out);
}

bool preorder_less(const ParseNode& a, const ParseNode& b) {
    std::vector<uint32_t> pa, pb;
    collect_preorder(a, pa);
    collect_preorder(b, pb);
    return pa < pb;
}

} // namespace

Engine::Engine(const Grammar& g) : g_(g), num_states_(g.num_states) {
    if (!g.validated) {
        throw std::logic_error("Engine requires a validated Grammar");
    }

    unary_rank_.assign(num_states_, 0);
    for (uint32_t i = 0; i < num_states_; ++i) {
        unary_rank_[g_.unary_topo[i]] = i;
    }

    downward_.resize(num_states_);
    upward_unary_.resize(num_states_);
    upward_binary_.resize(num_states_);
    is_lexical_only_.assign(num_states_, 1);
    trie_rules_.emplace_back(); // root node 0

    rule_prob_.reserve(g_.rules.size());
    rule_log_prob_.resize(g_.rules.size());

    mpfr_t num, den;
    mpfr_inits2(128, num, den, (mpfr_ptr)nullptr);

    for (uint32_t k = 0; k < g_.rules.size(); ++k) {
        const GroundRule& r = g_.rules[k];
        downward_[r.parent].push_back(k);

        Interval iv(128);
        mpfr_set_ui(num, r.weight, MPFR_RNDD);
        mpfr_set_ui(den, g_.weight_sum[r.parent], MPFR_RNDU);
        mpfr_div(iv.lo, num, den, MPFR_RNDD);
        mpfr_set_ui(num, r.weight, MPFR_RNDU);
        mpfr_set_ui(den, g_.weight_sum[r.parent], MPFR_RNDD);
        mpfr_div(iv.hi, num, den, MPFR_RNDU);
        rule_prob_.push_back(iv);
        rule_log_prob_[k] = std::log(static_cast<double>(r.weight)) -
                            std::log(static_cast<double>(g_.weight_sum[r.parent]));

        if (r.kind == 0) {
            uint32_t cur = 0;
            for (uint32_t cp : r.literal) {
                auto [it, inserted] = trie_next_.emplace(trie_key(cur, cp),
                                                         static_cast<uint32_t>(trie_rules_.size()));
                if (inserted) trie_rules_.emplace_back();
                cur = it->second;
            }
            trie_rules_[cur].push_back(k);
        } else if (r.kind == 1) {
            is_lexical_only_[r.parent] = 0;
            upward_unary_[r.left].push_back(k);
        } else {
            is_lexical_only_[r.parent] = 0;
            upward_binary_[r.left].push_back(k);
        }
    }
    mpfr_clears(num, den, (mpfr_ptr)nullptr);

    // For large-fanout binary lists, defer rules whose right child is lexical-only
    // and activate them only on segments where that right child actually matches.
    // This leaves the chart and all resource counts 100% identical.
    lexical_right_rules_.resize(num_states_);
    rule_enabled_.assign(g_.rules.size(), 0);
    fixed_binary_size_.resize(num_states_);
    for (uint32_t b = 0; b < num_states_; ++b) {
        auto& row = upward_binary_[b];
        if (row.size() > 256) {
            std::vector<uint32_t> keep;
            keep.reserve(row.size());
            for (uint32_t k : row) {
                uint32_t c = g_.rules[k].right;
                if (is_lexical_only_[c]) {
                    lexical_right_rules_[c].push_back(k);
                } else {
                    keep.push_back(k);
                }
            }
            row.swap(keep);
        }
        fixed_binary_size_[b] = static_cast<uint32_t>(row.size());
    }

    slot_.assign(static_cast<size_t>(kMaxSegmentCodePoints) * num_states_, 0);
}

void Engine::build_support(const std::vector<uint32_t>& text) {
    const int n = static_cast<int>(text.size());
    if (n < 1 || n > static_cast<int>(kMaxSegmentCodePoints)) {
        throw std::invalid_argument("Segment length out of range [1, 512]");
    }
    cur_n_ = n;
    cur_text_ = text;
    cur_items_ = 0;
    cur_contributions_ = 0;

    // Reset previous segment state
    for (uint32_t s : dirty_slots_) slot_[s] = 0;
    dirty_slots_.clear();
    chart_.clear();
    chart_.emplace_back(); // slot 0 is unused sentinel

    for (uint32_t k : activated_rules_) {
        rule_enabled_[k] = 0;
        uint32_t b = g_.rules[k].left;
        upward_binary_[b].resize(fixed_binary_size_[b]);
    }
    activated_rules_.clear();

    // Step 1: Scan all terminal matches using the UTF-32 trie
    struct TermMatch { int end; uint32_t parent; };
    std::vector<std::vector<TermMatch>> term_matches(n);
    std::vector<uint8_t> lex_seen(num_states_, 0);

    for (int i = 0; i < n; ++i) {
        uint32_t node = 0;
        for (int j = i; j < n; ++j) {
            auto it = trie_next_.find(trie_key(node, text[j]));
            if (it == trie_next_.end()) break;
            node = it->second;
            for (uint32_t k : trie_rules_[node]) {
                uint32_t a = g_.rules[k].parent;
                term_matches[i].push_back({j + 1, a});
                if (!lex_seen[a] && !lexical_right_rules_[a].empty()) {
                    lex_seen[a] = 1;
                    for (uint32_t rk : lexical_right_rules_[a]) {
                        if (!rule_enabled_[rk]) {
                            rule_enabled_[rk] = 1;
                            activated_rules_.push_back(rk);
                            upward_binary_[g_.rules[rk].left].push_back(rk);
                        }
                    }
                }
            }
        }
    }

    auto get_or_alloc_slot = [&](int i, uint32_t a) -> uint32_t {
        uint32_t idx = static_cast<uint32_t>(i) * num_states_ + a;
        uint32_t s = slot_[idx];
        if (s == 0) {
            s = static_cast<uint32_t>(chart_.size());
            slot_[idx] = s;
            dirty_slots_.push_back(idx);
            chart_.emplace_back();
        }
        return s;
    };

    // Step 2: Bottom-up CKY with right-to-left start i and left-to-right end j.
    // When processing (i, j), every [i, mid] (mid < j) and [mid, j] (mid > i) is finalized.
    std::vector<std::vector<uint32_t>> pending_at_end(n + 1);
    using HeapItem = std::pair<uint32_t, uint32_t>; // (unary_rank, state)
    std::priority_queue<HeapItem, std::vector<HeapItem>, std::greater<HeapItem>> uheap;

    for (int i = n - 1; i >= 0; --i) {
        for (int j = i + 1; j <= n; ++j) pending_at_end[j].clear();

        // Terminal contributions starting at i
        for (const TermMatch& m : term_matches[i]) {
            ++cur_contributions_;
            uint32_t s = get_or_alloc_slot(i, m.parent);
            if (chart_[s].set(m.end)) {
                ++cur_items_;
                pending_at_end[m.end].push_back(m.parent);
            }
        }

        // Sweep end j from i+1 to n
        for (int j = i + 1; j <= n; ++j) {
            auto& pend = pending_at_end[j];
            if (pend.empty()) continue;

            for (uint32_t a : pend) {
                uheap.emplace(unary_rank_[a], a);
            }

            while (!uheap.empty()) {
                uint32_t b = uheap.top().second;
                uheap.pop();

                // 1) Unary rules P -> b at span [i, j]
                for (uint32_t k : upward_unary_[b]) {
                    ++cur_contributions_;
                    uint32_t p = g_.rules[k].parent;
                    uint32_t sp = get_or_alloc_slot(i, p);
                    if (chart_[sp].set(j)) {
                        ++cur_items_;
                        uheap.emplace(unary_rank_[p], p);
                    }
                }

                // 2) Binary rules P -> b C combining [i, j] with finalized [j, end]
                if (j < n) {
                    const uint32_t base_j = static_cast<uint32_t>(j) * num_states_;
                    const int w0 = j >> 6;
                    const int w1 = n >> 6;
                    for (uint32_t k : upward_binary_[b]) {
                        const GroundRule& r = g_.rules[k];
                        uint32_t sc = slot_[base_j + r.right];
                        if (sc == 0) continue;
                        const Ends& ends_c = chart_[sc];
                        cur_contributions_ += ends_c.count;

                        uint32_t sp = get_or_alloc_slot(i, r.parent);
                        Ends& dst = chart_[sp];
                        for (int w = w0; w <= w1; ++w) {
                            uint64_t newly = ends_c.bits[w] & ~dst.bits[w];
                            if (!newly) continue;
                            dst.bits[w] |= newly;
                            int added = __builtin_popcountll(newly);
                            dst.count += added;
                            cur_items_ += added;
                            while (newly) {
                                int end = (w << 6) + __builtin_ctzll(newly);
                                newly &= newly - 1;
                                pending_at_end[end].push_back(r.parent);
                            }
                        }
                    }
                }
            }
        }
    }
}

SegmentResult Engine::score_segment(const std::vector<uint32_t>& text, bool exact) {
    build_support(text);

    SegmentResult res;
    res.items = cur_items_;
    res.contributions = cur_contributions_;
    res.over_budget = (cur_items_ > kMaxItemsPerChar * cur_n_) ||
                      (cur_contributions_ > kMaxContributionsPerChar * cur_n_);

    uint32_t start_slot = slot_[0];
    if (start_slot == 0 || !chart_[start_slot].has(cur_n_)) {
        res.parsed = false;
        return res;
    }
    res.parsed = true;

    // Certified 128-bit MPFR interval inside computation over reachable chart nodes
    std::unordered_map<uint64_t, Interval> memo;
    mpfr_t tmp1, tmp2;
    mpfr_inits2(128, tmp1, tmp2, (mpfr_ptr)nullptr);

    std::function<const Interval&(uint32_t, int, int)> inside =
        [&](uint32_t a, int i, int j) -> const Interval& {
        uint64_t key = item_key(a, i, j);
        auto it = memo.find(key);
        if (it != memo.end()) return it->second;

        Interval acc(128);
        for (uint32_t k : downward_[a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == j - i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                    interval_add(acc, rule_prob_[k]);
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (sl && chart_[sl].has(j)) {
                    const Interval& x = inside(r.left, i, j);
                    interval_add_mul(acc, x, rule_prob_[k], tmp1);
                }
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(i + 1, j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(j)) return;
                    const Interval& x = inside(r.left, i, mid);
                    const Interval& y = inside(r.right, mid, j);
                    interval_add_mul3(acc, x, y, rule_prob_[k], tmp1, tmp2);
                });
            }
        }
        auto [ins, _] = memo.emplace(key, std::move(acc));
        return ins->second;
    };

    res.prob = inside(0, 0, cur_n_);
    mpfr_clears(tmp1, tmp2, (mpfr_ptr)nullptr);

    if (exact) {
        std::unordered_map<uint64_t, mpq_class> ememo;
        std::function<const mpq_class&(uint32_t, int, int)> exact_inside =
            [&](uint32_t a, int i, int j) -> const mpq_class& {
            uint64_t key = item_key(a, i, j);
            auto it = ememo.find(key);
            if (it != ememo.end()) return it->second;
            mpq_class acc(0);
            for (uint32_t k : downward_[a]) {
                const GroundRule& r = g_.rules[k];
                mpq_class p(r.weight, g_.weight_sum[r.parent]);
                p.canonicalize();
                if (r.kind == 0) {
                    if (static_cast<int>(r.literal.size()) == j - i &&
                        std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                        acc += p;
                    }
                } else if (r.kind == 1) {
                    uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                    if (sl && chart_[sl].has(j)) {
                        acc += exact_inside(r.left, i, j) * p;
                    }
                } else {
                    uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                    if (!sl) continue;
                    chart_[sl].each(i + 1, j - 1, [&](int mid) {
                        uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                        if (!sr || !chart_[sr].has(j)) return;
                        acc += exact_inside(r.left, i, mid) * exact_inside(r.right, mid, j) * p;
                    });
                }
            }
            auto [ins, _] = ememo.emplace(key, std::move(acc));
            return ins->second;
        };
        res.exact_prob = exact_inside(0, 0, cur_n_);
    }

    return res;
}

std::optional<ParseNode> Engine::parse(const std::vector<uint32_t>& text) {
    build_support(text);
    uint32_t start_slot = slot_[0];
    if (start_slot == 0 || !chart_[start_slot].has(cur_n_)) {
        return std::nullopt;
    }

    // Viterbi DP using 128-bit MPFR probabilities and exact preorder rule-ID tie-breaking.
    struct Best {
        bool valid = false;
        mpfr_t prob;
        uint32_t rule_idx = 0;
        int mid = -1;
        Best() { mpfr_init2(prob, 128); mpfr_set_zero(prob, 0); }
        Best(const Best& o) : valid(o.valid), rule_idx(o.rule_idx), mid(o.mid) {
            mpfr_init2(prob, 128); mpfr_set(prob, o.prob, MPFR_RNDN);
        }
        Best& operator=(const Best& o) {
            if (this != &o) {
                valid = o.valid; rule_idx = o.rule_idx; mid = o.mid;
                mpfr_set(prob, o.prob, MPFR_RNDN);
            }
            return *this;
        }
        ~Best() { mpfr_clear(prob); }
    };

    std::unordered_map<uint64_t, Best> memo;
    mpfr_t cand_p, diff_p, eps_p;
    mpfr_inits2(128, cand_p, diff_p, eps_p, (mpfr_ptr)nullptr);

    std::function<ParseNode(uint32_t, int, int)> build_tree = [&](uint32_t a, int i, int j) -> ParseNode {
        const Best& b = memo.at(item_key(a, i, j));
        const GroundRule& r = g_.rules[b.rule_idx];
        ParseNode node;
        node.state = a;
        node.rule_id = r.id;
        node.start = i;
        node.end = j;
        if (r.kind == 1) {
            node.children.push_back(build_tree(r.left, i, j));
        } else if (r.kind == 2) {
            node.children.push_back(build_tree(r.left, i, b.mid));
            node.children.push_back(build_tree(r.right, b.mid, j));
        }
        return node;
    };

    std::function<const Best&(uint32_t, int, int)> viterbi =
        [&](uint32_t a, int i, int j) -> const Best& {
        uint64_t key = item_key(a, i, j);
        auto it = memo.find(key);
        if (it != memo.end()) return it->second;

        Best best;
        auto consider = [&](uint32_t k, int mid, const mpfr_t p) {
            if (!best.valid) {
                best.valid = true;
                mpfr_set(best.prob, p, MPFR_RNDN);
                best.rule_idx = k;
                best.mid = mid;
                return;
            }
            mpfr_sub(diff_p, p, best.prob, MPFR_RNDN);
            mpfr_abs(diff_p, diff_p, MPFR_RNDN);
            mpfr_mul_d(eps_p, best.prob, 1e-30, MPFR_RNDN);
            if (mpfr_cmp(diff_p, eps_p) <= 0) {
                // Potential tie: compare lexicographically smallest preorder rule-ID sequence
                ParseNode cur_node, new_node;
                const GroundRule& rb = g_.rules[best.rule_idx];
                cur_node.state = a; cur_node.rule_id = rb.id; cur_node.start = i; cur_node.end = j;
                if (rb.kind == 1) cur_node.children.push_back(build_tree(rb.left, i, j));
                else if (rb.kind == 2) {
                    cur_node.children.push_back(build_tree(rb.left, i, best.mid));
                    cur_node.children.push_back(build_tree(rb.right, best.mid, j));
                }
                const GroundRule& rn = g_.rules[k];
                new_node.state = a; new_node.rule_id = rn.id; new_node.start = i; new_node.end = j;
                if (rn.kind == 1) new_node.children.push_back(build_tree(rn.left, i, j));
                else if (rn.kind == 2) {
                    new_node.children.push_back(build_tree(rn.left, i, mid));
                    new_node.children.push_back(build_tree(rn.right, mid, j));
                }
                if (preorder_less(new_node, cur_node)) {
                    mpfr_set(best.prob, p, MPFR_RNDN);
                    best.rule_idx = k;
                    best.mid = mid;
                }
            } else if (mpfr_cmp(p, best.prob) > 0) {
                mpfr_set(best.prob, p, MPFR_RNDN);
                best.rule_idx = k;
                best.mid = mid;
            }
        };

        for (uint32_t k : downward_[a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == j - i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                    consider(k, -1, rule_prob_[k].lo);
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (sl && chart_[sl].has(j)) {
                    const Best& x = viterbi(r.left, i, j);
                    mpfr_mul(cand_p, x.prob, rule_prob_[k].lo, MPFR_RNDN);
                    consider(k, -1, cand_p);
                }
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(i + 1, j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(j)) return;
                    const Best& x = viterbi(r.left, i, mid);
                    const Best& y = viterbi(r.right, mid, j);
                    mpfr_mul(cand_p, x.prob, y.prob, MPFR_RNDN);
                    mpfr_mul(cand_p, cand_p, rule_prob_[k].lo, MPFR_RNDN);
                    consider(k, mid, cand_p);
                });
            }
        }
        auto [ins, _] = memo.emplace(key, std::move(best));
        return ins->second;
    };

    viterbi(0, 0, cur_n_);
    ParseNode root = build_tree(0, 0, cur_n_);
    mpfr_clears(cand_p, diff_p, eps_p, (mpfr_ptr)nullptr);
    return root;
}

Forest Engine::forest(const std::vector<uint32_t>& text) {
    build_support(text);
    Forest f;
    uint32_t start_slot = slot_[0];
    if (start_slot == 0 || !chart_[start_slot].has(cur_n_)) {
        f.parsed = false;
        return f;
    }
    f.parsed = true;

    std::unordered_map<uint64_t, uint32_t> node_ids;
    std::function<uint32_t(uint32_t, int, int)> visit = [&](uint32_t a, int i, int j) -> uint32_t {
        uint64_t key = item_key(a, i, j);
        auto it = node_ids.find(key);
        if (it != node_ids.end()) return it->second;

        uint32_t id = static_cast<uint32_t>(f.nodes.size());
        node_ids[key] = id;
        f.nodes.push_back(ForestNode{id, a, i, j, 0, {}});

        std::vector<ForestEdge> edges;
        for (uint32_t k : downward_[a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == j - i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                    edges.push_back(ForestEdge{r.id, -1, 0, 0});
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (sl && chart_[sl].has(j)) {
                    uint32_t lid = visit(r.left, i, j);
                    edges.push_back(ForestEdge{r.id, -1, lid, 0});
                }
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(i + 1, j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(j)) return;
                    uint32_t lid = visit(r.left, i, mid);
                    uint32_t rid = visit(r.right, mid, j);
                    edges.push_back(ForestEdge{r.id, mid, lid, rid});
                });
            }
        }
        f.nodes[id].edges = std::move(edges);
        return id;
    };

    f.root_id = visit(0, 0, cur_n_);
    return f;
}

bool Engine::state_matches(uint32_t state, const SpanQuery& q) const {
    const StateKey& sk = g_.states[state];
    if (sk.category != q.category) return false;
    for (auto [slot_idx, val] : q.constraints) {
        if (slot_idx >= sk.slots.size() || sk.slots[slot_idx] != val) return false;
    }
    return true;
}

std::pair<Interval, Forest> Engine::condition(const std::vector<uint32_t>& text, const SpanQuery& query) {
    build_support(text);
    Interval zero(128);
    Forest empty_forest;
    uint32_t start_slot = slot_[0];
    if (start_slot == 0 || !chart_[start_slot].has(cur_n_) ||
        query.start < 0 || query.end > cur_n_ || query.start >= query.end) {
        return {zero, empty_forest};
    }

    // Track 1-bit `hit` on spans containing [query.start, query.end]:
    // hit = 1 iff the derivation of (a, i, j) contains at least one matching node at [query.start, query.end].
    auto contains_q = [&](int i, int j) -> bool {
        return i <= query.start && query.end <= j;
    };
    auto cond_key = [](uint32_t a, int i, int j, uint8_t hit) -> uint64_t {
        return (uint64_t(hit) << 56) | (uint64_t(i) << 40) | (uint64_t(j) << 24) | uint64_t(a);
    };

    std::unordered_map<uint64_t, Interval> memo;
    mpfr_t tmp1, tmp2;
    mpfr_inits2(128, tmp1, tmp2, (mpfr_ptr)nullptr);

    std::function<const Interval&(uint32_t, int, int, uint8_t)> inside =
        [&](uint32_t a, int i, int j, uint8_t hit) -> const Interval& {
        uint64_t key = cond_key(a, i, j, hit);
        auto it = memo.find(key);
        if (it != memo.end()) return it->second;

        Interval acc(128);
        bool at_target = (i == query.start && j == query.end);
        bool matches_here = at_target && state_matches(a, query);
        bool encloses = contains_q(i, j);

        // If at target and this node itself matches, hit=0 is impossible!
        if (matches_here && hit == 0) {
            auto [ins, _] = memo.emplace(key, std::move(acc));
            return ins->second;
        }
        // If span does not enclose target, hit=1 is impossible!
        if (!encloses && hit == 1) {
            auto [ins, _] = memo.emplace(key, std::move(acc));
            return ins->second;
        }

        for (uint32_t k : downward_[a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == j - i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                    // Terminal satisfies hit=1 iff matches_here, and hit=0 iff !matches_here
                    if ((hit == 1 && matches_here) || (hit == 0 && !matches_here)) {
                        interval_add(acc, rule_prob_[k]);
                    }
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl || !chart_[sl].has(j)) continue;
                if (matches_here) {
                    // Any child (hit=0 or hit=1) produces hit=1 here
                    interval_add_mul(acc, inside(r.left, i, j, 0), rule_prob_[k], tmp1);
                    interval_add_mul(acc, inside(r.left, i, j, 1), rule_prob_[k], tmp1);
                } else {
                    interval_add_mul(acc, inside(r.left, i, j, hit), rule_prob_[k], tmp1);
                }
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(i + 1, j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(j)) return;
                    bool left_enc = contains_q(i, mid);
                    bool right_enc = contains_q(mid, j);
                    if (matches_here) {
                        // Since target == [i, j], neither proper child encloses target; both have hit=0
                        interval_add_mul3(acc, inside(r.left, i, mid, 0),
                                          inside(r.right, mid, j, 0), rule_prob_[k], tmp1, tmp2);
                    } else if (left_enc) {
                        interval_add_mul3(acc, inside(r.left, i, mid, hit),
                                          inside(r.right, mid, j, 0), rule_prob_[k], tmp1, tmp2);
                    } else if (right_enc) {
                        interval_add_mul3(acc, inside(r.left, i, mid, 0),
                                          inside(r.right, mid, j, hit), rule_prob_[k], tmp1, tmp2);
                    } else {
                        // Split crosses target: target cannot appear in either child
                        if (hit == 0) {
                            interval_add_mul3(acc, inside(r.left, i, mid, 0),
                                              inside(r.right, mid, j, 0), rule_prob_[k], tmp1, tmp2);
                        }
                    }
                });
            }
        }
        auto [ins, _] = memo.emplace(key, std::move(acc));
        return ins->second;
    };

    Interval cond_prob = inside(0, 0, cur_n_, 1);
    mpfr_clears(tmp1, tmp2, (mpfr_ptr)nullptr);

    if (mpfr_zero_p(cond_prob.hi)) {
        return {zero, empty_forest};
    }

    // Build posterior conditional forest keeping only positive (a, i, j, hit) nodes
    Forest f;
    f.parsed = true;
    std::unordered_map<uint64_t, uint32_t> node_ids;

    auto is_pos = [&](uint32_t a, int i, int j, uint8_t hit) -> bool {
        auto it = memo.find(cond_key(a, i, j, hit));
        return it != memo.end() && !mpfr_zero_p(it->second.hi);
    };

    std::function<uint32_t(uint32_t, int, int, uint8_t)> visit =
        [&](uint32_t a, int i, int j, uint8_t hit) -> uint32_t {
        uint64_t key = cond_key(a, i, j, hit);
        auto it = node_ids.find(key);
        if (it != node_ids.end()) return it->second;

        uint32_t id = static_cast<uint32_t>(f.nodes.size());
        node_ids[key] = id;
        f.nodes.push_back(ForestNode{id, a, i, j, hit, {}});

        bool at_target = (i == query.start && j == query.end);
        bool matches_here = at_target && state_matches(a, query);

        std::vector<ForestEdge> edges;
        for (uint32_t k : downward_[a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == j - i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                    if ((hit == 1 && matches_here) || (hit == 0 && !matches_here)) {
                        edges.push_back(ForestEdge{r.id, -1, 0, 0});
                    }
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl || !chart_[sl].has(j)) continue;
                if (matches_here) {
                    if (is_pos(r.left, i, j, 0)) {
                        edges.push_back(ForestEdge{r.id, -1, visit(r.left, i, j, 0), 0});
                    }
                    if (is_pos(r.left, i, j, 1)) {
                        edges.push_back(ForestEdge{r.id, -1, visit(r.left, i, j, 1), 0});
                    }
                } else if (is_pos(r.left, i, j, hit)) {
                    edges.push_back(ForestEdge{r.id, -1, visit(r.left, i, j, hit), 0});
                }
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(i + 1, j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(j)) return;
                    bool left_enc = contains_q(i, mid);
                    bool right_enc = contains_q(mid, j);
                    uint8_t lh = 0, rh = 0;
                    if (matches_here) {
                        lh = 0; rh = 0;
                    } else if (left_enc) {
                        lh = hit; rh = 0;
                    } else if (right_enc) {
                        lh = 0; rh = hit;
                    } else {
                        if (hit == 1) return;
                        lh = 0; rh = 0;
                    }
                    if (is_pos(r.left, i, mid, lh) && is_pos(r.right, mid, j, rh)) {
                        uint32_t lid = visit(r.left, i, mid, lh);
                        uint32_t rid = visit(r.right, mid, j, rh);
                        edges.push_back(ForestEdge{r.id, mid, lid, rid});
                    }
                });
            }
        }
        f.nodes[id].edges = std::move(edges);
        return id;
    };

    f.root_id = visit(0, 0, cur_n_, 1);
    return {cond_prob, f};
}

std::optional<Interval> Engine::posterior(const std::vector<uint32_t>& text, const SpanQuery& query) {
    SegmentResult total = score_segment(text, false);
    if (!total.parsed) return std::nullopt;
    auto [cond_prob, _] = condition(text, query);
    Interval post(128);
    if (mpfr_zero_p(cond_prob.hi)) return post;

    mpfr_div(post.lo, cond_prob.lo, total.prob.hi, MPFR_RNDD);
    mpfr_div(post.hi, cond_prob.hi, total.prob.lo, MPFR_RNDU);
    if (mpfr_cmp_d(post.hi, 1.0) > 0) mpfr_set_d(post.hi, 1.0, MPFR_RNDU);
    if (mpfr_cmp_d(post.lo, 0.0) < 0) mpfr_set_zero(post.lo, 0);
    return post;
}

std::vector<std::pair<uint32_t, double>> Engine::expected_counts(const std::vector<uint32_t>& text) {
    build_support(text);
    uint32_t start_slot = slot_[0];
    if (start_slot == 0 || !chart_[start_slot].has(cur_n_)) {
        return {};
    }

    // Step 1: Inside probabilities for all nodes reachable from (0, 0, n)
    struct NodeInfo { uint32_t a; int i; int j; };
    std::unordered_map<uint64_t, Interval> in_memo;
    std::vector<NodeInfo> nodes;
    mpfr_t tmp1, tmp2;
    mpfr_inits2(128, tmp1, tmp2, (mpfr_ptr)nullptr);

    std::function<const Interval&(uint32_t, int, int)> inside =
        [&](uint32_t a, int i, int j) -> const Interval& {
        uint64_t key = item_key(a, i, j);
        auto it = in_memo.find(key);
        if (it != in_memo.end()) return it->second;

        Interval acc(128);
        for (uint32_t k : downward_[a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == j - i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + i)) {
                    interval_add(acc, rule_prob_[k]);
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (sl && chart_[sl].has(j)) {
                    interval_add_mul(acc, inside(r.left, i, j), rule_prob_[k], tmp1);
                }
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(i + 1, j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(j)) return;
                    interval_add_mul3(acc, inside(r.left, i, mid),
                                      inside(r.right, mid, j), rule_prob_[k], tmp1, tmp2);
                });
            }
        }
        nodes.push_back({a, i, j});
        auto [ins, _] = in_memo.emplace(key, std::move(acc));
        return ins->second;
    };

    const Interval& total_p = inside(0, 0, cur_n_);

    // Step 2: Top-down outside pass (decreasing span length, then decreasing unary_rank)
    std::sort(nodes.begin(), nodes.end(), [&](const NodeInfo& x, const NodeInfo& y) {
        int lx = x.j - x.i, ly = y.j - y.i;
        if (lx != ly) return lx > ly;
        if (x.i != y.i) return x.i < y.i;
        return unary_rank_[x.a] > unary_rank_[y.a];
    });

    std::unordered_map<uint64_t, Interval> out_memo;
    {
        Interval one(128);
        mpfr_set_ui(one.lo, 1, MPFR_RNDD);
        mpfr_set_ui(one.hi, 1, MPFR_RNDU);
        out_memo.emplace(item_key(0, 0, cur_n_), std::move(one));
    }

    std::unordered_map<uint32_t, Interval> rule_mass;

    for (const NodeInfo& nd : nodes) {
        uint64_t key = item_key(nd.a, nd.i, nd.j);
        auto oit = out_memo.find(key);
        if (oit == out_memo.end()) continue;
        const Interval out_a = oit->second;

        for (uint32_t k : downward_[nd.a]) {
            const GroundRule& r = g_.rules[k];
            if (r.kind == 0) {
                if (static_cast<int>(r.literal.size()) == nd.j - nd.i &&
                    std::equal(r.literal.begin(), r.literal.end(), cur_text_.begin() + nd.i)) {
                    interval_add_mul(rule_mass[r.id], out_a, rule_prob_[k], tmp1);
                }
            } else if (r.kind == 1) {
                uint32_t sl = slot_[static_cast<uint32_t>(nd.i) * num_states_ + r.left];
                if (!sl || !chart_[sl].has(nd.j)) continue;
                uint64_t lkey = item_key(r.left, nd.i, nd.j);
                interval_add_mul(out_memo[lkey], out_a, rule_prob_[k], tmp1);
                interval_add_mul3(rule_mass[r.id], out_a, rule_prob_[k], in_memo.at(lkey), tmp1, tmp2);
            } else {
                uint32_t sl = slot_[static_cast<uint32_t>(nd.i) * num_states_ + r.left];
                if (!sl) continue;
                chart_[sl].each(nd.i + 1, nd.j - 1, [&](int mid) {
                    uint32_t sr = slot_[static_cast<uint32_t>(mid) * num_states_ + r.right];
                    if (!sr || !chart_[sr].has(nd.j)) return;
                    uint64_t lkey = item_key(r.left, nd.i, mid);
                    uint64_t rkey = item_key(r.right, mid, nd.j);
                    const Interval& in_l = in_memo.at(lkey);
                    const Interval& in_r = in_memo.at(rkey);
                    interval_add_mul3(out_memo[lkey], out_a, rule_prob_[k], in_r, tmp1, tmp2);
                    interval_add_mul3(out_memo[rkey], out_a, rule_prob_[k], in_l, tmp1, tmp2);
                    // mass += out_a * p_k * in_l * in_r
                    Interval contrib(128);
                    interval_add_mul3(contrib, out_a, rule_prob_[k], in_l, tmp1, tmp2);
                    interval_add_mul(rule_mass[r.id], contrib, in_r, tmp1);
                });
            }
        }
    }

    std::vector<std::pair<uint32_t, double>> result;
    result.reserve(rule_mass.size());
    for (auto& [rid, mass] : rule_mass) {
        mpfr_div(tmp1, mass.lo, total_p.lo, MPFR_RNDN);
        result.emplace_back(rid, mpfr_get_d(tmp1, MPFR_RNDN));
    }
    std::sort(result.begin(), result.end());
    mpfr_clears(tmp1, tmp2, (mpfr_ptr)nullptr);
    return result;
}

ParseNode Engine::sample(uint64_t seed) const {
    std::mt19937_64 rng(seed);
    int offset = 0;

    std::function<ParseNode(uint32_t)> draw = [&](uint32_t a) -> ParseNode {
        uint64_t total_w = g_.weight_sum[a];
        std::uniform_int_distribution<uint64_t> dist(0, total_w - 1);
        uint64_t pick = dist(rng);
        uint32_t chosen_k = downward_[a].back();
        uint64_t acc = 0;
        for (uint32_t k : downward_[a]) {
            acc += g_.rules[k].weight;
            if (pick < acc) {
                chosen_k = k;
                break;
            }
        }
        const GroundRule& r = g_.rules[chosen_k];
        ParseNode node;
        node.state = a;
        node.rule_id = r.id;
        node.start = offset;
        if (r.kind == 0) {
            offset += static_cast<int>(r.literal.size());
        } else if (r.kind == 1) {
            node.children.push_back(draw(r.left));
        } else {
            node.children.push_back(draw(r.left));
            node.children.push_back(draw(r.right));
        }
        node.end = offset;
        return node;
    };

    return draw(0);
}

} // namespace gfc
