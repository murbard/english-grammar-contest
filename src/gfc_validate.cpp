// Grammar eligibility validator (RULES.md v0.2, Section 4).
// Checks reachability, fanout, productivity, unary acyclicity, and exact
// rational strict contraction via GMP integer certificates.
#include "gfc_types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gmpxx.h>
#include <queue>
#include <string>
#include <vector>

namespace gfc {

void validate_grammar(Grammar& g) {
    const uint32_t total_states = static_cast<uint32_t>(g.all_states.size());
    if (total_states == 0 || g.all_rules.empty()) {
        throw ValidationError("Empty grammar");
    }

    // Index all rules by parent to perform reachability traversal
    std::vector<std::vector<uint32_t>> outgoing_all(total_states);
    for (uint32_t i = 0; i < g.all_rules.size(); ++i) {
        outgoing_all[g.all_rules[i].parent].push_back(i);
    }

    // Check 2: Reachability from start state (ID 0) and fanout limits
    std::vector<uint8_t> reachable(total_states, 0);
    std::vector<uint32_t> stack;
    reachable[0] = 1;
    stack.push_back(0);
    while (!stack.empty()) {
        uint32_t a = stack.back();
        stack.pop_back();
        if (outgoing_all[a].empty()) {
            throw ValidationError("Reachable state " + std::to_string(a) + " has no outgoing rules");
        }
        if (outgoing_all[a].size() > kMaxOutgoingPerState) {
            throw ValidationError("Reachable state " + std::to_string(a) +
                                  " exceeds 4,096 outgoing ground rules");
        }
        for (uint32_t ridx : outgoing_all[a]) {
            const GroundRule& r = g.all_rules[ridx];
            if (r.kind >= 1 && !reachable[r.left]) {
                reachable[r.left] = 1;
                stack.push_back(r.left);
            }
            if (r.kind == 2 && !reachable[r.right]) {
                reachable[r.right] = 1;
                stack.push_back(r.right);
            }
        }
    }

    // Remap reachable states to contiguous IDs [0, n), preserving ID 0 as start
    std::vector<int32_t> remap(total_states, -1);
    g.states.clear();
    for (uint32_t a = 0; a < total_states; ++a) {
        if (reachable[a]) {
            remap[a] = static_cast<int32_t>(g.states.size());
            g.states.push_back(g.all_states[a]);
        }
    }
    const uint32_t n = static_cast<uint32_t>(g.states.size());
    g.num_states = n;
    g.rules.clear();
    g.weight_sum.assign(n, 0);

    for (const GroundRule& orig : g.all_rules) {
        if (!reachable[orig.parent]) continue;
        GroundRule r = orig;
        r.parent = static_cast<uint32_t>(remap[orig.parent]);
        if (r.kind >= 1) r.left = static_cast<uint32_t>(remap[orig.left]);
        if (r.kind == 2) r.right = static_cast<uint32_t>(remap[orig.right]);
        g.weight_sum[r.parent] += r.weight;
        g.rules.push_back(std::move(r));
    }

    // Check 3: Productivity marking (every reachable state can derive a terminal string)
    std::vector<uint8_t> productive(n, 0);
    uint32_t marked = 0;
    std::vector<std::vector<uint32_t>> child_to_rules(n);
    std::vector<uint8_t> remaining_children(g.rules.size(), 0);
    std::queue<uint32_t> prod_q;

    for (uint32_t ri = 0; ri < g.rules.size(); ++ri) {
        const GroundRule& r = g.rules[ri];
        if (r.kind == 0) {
            if (!productive[r.parent]) {
                productive[r.parent] = 1;
                ++marked;
                prod_q.push(r.parent);
            }
        } else if (r.kind == 1) {
            remaining_children[ri] = 1;
            child_to_rules[r.left].push_back(ri);
        } else {
            if (r.left == r.right) {
                remaining_children[ri] = 1;
                child_to_rules[r.left].push_back(ri);
            } else {
                remaining_children[ri] = 2;
                child_to_rules[r.left].push_back(ri);
                child_to_rules[r.right].push_back(ri);
            }
        }
    }
    while (!prod_q.empty()) {
        uint32_t b = prod_q.front();
        prod_q.pop();
        for (uint32_t ri : child_to_rules[b]) {
            if (remaining_children[ri] > 0 && --remaining_children[ri] == 0) {
                uint32_t a = g.rules[ri].parent;
                if (!productive[a]) {
                    productive[a] = 1;
                    ++marked;
                    prod_q.push(a);
                }
            }
        }
    }
    if (marked != n) {
        throw ValidationError("Grammar contains unreachable-from-terminals (unproductive) state");
    }

    // Check 4: Reachable unary rule graph has zero directed cycles (including self-loops).
    // Build edges child -> parent so Kahn's algorithm produces bottom-up order (children first).
    std::vector<std::vector<uint32_t>> unary_up(n);
    std::vector<uint32_t> unary_indeg(n, 0);
    for (const GroundRule& r : g.rules) {
        if (r.kind == 1) {
            if (r.parent == r.left) {
                throw ValidationError("Self-loop unary rule on state " + std::to_string(r.parent));
            }
            unary_up[r.left].push_back(r.parent);
            ++unary_indeg[r.parent];
        }
    }
    std::queue<uint32_t> uq;
    for (uint32_t a = 0; a < n; ++a) {
        if (unary_indeg[a] == 0) uq.push(a);
    }
    g.unary_topo.clear();
    g.unary_topo.reserve(n);
    while (!uq.empty()) {
        uint32_t b = uq.front();
        uq.pop();
        g.unary_topo.push_back(b);
        for (uint32_t a : unary_up[b]) {
            if (--unary_indeg[a] == 0) uq.push(a);
        }
    }
    if (g.unary_topo.size() != n) {
        throw ValidationError("Reachable unary rules contain a directed cycle");
    }

    // Check 5: Strict contraction test.
    // Find v(A) >= 1 satisfying W(A)*v(A) >= W(A) + sum_{r: parent=A} w(r) * sum_{B in children(r)} v(B).
    // Build sparse child-weight adjacency list for each state A.
    struct Edge { uint32_t child; uint64_t weight; };
    std::vector<std::vector<Edge>> adj(n);
    for (const GroundRule& r : g.rules) {
        if (r.kind == 1) {
            adj[r.parent].push_back({r.left, r.weight});
        } else if (r.kind == 2) {
            if (r.left == r.right) {
                adj[r.parent].push_back({r.left, uint64_t(r.weight) * 2});
            } else {
                adj[r.parent].push_back({r.left, r.weight});
                adj[r.parent].push_back({r.right, r.weight});
            }
        }
    }

    // Gauss-Seidel iteration on v = 1 + M v (monotone increasing for M >= 0).
    // Converges iff spectral radius rho(M) < 1.
    std::vector<double> est(n, 1.0);
    bool converged = false;
    const int kMaxIter = 20000;
    for (int iter = 0; iter < kMaxIter; ++iter) {
        double max_diff = 0.0;
        double max_val = 0.0;
        for (uint32_t a = 0; a < n; ++a) {
            double sum = 0.0;
            for (const Edge& e : adj[a]) {
                sum += static_cast<double>(e.weight) * est[e.child];
            }
            double next_v = 1.0 + sum / static_cast<double>(g.weight_sum[a]);
            double diff = std::abs(next_v - est[a]);
            if (diff > max_diff) max_diff = diff;
            if (next_v > max_val) max_val = next_v;
            est[a] = next_v;
        }
        if (!std::isfinite(max_val) || max_val > 1e15) {
            throw ValidationError("Strict contraction test failed (expected expansion size diverges)");
        }
        if (max_diff < 1e-6) {
            converged = true;
            break;
        }
    }
    if (!converged) {
        throw ValidationError("Strict contraction test failed (iteration did not converge)");
    }

    // Certify in exact unbounded integer arithmetic (GMP):
    // Choose integer potentials V(A) = round((est[A] * slack) * scale) >= scale,
    // and check W(A)*V(A) >= scale*W(A) + sum w(r) * sum V(B).
    auto try_certify = [&](uint64_t scale, double slack) -> bool {
        std::vector<mpz_class> pot(n);
        mpz_class min_v(scale);
        for (uint32_t a = 0; a < n; ++a) {
            double scaled = std::ceil(est[a] * slack * static_cast<double>(scale));
            if (!std::isfinite(scaled) || scaled < static_cast<double>(scale)) return false;
            pot[a] = mpz_class(scaled);
            if (pot[a] < min_v) return false;
        }
        mpz_class lhs, rhs, w_a, w_e, sc(scale);
        for (uint32_t a = 0; a < n; ++a) {
            w_a = g.weight_sum[a];
            lhs = w_a * pot[a];
            rhs = w_a * sc;
            for (const Edge& e : adj[a]) {
                w_e = e.weight;
                rhs += w_e * pot[e.child];
            }
            if (lhs < rhs) return false;
        }
        return true;
    };

    const std::pair<uint64_t, double> attempts[] = {
        {16, 1.0}, {1024, 1.0}, {65536, 1.0}, {65536, 1.0001}, {1048576, 1.00001}
    };
    bool certified = false;
    for (auto [scale, slack] : attempts) {
        if (try_certify(scale, slack)) {
            certified = true;
            break;
        }
    }
    if (!certified) {
        throw ValidationError("Strict contraction test failed exact rational certificate check");
    }

    g.validated = true;
}

} // namespace gfc
