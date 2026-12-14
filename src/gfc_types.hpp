// Core types, contest limits (RULES.md v0.2), and strict UTF-8 utilities.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace gfc {

// Contest size divisions (Section 1)
enum class Division { Tiny, Small, Medium, Large, XL, Open };

inline size_t division_max_bytes(Division d) {
    switch (d) {
        case Division::Tiny:   return 4096;
        case Division::Small:  return 16384;
        case Division::Medium: return 65536;
        case Division::Large:  return 262144;
        case Division::XL:     return 1048576;
        case Division::Open:   return 4194304;
    }
    return 4194304;
}

// Grammar language limits (Section 2, v0.2)
inline constexpr uint32_t kMaxCategories            = 1024;
inline constexpr uint32_t kMaxFeatureTypes          = 256;
inline constexpr uint32_t kMaxValuesPerType         = 256;
inline constexpr uint32_t kMaxSlotsPerCategory      = 16;
inline constexpr uint32_t kMaxVarsPerSchema         = 32;
inline constexpr uint32_t kMaxGuardsPerSchema       = 64;
inline constexpr uint32_t kMaxSchemas               = 262144;
inline constexpr uint32_t kMaxWeights               = 65536;
inline constexpr uint32_t kMaxLiteralCodePoints     = 64;
inline constexpr uint32_t kMaxLiteralUtf8Bytes      = 256;
inline constexpr uint64_t kMaxCandidateAssignments  = 16777216;
inline constexpr uint32_t kMaxGroundRules           = 1000000;
inline constexpr uint32_t kMaxGroundStates          = 65536;
inline constexpr uint32_t kMaxOutgoingPerState      = 4096;
inline constexpr uint32_t kMaxSegmentCodePoints     = 512;

// Resource accounting limits (Section 8)
inline constexpr int64_t kMaxItemsPerChar           = 4096;
inline constexpr int64_t kMaxContributionsPerChar   = 100000;

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct ValidationError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct StateKey {
    uint32_t category = 0;
    std::vector<uint32_t> slots;

    bool operator==(const StateKey& o) const {
        return category == o.category && slots == o.slots;
    }
    bool operator<(const StateKey& o) const {
        if (category != o.category) return category < o.category;
        return slots < o.slots;
    }
};

struct GroundRule {
    uint32_t id = 0;               // 0-based ground rule ID (in expansion order)
    uint32_t schema_index = 0;     // originating schema index
    std::vector<uint32_t> assignment; // local variable values
    uint32_t parent = 0;           // state ID
    uint8_t kind = 0;              // 0 = terminal, 1 = unary, 2 = binary
    uint32_t left = 0;             // child 0 (kind 1 or 2)
    uint32_t right = 0;            // child 1 (kind 2)
    std::vector<uint32_t> literal; // emitted Unicode scalar values (kind 0)
    uint32_t weight = 0;           // raw integer weight in [1, 2^32-1]
};

struct Grammar {
    // Raw declarations
    std::vector<uint32_t> domains;                // feature type -> domain size
    std::vector<std::vector<uint32_t>> categories;// category -> slot type IDs
    std::vector<uint32_t> weights;                // named weights

    // Expanded ground grammar (all states and rules before pruning unreachable)
    std::vector<StateKey> all_states;             // index 0 is start state
    std::vector<GroundRule> all_rules;

    // Validated reachable subgraph (populated by validate_grammar)
    bool validated = false;
    uint32_t num_states = 0;                      // reachable state count
    std::vector<StateKey> states;                 // reachable state ID -> StateKey (0 = start)
    std::vector<GroundRule> rules;                // reachable rules (parent/left/right remapped)
    std::vector<uint64_t> weight_sum;             // W(A) = sum of outgoing weights per reachable state
    std::vector<uint32_t> unary_topo;             // reachable states in unary DAG order (children first)
};

// Strict UTF-8 decoding (rejects overlongs, surrogates, >U+10FFFF, truncated sequences).
// If forbid_crlf is true, also rejects U+000A and U+000D per Section 3.
inline std::vector<uint32_t> decode_utf8_strict(const uint8_t* data, size_t len, bool forbid_crlf) {
    std::vector<uint32_t> out;
    out.reserve(len);
    size_t i = 0;
    while (i < len) {
        uint8_t b0 = data[i];
        uint32_t cp = 0;
        if (b0 < 0x80) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0) == 0xC0) {
            if (i + 1 >= len) throw FormatError("Truncated 2-byte UTF-8 sequence");
            uint8_t b1 = data[i + 1];
            if ((b1 & 0xC0) != 0x80) throw FormatError("Invalid UTF-8 continuation byte");
            cp = ((uint32_t)(b0 & 0x1F) << 6) | (uint32_t)(b1 & 0x3F);
            if (cp < 0x80) throw FormatError("Overlong 2-byte UTF-8 sequence");
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0) {
            if (i + 2 >= len) throw FormatError("Truncated 3-byte UTF-8 sequence");
            uint8_t b1 = data[i + 1], b2 = data[i + 2];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
                throw FormatError("Invalid UTF-8 continuation byte");
            cp = ((uint32_t)(b0 & 0x0F) << 12) | ((uint32_t)(b1 & 0x3F) << 6) | (uint32_t)(b2 & 0x3F);
            if (cp < 0x800) throw FormatError("Overlong 3-byte UTF-8 sequence");
            if (cp >= 0xD800 && cp <= 0xDFFF) throw FormatError("UTF-8 surrogate code point");
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0) {
            if (i + 3 >= len) throw FormatError("Truncated 4-byte UTF-8 sequence");
            uint8_t b1 = data[i + 1], b2 = data[i + 2], b3 = data[i + 3];
            if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
                throw FormatError("Invalid UTF-8 continuation byte");
            cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint32_t)(b1 & 0x3F) << 12) |
                 ((uint32_t)(b2 & 0x3F) << 6) | (uint32_t)(b3 & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) throw FormatError("Invalid 4-byte UTF-8 code point");
            i += 4;
        } else {
            throw FormatError("Invalid UTF-8 leading byte");
        }
        if (forbid_crlf && (cp == 0x0A || cp == 0x0D)) {
            throw FormatError("Forbidden newline character (U+000A or U+000D) in alphabet");
        }
        out.push_back(cp);
    }
    return out;
}

inline std::string encode_utf8(const std::vector<uint32_t>& cps) {
    std::string out;
    out.reserve(cps.size());
    for (uint32_t cp : cps) {
        if (cp < 0x80) {
            out.push_back((char)cp);
        } else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// Decoder & validator entry points
Grammar decode_gfc(const std::vector<uint8_t>& data, size_t max_bytes = division_max_bytes(Division::Open));
void validate_grammar(Grammar& g);

} // namespace gfc
