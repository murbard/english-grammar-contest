// Strict GFC v1 binary decoder and schema expander (RULES.md v0.2, Sections 2, 3, 5).
#include "gfc_types.hpp"
#include "unicode_case_16_0_0.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace gfc {
namespace {

struct Reader {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;

    uint8_t byte() {
        if (pos >= size) throw FormatError("Unexpected end of file");
        return data[pos++];
    }

    // Shortest-form unsigned LEB128, at most 5 bytes, value in [0, 2^32 - 1].
    uint32_t u32() {
        uint64_t val = 0;
        for (int i = 0; i < 5; ++i) {
            uint8_t b = byte();
            if (i == 4 && (b & 0xF0) != 0) {
                throw FormatError("LEB128 integer exceeds 32 bits");
            }
            if (i > 0 && b == 0) {
                throw FormatError("Non-canonical (non-shortest-form) LEB128 integer");
            }
            val |= uint64_t(b & 0x7F) << (7 * i);
            if ((b & 0x80) == 0) {
                return static_cast<uint32_t>(val);
            }
        }
        throw FormatError("LEB128 integer exceeds 5 bytes");
    }
};

struct Term {
    bool is_var = false;
    uint32_t index = 0; // constant value or variable index
};

struct Occurrence {
    uint32_t category = 0;
    std::vector<Term> terms;
};

struct Guard {
    uint32_t op = 0; // 0 = eq, 1 = neq, 2 = membership
    uint32_t type_id = 0;
    Term lhs;
    Term rhs;                     // op 0 or 1
    std::vector<uint32_t> values; // op 2 (strictly increasing)
};

Term read_term(Reader& r, uint32_t expected_type,
               const std::vector<uint32_t>& domains,
               const std::vector<uint32_t>& vars,
               bool allow_vars) {
    uint32_t raw = r.u32();
    Term t;
    t.is_var = (raw & 1u) != 0;
    t.index = raw >> 1;
    if (t.is_var) {
        if (!allow_vars) {
            throw FormatError("Variable term not permitted here");
        }
        if (t.index >= vars.size()) {
            throw FormatError("Variable index out of range");
        }
        if (vars[t.index] != expected_type) {
            throw FormatError("Variable type mismatch");
        }
    } else {
        if (t.index >= domains[expected_type]) {
            throw FormatError("Constant value out of domain range");
        }
    }
    return t;
}

Occurrence read_occurrence(Reader& r,
                           const std::vector<uint32_t>& domains,
                           const std::vector<std::vector<uint32_t>>& categories,
                           const std::vector<uint32_t>& vars,
                           bool allow_vars) {
    Occurrence occ;
    occ.category = r.u32();
    if (occ.category >= categories.size()) {
        throw FormatError("Category ID out of range");
    }
    const auto& slots = categories[occ.category];
    occ.terms.reserve(slots.size());
    for (uint32_t t : slots) {
        occ.terms.push_back(read_term(r, t, domains, vars, allow_vars));
    }
    return occ;
}

inline uint32_t eval_term(const Term& t, const std::vector<uint32_t>& env) {
    return t.is_var ? env[t.index] : t.index;
}

bool check_guard(const Guard& g, const std::vector<uint32_t>& env) {
    uint32_t v1 = eval_term(g.lhs, env);
    if (g.op == 0) {
        return v1 == eval_term(g.rhs, env);
    } else if (g.op == 1) {
        return v1 != eval_term(g.rhs, env);
    } else {
        return std::binary_search(g.values.begin(), g.values.end(), v1);
    }
}

std::vector<uint32_t> apply_transform(const std::vector<uint32_t>& src, uint32_t transform_id) {
    std::vector<uint32_t> out = src;
    if (transform_id == 0) {
        return out;
    } else if (transform_id == 1) {
        for (uint32_t& cp : out) cp = simple_lower(cp);
    } else if (transform_id == 2) {
        if (!out.empty()) out[0] = simple_upper(out[0]);
        for (size_t i = 1; i < out.size(); ++i) out[i] = simple_lower(out[i]);
    } else if (transform_id == 3) {
        for (uint32_t& cp : out) cp = simple_upper(cp);
    } else {
        throw FormatError("Invalid terminal transform ID");
    }
    for (uint32_t cp : out) {
        if (cp == 0x0A || cp == 0x0D) {
            throw FormatError("Transformed literal contains forbidden newline");
        }
    }
    return out;
}

} // namespace

Grammar decode_gfc(const std::vector<uint8_t>& data, size_t max_bytes) {
    if (data.size() > max_bytes) {
        throw FormatError("Entry exceeds division byte limit (" +
                          std::to_string(data.size()) + " > " + std::to_string(max_bytes) + ")");
    }
    if (data.size() < 4 ||
        data[0] != 0x47 || data[1] != 0x46 || data[2] != 0x43 || data[3] != 0x01) {
        throw FormatError("Invalid GFC header (expected 47 46 43 01)");
    }

    Reader r{data.data(), data.size(), 4};
    Grammar g;

    // 1. Feature types
    uint32_t num_types = r.u32();
    if (num_types > kMaxFeatureTypes) {
        throw FormatError("Too many feature types");
    }
    g.domains.resize(num_types);
    for (uint32_t i = 0; i < num_types; ++i) {
        uint32_t d = r.u32();
        if (d < 1 || d > kMaxValuesPerType) {
            throw FormatError("Feature domain size out of range [1, 256]");
        }
        g.domains[i] = d;
    }

    // 2. Categories
    uint32_t num_cats = r.u32();
    if (num_cats < 1 || num_cats > kMaxCategories) {
        throw FormatError("Category count out of range [1, 1024]");
    }
    g.categories.resize(num_cats);
    for (uint32_t i = 0; i < num_cats; ++i) {
        uint32_t num_slots = r.u32();
        if (num_slots > kMaxSlotsPerCategory) {
            throw FormatError("Category slot count exceeds 16");
        }
        std::vector<uint32_t> slots(num_slots);
        std::set<uint32_t> seen;
        for (uint32_t s = 0; s < num_slots; ++s) {
            uint32_t tid = r.u32();
            if (tid >= num_types) throw FormatError("Category slot type ID out of range");
            if (!seen.insert(tid).second) {
                throw FormatError("Category declares duplicate feature type");
            }
            slots[s] = tid;
        }
        g.categories[i] = std::move(slots);
    }

    // 3. Weights
    uint32_t num_weights = r.u32();
    if (num_weights < 1 || num_weights > kMaxWeights) {
        throw FormatError("Weight count out of range [1, 65536]");
    }
    g.weights.resize(num_weights);
    for (uint32_t i = 0; i < num_weights; ++i) {
        uint32_t w = r.u32();
        if (w == 0) throw FormatError("Weight must be positive (>= 1)");
        g.weights[i] = w;
    }

    // State interning map (index 0 is always start state)
    std::map<StateKey, uint32_t> state_map;
    auto intern_state = [&](const Occurrence& occ, const std::vector<uint32_t>& env) -> uint32_t {
        StateKey key;
        key.category = occ.category;
        key.slots.reserve(occ.terms.size());
        for (const Term& t : occ.terms) {
            key.slots.push_back(eval_term(t, env));
        }
        auto [it, inserted] = state_map.emplace(std::move(key), static_cast<uint32_t>(g.all_states.size()));
        if (inserted) {
            if (g.all_states.size() >= kMaxGroundStates) {
                throw FormatError("Distinct ground state count exceeds 65,536");
            }
            g.all_states.push_back(it->first);
        }
        return it->second;
    };

    // 4. Start state (constants only)
    Occurrence start_occ = read_occurrence(r, g.domains, g.categories, {}, /*allow_vars=*/false);
    uint32_t start_id = intern_state(start_occ, {});
    if (start_id != 0) throw FormatError("Internal error: start state must have ID 0");

    // 5. Schemas
    uint32_t num_schemas = r.u32();
    if (num_schemas < 1 || num_schemas > kMaxSchemas) {
        throw FormatError("Schema count out of range [1, 262144]");
    }

    uint64_t total_candidates = 0;

    for (uint32_t si = 0; si < num_schemas; ++si) {
        uint32_t num_vars = r.u32();
        if (num_vars > kMaxVarsPerSchema) {
            throw FormatError("Schema variable count exceeds 32");
        }
        std::vector<uint32_t> vars(num_vars);
        uint64_t schema_candidates = 1;
        for (uint32_t v = 0; v < num_vars; ++v) {
            uint32_t tid = r.u32();
            if (tid >= num_types) throw FormatError("Schema variable type ID out of range");
            vars[v] = tid;
            uint64_t dom = g.domains[tid];
            // Checked multiplication against kMaxCandidateAssignments
            if (schema_candidates > kMaxCandidateAssignments / dom) {
                throw FormatError("Candidate variable assignments exceed 16,777,216");
            }
            schema_candidates *= dom;
        }
        if (total_candidates > kMaxCandidateAssignments - schema_candidates) {
            throw FormatError("Total candidate variable assignments exceed 16,777,216");
        }
        total_candidates += schema_candidates;

        Occurrence parent_occ = read_occurrence(r, g.domains, g.categories, vars, true);

        uint32_t kind = r.u32();
        if (kind > 2) throw FormatError("Invalid rule kind (expected 0, 1, or 2)");

        std::vector<uint32_t> literal;
        Occurrence child1, child2;
        if (kind == 0) {
            uint32_t transform_id = r.u32();
            if (transform_id > 3) throw FormatError("Invalid transform ID (expected 0..3)");
            uint32_t byte_len = r.u32();
            if (byte_len < 1 || byte_len > kMaxLiteralUtf8Bytes) {
                throw FormatError("Literal byte length out of range [1, 256]");
            }
            if (r.pos + byte_len > r.size) {
                throw FormatError("Unexpected end of file inside terminal literal");
            }
            std::vector<uint32_t> raw_cps = decode_utf8_strict(r.data + r.pos, byte_len, /*forbid_crlf=*/true);
            r.pos += byte_len;
            if (raw_cps.empty() || raw_cps.size() > kMaxLiteralCodePoints) {
                throw FormatError("Literal code point count out of range [1, 64]");
            }
            literal = apply_transform(raw_cps, transform_id);
            if (literal.empty() || literal.size() > kMaxLiteralCodePoints) {
                throw FormatError("Transformed literal code point count out of range [1, 64]");
            }
        } else if (kind == 1) {
            child1 = read_occurrence(r, g.domains, g.categories, vars, true);
        } else {
            child1 = read_occurrence(r, g.domains, g.categories, vars, true);
            child2 = read_occurrence(r, g.domains, g.categories, vars, true);
        }

        // Guards
        uint32_t num_guards = r.u32();
        if (num_guards > kMaxGuardsPerSchema) {
            throw FormatError("Guard count exceeds 64");
        }
        std::vector<Guard> guards(num_guards);
        for (uint32_t gi = 0; gi < num_guards; ++gi) {
            Guard& gd = guards[gi];
            gd.op = r.u32();
            if (gd.op > 2) throw FormatError("Invalid guard operator (expected 0, 1, or 2)");
            gd.type_id = r.u32();
            if (gd.type_id >= num_types) throw FormatError("Guard type ID out of range");
            gd.lhs = read_term(r, gd.type_id, g.domains, vars, true);
            if (gd.op == 0 || gd.op == 1) {
                gd.rhs = read_term(r, gd.type_id, g.domains, vars, true);
            } else {
                uint32_t set_len = r.u32();
                if (set_len < 1 || set_len > g.domains[gd.type_id]) {
                    throw FormatError("Membership guard set size out of range");
                }
                gd.values.resize(set_len);
                for (uint32_t vi = 0; vi < set_len; ++vi) {
                    uint32_t val = r.u32();
                    if (val >= g.domains[gd.type_id]) {
                        throw FormatError("Membership guard value out of domain range");
                    }
                    if (vi > 0 && val <= gd.values[vi - 1]) {
                        throw FormatError("Membership guard values must be strictly increasing");
                    }
                    gd.values[vi] = val;
                }
            }
        }

        uint32_t weight_idx = r.u32();
        if (weight_idx >= num_weights) {
            throw FormatError("Weight index out of range");
        }
        uint32_t weight = g.weights[weight_idx];

        // Pre-filter single-variable domains using membership & constant eq/neq guards
        // to keep expansion fast while preserving exact assignment order.
        std::vector<std::vector<uint32_t>> domains_for_var(num_vars);
        for (uint32_t v = 0; v < num_vars; ++v) {
            domains_for_var[v].resize(g.domains[vars[v]]);
            for (uint32_t val = 0; val < g.domains[vars[v]]; ++val) {
                domains_for_var[v][val] = val;
            }
        }
        bool impossible = false;
        std::vector<Guard> remaining_guards;
        for (const Guard& gd : guards) {
            if (gd.op == 2 && gd.lhs.is_var) {
                auto& dom = domains_for_var[gd.lhs.index];
                std::vector<uint32_t> next_dom;
                std::set_intersection(dom.begin(), dom.end(),
                                      gd.values.begin(), gd.values.end(),
                                      std::back_inserter(next_dom));
                dom.swap(next_dom);
                if (dom.empty()) { impossible = true; break; }
            } else if (gd.op == 2 && !gd.lhs.is_var) {
                if (!std::binary_search(gd.values.begin(), gd.values.end(), gd.lhs.index)) {
                    impossible = true; break;
                }
            } else if (gd.op == 0 && !gd.lhs.is_var && !gd.rhs.is_var) {
                if (gd.lhs.index != gd.rhs.index) { impossible = true; break; }
            } else if (gd.op == 1 && !gd.lhs.is_var && !gd.rhs.is_var) {
                if (gd.lhs.index == gd.rhs.index) { impossible = true; break; }
            } else {
                remaining_guards.push_back(gd);
            }
        }
        if (impossible) continue;

        // Enumerate surviving assignments in lexicographic order
        std::vector<uint32_t> env(num_vars, 0);
        auto emit_assignment = [&]() {
            for (const Guard& gd : remaining_guards) {
                if (!check_guard(gd, env)) return;
            }
            if (g.all_rules.size() >= kMaxGroundRules) {
                throw FormatError("Ground rule count exceeds 1,000,000");
            }
            GroundRule rule;
            rule.id = static_cast<uint32_t>(g.all_rules.size());
            rule.schema_index = si;
            rule.assignment = env;
            rule.parent = intern_state(parent_occ, env);
            rule.kind = static_cast<uint8_t>(kind);
            if (kind == 0) {
                rule.literal = literal;
            } else if (kind == 1) {
                rule.left = intern_state(child1, env);
            } else {
                rule.left = intern_state(child1, env);
                rule.right = intern_state(child2, env);
            }
            rule.weight = weight;
            g.all_rules.push_back(std::move(rule));
        };

        if (num_vars == 0) {
            emit_assignment();
        } else {
            std::vector<size_t> idx(num_vars, 0);
            while (true) {
                for (uint32_t v = 0; v < num_vars; ++v) env[v] = domains_for_var[v][idx[v]];
                emit_assignment();
                int pos_v = static_cast<int>(num_vars) - 1;
                while (pos_v >= 0 && ++idx[pos_v] == domains_for_var[pos_v].size()) {
                    idx[pos_v] = 0;
                    --pos_v;
                }
                if (pos_v < 0) break;
            }
        }
    }

    if (r.pos != r.size) {
        throw FormatError("Trailing bytes after schema list");
    }
    if (g.all_rules.empty()) {
        throw FormatError("Grammar expanded to zero ground rules");
    }
    return g;
}

} // namespace gfc
