// Reference CLI for GFC v1 grammars (RULES.md v0.2).
// Commands: validate, score, parse, forest, posterior, expected-counts, sample, condition.
#include "gfc_engine.hpp"
#include "gfc_types.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mpfr.h>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace gfc;

std::vector<uint8_t> read_file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("Cannot open file: " + path);
    auto sz = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (sz > 0 && !in.read(reinterpret_cast<char*>(buf.data()), sz)) {
        throw std::runtime_error("Failed reading file: " + path);
    }
    return buf;
}

Division parse_division(const std::string& s) {
    if (s == "tiny") return Division::Tiny;
    if (s == "small") return Division::Small;
    if (s == "medium") return Division::Medium;
    if (s == "large") return Division::Large;
    if (s == "xl") return Division::XL;
    if (s == "open") return Division::Open;
    throw std::invalid_argument("Unknown division: " + s + " (expected tiny|small|medium|large|xl|open)");
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::unordered_map<uint32_t, std::string> load_labels(const std::string& path) {
    std::unordered_map<uint32_t, std::string> labels;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open labels file: " + path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream iss(line);
        std::string id_str, col2, col3, col4;
        if (!std::getline(iss, id_str, '\t')) continue;
        char* endp = nullptr;
        unsigned long id = std::strtoul(id_str.c_str(), &endp, 10);
        if (!endp || *endp != '\0') continue; // skip header row
        std::getline(iss, col2, '\t');
        std::getline(iss, col3, '\t');
        std::getline(iss, col4, '\t');
        std::string label;
        if (!col4.empty()) label = col4;
        else if (!col3.empty()) label = col3;
        else label = col2;
        if (!col2.empty() && label != col2) label = col2 + ":" + label;
        labels[static_cast<uint32_t>(id)] = label;
    }
    return labels;
}

// Build map from ground rule ID -> index in g.rules
std::unordered_map<uint32_t, uint32_t> build_rule_lookup(const Grammar& g) {
    std::unordered_map<uint32_t, uint32_t> m;
    m.reserve(g.rules.size());
    for (uint32_t i = 0; i < g.rules.size(); ++i) m[g.rules[i].id] = i;
    return m;
}

void print_parse_json(const ParseNode& node, const Grammar& g,
                      const std::unordered_map<uint32_t, uint32_t>& rule_lookup,
                      const std::unordered_map<uint32_t, std::string>& labels,
                      std::ostream& os) {
    const GroundRule& r = g.rules[rule_lookup.at(node.rule_id)];
    const StateKey& sk = g.states[node.state];
    os << "{\"state\":" << node.state
       << ",\"category\":" << sk.category;
    if (!sk.slots.empty()) {
        os << ",\"slots\":[";
        for (size_t i = 0; i < sk.slots.size(); ++i) {
            if (i) os << ",";
            os << sk.slots[i];
        }
        os << "]";
    }
    auto lit = labels.find(node.state);
    if (lit != labels.end()) {
        os << ",\"label\":\"" << json_escape(lit->second) << "\"";
    }
    os << ",\"span\":[" << node.start << "," << node.end << "]"
       << ",\"rule_id\":" << r.id
       << ",\"schema_id\":" << r.schema_index;
    if (!r.assignment.empty()) {
        os << ",\"bindings\":[";
        for (size_t i = 0; i < r.assignment.size(); ++i) {
            if (i) os << ",";
            os << r.assignment[i];
        }
        os << "]";
    }
    if (r.kind == 0) {
        os << ",\"literal\":\"" << json_escape(encode_utf8(r.literal)) << "\"";
    } else {
        os << ",\"children\":[";
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (i) os << ",";
            print_parse_json(node.children[i], g, rule_lookup, labels, os);
        }
        os << "]";
    }
    os << "}";
}

void collect_yield(const ParseNode& node, const Grammar& g,
                   const std::unordered_map<uint32_t, uint32_t>& rule_lookup,
                   std::vector<uint32_t>& out) {
    const GroundRule& r = g.rules[rule_lookup.at(node.rule_id)];
    if (r.kind == 0) {
        out.insert(out.end(), r.literal.begin(), r.literal.end());
    } else {
        for (const auto& ch : node.children) collect_yield(ch, g, rule_lookup, out);
    }
}

void print_forest_json(const Forest& f, std::ostream& os) {
    os << "{\"parsed\":" << (f.parsed ? "true" : "false")
       << ",\"root\":" << f.root_id
       << ",\"nodes\":[";
    for (size_t i = 0; i < f.nodes.size(); ++i) {
        if (i) os << ",";
        const ForestNode& nd = f.nodes[i];
        os << "{\"id\":" << nd.id << ",\"state\":" << nd.state
           << ",\"span\":[" << nd.start << "," << nd.end << "],\"edges\":[";
        for (size_t j = 0; j < nd.edges.size(); ++j) {
            if (j) os << ",";
            const ForestEdge& e = nd.edges[j];
            os << "{\"rule_id\":" << e.rule_id;
            if (e.mid >= 0) {
                os << ",\"mid\":" << e.mid << ",\"left\":" << e.left_node << ",\"right\":" << e.right_node;
            } else if (e.left_node != 0 || nd.edges[j].mid == -1) {
                // Distinguish terminal vs unary cleanly
                if (e.left_node != 0) os << ",\"child\":" << e.left_node;
            }
            os << "}";
        }
        os << "]}";
    }
    os << "]}";
}

SpanQuery parse_span_query(int argc, char** argv, int start_idx) {
    if (start_idx + 3 > argc) {
        throw std::invalid_argument("Expected <start> <end> <category> [slot=val ...]");
    }
    SpanQuery q;
    q.start = std::stoi(argv[start_idx]);
    q.end = std::stoi(argv[start_idx + 1]);
    q.category = static_cast<uint32_t>(std::stoul(argv[start_idx + 2]));
    for (int i = start_idx + 3; i < argc; ++i) {
        std::string arg = argv[i];
        auto eq = arg.find('=');
        if (eq == std::string::npos) {
            throw std::invalid_argument("Expected slot=val constraint, got: " + arg);
        }
        uint32_t slot_idx = static_cast<uint32_t>(std::stoul(arg.substr(0, eq)));
        uint32_t val = static_cast<uint32_t>(std::stoul(arg.substr(eq + 1)));
        q.constraints.emplace_back(slot_idx, val);
    }
    if (q.constraints.size() > 16) {
        throw std::invalid_argument("At most 16 slot constraints are allowed");
    }
    return q;
}

std::string format_mpfr6(const mpfr_t x, mpfr_rnd_t rnd) {
    char buf[64];
    mpfr_snprintf(buf, sizeof(buf), "%.6RNf", x);
    (void)rnd;
    return buf;
}

std::string format_mpfr_sci(const mpfr_t x, mpfr_rnd_t rnd) {
    char buf[64];
    if (rnd == MPFR_RNDD) mpfr_snprintf(buf, sizeof(buf), "%.12RDe", x);
    else if (rnd == MPFR_RNDU) mpfr_snprintf(buf, sizeof(buf), "%.12RUe", x);
    else mpfr_snprintf(buf, sizeof(buf), "%.12RNe", x);
    return buf;
}

std::string format_mpfr_rounded(const mpfr_t x, mpfr_rnd_t rnd) {
    mpfr_t tmp;
    mpfr_init2(tmp, 128);
    mpfr_set(tmp, x, rnd);
    char buf[64];
    if (rnd == MPFR_RNDD) mpfr_snprintf(buf, sizeof(buf), "%.6RDf", tmp);
    else if (rnd == MPFR_RNDU) mpfr_snprintf(buf, sizeof(buf), "%.6RUf", tmp);
    else mpfr_snprintf(buf, sizeof(buf), "%.6RNf", tmp);
    mpfr_clear(tmp);
    return buf;
}

void print_usage() {
    std::cerr <<
        "Usage: gfc <command> [options]\n"
        "\n"
        "Commands:\n"
        "  validate <model.gfc> [--division tiny|small|medium|large|xl|open]\n"
        "  score <model.gfc> <segments.txt> [--division ...] [--segments] [--exact]\n"
        "  parse <model.gfc> <segment> [--labels states.tsv]\n"
        "  forest <model.gfc> <segment>\n"
        "  posterior <model.gfc> <segment> <start> <end> <category> [slot=val ...]\n"
        "  expected-counts <model.gfc> <segment>\n"
        "  sample <model.gfc> [--seed N] [--count K]\n"
        "  condition <model.gfc> <segment> <start> <end> <category> [slot=val ...]\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 2;
    }
    std::string cmd = argv[1];
    try {
        if (cmd == "validate") {
            if (argc < 3) { print_usage(); return 2; }
            std::string model_path = argv[2];
            Division div = Division::Open;
            for (int i = 3; i < argc; ++i) {
                if (std::string(argv[i]) == "--division" && i + 1 < argc) {
                    div = parse_division(argv[++i]);
                } else {
                    throw std::invalid_argument(std::string("Unknown option: ") + argv[i]);
                }
            }
            auto data = read_file_bytes(model_path);
            Grammar g = decode_gfc(data, division_max_bytes(div));
            validate_grammar(g);
            std::cout << "VALID " << data.size() << " bytes, "
                      << g.all_rules.size() << " ground rules (" << g.rules.size() << " reachable), "
                      << g.all_states.size() << " states (" << g.num_states << " reachable)\n";
            return 0;
        }

        if (cmd == "score") {
            if (argc < 4) { print_usage(); return 2; }
            std::string model_path = argv[2];
            std::string seg_path = argv[3];
            Division div = Division::Open;
            bool show_segments = false;
            bool exact = false;
            for (int i = 4; i < argc; ++i) {
                std::string a = argv[i];
                if (a == "--division" && i + 1 < argc) div = parse_division(argv[++i]);
                else if (a == "--segments") show_segments = true;
                else if (a == "--exact") exact = true;
                else throw std::invalid_argument("Unknown option: " + a);
            }
            auto data = read_file_bytes(model_path);
            Grammar g = decode_gfc(data, division_max_bytes(div));
            validate_grammar(g);
            Engine eng(g);

            std::ifstream in(seg_path, std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open segments file: " + seg_path);

            mpfr_t loss_lo, loss_hi, tmp_lo, tmp_hi;
            mpfr_inits2(128, loss_lo, loss_hi, tmp_lo, tmp_hi, (mpfr_ptr)nullptr);
            mpfr_set_zero(loss_lo, 0);
            mpfr_set_zero(loss_hi, 0);

            int64_t total_segments = 0;
            int64_t total_chars = 0;
            int64_t unparsed = 0;
            int64_t over_budget = 0;
            double peak_items_per_char = 0.0;
            double peak_ops_per_char = 0.0;

            std::string line;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') {
                    throw FormatError("CR (U+000D) found in segments file; expected LF-only UTF-8");
                }
                if (line.empty()) continue;
                auto cps = decode_utf8_strict(reinterpret_cast<const uint8_t*>(line.data()),
                                              line.size(), /*forbid_crlf=*/true);
                SegmentResult r = eng.score_segment(cps, exact);
                ++total_segments;
                int n = static_cast<int>(cps.size());
                total_chars += n;
                peak_items_per_char = std::max(peak_items_per_char, double(r.items) / n);
                peak_ops_per_char = std::max(peak_ops_per_char, double(r.contributions) / n);
                if (r.over_budget) ++over_budget;

                if (!r.parsed) {
                    ++unparsed;
                    if (show_segments) {
                        std::cout << total_segments << "\t" << n << "\tinf\t"
                                  << r.items << "\t" << r.contributions << "\n";
                    }
                } else {
                    // -log2(prob.hi) <= -log2(P) <= -log2(prob.lo)
                    mpfr_log2(tmp_lo, r.prob.hi, MPFR_RNDU);
                    mpfr_neg(tmp_lo, tmp_lo, MPFR_RNDD);
                    mpfr_add(loss_lo, loss_lo, tmp_lo, MPFR_RNDD);

                    mpfr_log2(tmp_hi, r.prob.lo, MPFR_RNDD);
                    mpfr_neg(tmp_hi, tmp_hi, MPFR_RNDU);
                    mpfr_add(loss_hi, loss_hi, tmp_hi, MPFR_RNDU);

                    if (show_segments) {
                        std::cout << total_segments << "\t" << n << "\t"
                                  << format_mpfr6(tmp_hi, MPFR_RNDN) << "\t"
                                  << r.items << "\t" << r.contributions << "\n";
                    }
                }
            }

            if (total_chars == 0) {
                mpfr_clears(loss_lo, loss_hi, tmp_lo, tmp_hi, (mpfr_ptr)nullptr);
                throw std::runtime_error("Segments file contains zero segments");
            }

            std::string bpc_str = "infinity";
            if (unparsed == 0) {
                if (mpfr_sgn(loss_lo) <= 0) mpfr_set_zero(loss_lo, +1);
                if (mpfr_sgn(loss_hi) <= 0) mpfr_set_zero(loss_hi, +1);
                mpfr_div_si(tmp_lo, loss_lo, total_chars, MPFR_RNDD);
                mpfr_div_si(tmp_hi, loss_hi, total_chars, MPFR_RNDU);
                if (mpfr_zero_p(tmp_lo)) mpfr_set_zero(tmp_lo, +1);
                if (mpfr_zero_p(tmp_hi)) mpfr_set_zero(tmp_hi, +1);
                std::string s_lo = format_mpfr_rounded(tmp_lo, MPFR_RNDN);
                std::string s_hi = format_mpfr_rounded(tmp_hi, MPFR_RNDN);
                if (s_lo == s_hi) {
                    bpc_str = s_lo;
                } else {
                    bpc_str = "[" + format_mpfr_rounded(tmp_lo, MPFR_RNDD) + ", " +
                              format_mpfr_rounded(tmp_hi, MPFR_RNDU) + "]";
                }
            }

            std::cout << std::fixed << std::setprecision(6)
                      << total_segments << " segments, " << total_chars << " code points, "
                      << bpc_str << " BPC, peak items/cp " << peak_items_per_char
                      << ", peak contributions/cp " << peak_ops_per_char
                      << ", unparsed " << unparsed << ", over budget " << over_budget << "\n";

            mpfr_clears(loss_lo, loss_hi, tmp_lo, tmp_hi, (mpfr_ptr)nullptr);
            return (unparsed > 0 || over_budget > 0) ? 1 : 0;
        }

        if (cmd == "parse") {
            if (argc < 4) { print_usage(); return 2; }
            auto data = read_file_bytes(argv[2]);
            std::string seg_str = argv[3];
            std::unordered_map<uint32_t, std::string> labels;
            for (int i = 4; i < argc; ++i) {
                if (std::string(argv[i]) == "--labels" && i + 1 < argc) {
                    labels = load_labels(argv[++i]);
                } else {
                    throw std::invalid_argument(std::string("Unknown option: ") + argv[i]);
                }
            }
            Grammar g = decode_gfc(data);
            validate_grammar(g);
            Engine eng(g);
            auto cps = decode_utf8_strict(reinterpret_cast<const uint8_t*>(seg_str.data()),
                                          seg_str.size(), true);
            auto tree = eng.parse(cps);
            if (!tree) {
                std::cout << "null\n";
                return 1;
            }
            auto rmap = build_rule_lookup(g);
            print_parse_json(*tree, g, rmap, labels, std::cout);
            std::cout << "\n";
            return 0;
        }

        if (cmd == "forest") {
            if (argc < 4) { print_usage(); return 2; }
            auto data = read_file_bytes(argv[2]);
            std::string seg_str = argv[3];
            Grammar g = decode_gfc(data);
            validate_grammar(g);
            Engine eng(g);
            auto cps = decode_utf8_strict(reinterpret_cast<const uint8_t*>(seg_str.data()),
                                          seg_str.size(), true);
            Forest f = eng.forest(cps);
            print_forest_json(f, std::cout);
            std::cout << "\n";
            return f.parsed ? 0 : 1;
        }

        if (cmd == "posterior") {
            if (argc < 7) { print_usage(); return 2; }
            auto data = read_file_bytes(argv[2]);
            std::string seg_str = argv[3];
            SpanQuery q = parse_span_query(argc, argv, 4);
            Grammar g = decode_gfc(data);
            validate_grammar(g);
            Engine eng(g);
            auto cps = decode_utf8_strict(reinterpret_cast<const uint8_t*>(seg_str.data()),
                                          seg_str.size(), true);
            auto post = eng.posterior(cps, q);
            if (!post) {
                std::cerr << "Segment has zero probability; posterior is undefined\n";
                return 1;
            }
            std::cout << "{\"lo\":" << format_mpfr_rounded(post->lo, MPFR_RNDD)
                      << ",\"hi\":" << format_mpfr_rounded(post->hi, MPFR_RNDU) << "}\n";
            return 0;
        }

        if (cmd == "expected-counts") {
            if (argc < 4) { print_usage(); return 2; }
            auto data = read_file_bytes(argv[2]);
            std::string seg_str = argv[3];
            Grammar g = decode_gfc(data);
            validate_grammar(g);
            Engine eng(g);
            auto cps = decode_utf8_strict(reinterpret_cast<const uint8_t*>(seg_str.data()),
                                          seg_str.size(), true);
            auto counts = eng.expected_counts(cps);
            if (counts.empty()) return 1;
            std::cout << std::setprecision(12);
            for (auto [rid, val] : counts) {
                std::cout << rid << "\t" << val << "\n";
            }
            return 0;
        }

        if (cmd == "sample") {
            if (argc < 3) { print_usage(); return 2; }
            auto data = read_file_bytes(argv[2]);
            uint64_t seed = 42;
            int count = 1;
            for (int i = 3; i < argc; ++i) {
                std::string a = argv[i];
                if (a == "--seed" && i + 1 < argc) seed = std::stoull(argv[++i]);
                else if (a == "--count" && i + 1 < argc) count = std::stoi(argv[++i]);
                else throw std::invalid_argument("Unknown option: " + a);
            }
            Grammar g = decode_gfc(data);
            validate_grammar(g);
            Engine eng(g);
            auto rmap = build_rule_lookup(g);
            for (int k = 0; k < count; ++k) {
                ParseNode tree = eng.sample(seed + static_cast<uint64_t>(k));
                std::vector<uint32_t> y;
                collect_yield(tree, g, rmap, y);
                std::cout << encode_utf8(y) << "\n";
            }
            return 0;
        }

        if (cmd == "condition") {
            if (argc < 7) { print_usage(); return 2; }
            auto data = read_file_bytes(argv[2]);
            std::string seg_str = argv[3];
            SpanQuery q = parse_span_query(argc, argv, 4);
            Grammar g = decode_gfc(data);
            validate_grammar(g);
            Engine eng(g);
            auto cps = decode_utf8_strict(reinterpret_cast<const uint8_t*>(seg_str.data()),
                                          seg_str.size(), true);
            auto [prob, f] = eng.condition(cps, q);
            std::cout << "{\"prob_lo\":\"" << format_mpfr_sci(prob.lo, MPFR_RNDD)
                      << "\",\"prob_hi\":\"" << format_mpfr_sci(prob.hi, MPFR_RNDU)
                      << "\",\"forest\":";
            print_forest_json(f, std::cout);
            std::cout << "}\n";
            return f.parsed ? 0 : 1;
        }

        print_usage();
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
