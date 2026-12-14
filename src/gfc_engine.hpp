// Complete bottom-up chart, certified inside scorer, and Section 9 symbolic operations.
#pragma once

#include "gfc_types.hpp"

#include <array>
#include <cstdint>
#include <gmpxx.h>
#include <mpfr.h>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gfc {

struct Interval {
    mpfr_t lo, hi;
    explicit Interval(mpfr_prec_t prec = 128) {
        mpfr_inits2(prec, lo, hi, (mpfr_ptr)nullptr);
        mpfr_set_zero(lo, 0);
        mpfr_set_zero(hi, 0);
    }
    Interval(const Interval& o) {
        mpfr_prec_t prec = mpfr_get_prec(o.lo);
        mpfr_inits2(prec, lo, hi, (mpfr_ptr)nullptr);
        mpfr_set(lo, o.lo, MPFR_RNDD);
        mpfr_set(hi, o.hi, MPFR_RNDU);
    }
    Interval& operator=(const Interval& o) {
        if (this != &o) {
            mpfr_set(lo, o.lo, MPFR_RNDD);
            mpfr_set(hi, o.hi, MPFR_RNDU);
        }
        return *this;
    }
    ~Interval() { mpfr_clears(lo, hi, (mpfr_ptr)nullptr); }
};

struct SpanQuery {
    int start = 0;
    int end = 0;
    uint32_t category = 0;
    // Pairs of (slot_index, required_value)
    std::vector<std::pair<uint32_t, uint32_t>> constraints;
};

struct ParseNode {
    uint32_t state = 0;
    uint32_t rule_id = 0; // ground rule ID in g.rules
    int start = 0;
    int end = 0;
    std::vector<ParseNode> children;
};

struct ForestEdge {
    uint32_t rule_id = 0;
    int mid = -1; // -1 for terminal/unary, split point for binary
    uint32_t left_node = 0;
    uint32_t right_node = 0;
};

struct ForestNode {
    uint32_t id = 0;
    uint32_t state = 0;
    int start = 0;
    int end = 0;
    uint8_t hit = 0; // used by conditional forest
    std::vector<ForestEdge> edges;
};

struct Forest {
    bool parsed = false;
    uint32_t root_id = 0;
    std::vector<ForestNode> nodes;
};

struct SegmentResult {
    bool parsed = false;
    bool over_budget = false;
    int64_t items = 0;
    int64_t contributions = 0;
    Interval prob; // [lo, hi] inside probability of segment
    mpq_class exact_prob; // populated only when exact=true
};

class Engine {
public:
    explicit Engine(const Grammar& g);

    // Run bottom-up support chart and compute inside probability for one segment.
    SegmentResult score_segment(const std::vector<uint32_t>& text, bool exact = false);

    // Section 9: Viterbi highest-probability derivation (lexicographically smallest
    // preorder sequence of ground rule IDs on ties).
    std::optional<ParseNode> parse(const std::vector<uint32_t>& text);

    // Section 9: Packed acyclic graph of all positive derivations.
    Forest forest(const std::vector<uint32_t>& text);

    // Section 9: Presence probability of a matching node at [query.start, query.end].
    // Returns nullopt if the segment has zero probability.
    std::optional<Interval> posterior(const std::vector<uint32_t>& text, const SpanQuery& query);

    // Section 9: Expected number of uses of each ground rule given the segment.
    // Returns empty vector if the segment has zero probability.
    std::vector<std::pair<uint32_t, double>> expected_counts(const std::vector<uint32_t>& text);

    // Section 9: Unconditional sample from the start state.
    ParseNode sample(uint64_t seed) const;

    // Section 9: Conditional probability and posterior forest for a required span event.
    // Returns (prob_interval, conditional_forest). If impossible, prob is 0 and forest.parsed is false.
    std::pair<Interval, Forest> condition(const std::vector<uint32_t>& text, const SpanQuery& query);

private:
    struct Ends {
        std::array<uint64_t, kMaxSegmentCodePoints / 64 + 1> bits{};
        int count = 0;
        bool has(int j) const { return ((bits[j >> 6] >> (j & 63)) & 1ULL) != 0; }
        bool set(int j) {
            uint64_t mask = 1ULL << (j & 63);
            if (bits[j >> 6] & mask) return false;
            bits[j >> 6] |= mask;
            ++count;
            return true;
        }
        template <class F>
        void each(int lo_j, int hi_j, F&& fn) const {
            int w0 = lo_j >> 6, w1 = hi_j >> 6;
            for (int w = w0; w <= w1; ++w) {
                uint64_t x = bits[w];
                while (x) {
                    int j = (w << 6) + __builtin_ctzll(x);
                    x &= x - 1;
                    if (j >= lo_j && j <= hi_j) fn(j);
                }
            }
        }
    };

    const Grammar& g_;
    uint32_t num_states_ = 0;
    std::vector<uint32_t> unary_rank_;
    std::vector<std::vector<uint32_t>> downward_;
    std::vector<std::vector<uint32_t>> upward_unary_;
    std::vector<std::vector<uint32_t>> upward_binary_;

    // Large-fanout lexical-right optimization (does not alter chart or counts)
    std::vector<uint8_t> is_lexical_only_;
    std::vector<std::vector<uint32_t>> lexical_right_rules_;
    std::vector<uint32_t> fixed_binary_size_;
    std::vector<uint8_t> rule_enabled_;
    std::vector<uint32_t> activated_rules_;

    // Terminal trie
    std::unordered_map<uint64_t, uint32_t> trie_next_;
    std::vector<std::vector<uint32_t>> trie_rules_;
    static uint64_t trie_key(uint32_t node, uint32_t cp) {
        return (uint64_t(node) << 32) | uint64_t(cp);
    }

    // Precomputed rule probability intervals [p_lo, p_hi]
    std::vector<Interval> rule_prob_;
    std::vector<double> rule_log_prob_;

    // Reusable per-segment chart buffers
    int cur_n_ = 0;
    std::vector<uint32_t> cur_text_;
    std::vector<uint32_t> slot_; // slot_[i * num_states_ + a] -> index in chart_ (0 = empty)
    std::vector<uint32_t> dirty_slots_;
    std::vector<Ends> chart_;
    int64_t cur_items_ = 0;
    int64_t cur_contributions_ = 0;

    void build_support(const std::vector<uint32_t>& text);
    bool state_matches(uint32_t state, const SpanQuery& q) const;

    static uint64_t item_key(uint32_t a, int i, int j) {
        return (uint64_t(i) << 40) | (uint64_t(j) << 24) | uint64_t(a);
    }
};

} // namespace gfc
