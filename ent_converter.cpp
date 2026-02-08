// ============================================================================
//  ent_converter.cpp - Ultimate Spider-Man (2005) ENT <-> JSON Converter
//  
//  Build with Visual Studio 2026:
//    cl /std:c++20 /EHsc /O2 ent_converter.cpp /Fe:ent_converter.exe
//
//  Or open the provided .sln in Visual Studio.
//
//  Usage:
//    ent_converter.exe --to-json   input.ENT  [output.json]
//    ent_converter.exe --to-ent    input.json [output.ENT]
//    ent_converter.exe --analyze   input.ENT
//
// ============================================================================

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <algorithm>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <optional>
#include <cassert>

// ---------------------------------------------------------------------------
//  Constants
// ---------------------------------------------------------------------------
static constexpr uint32_t SECTION_MARKER = 0x7ACE5BAD;
static constexpr uint32_t UNINIT_PATTERN = 0xCDCDCDCD;
static constexpr uint32_t FREED_PATTERN  = 0xE3E3E3E3;
static constexpr uint32_t BADFOOD_1      = 0x5BADF00D;
static constexpr uint32_t BADFOOD_2      = 0x6BADF00D;

// ---------------------------------------------------------------------------
//  Hash Dictionary for resolving string hashes to names
// ---------------------------------------------------------------------------
static std::unordered_map<uint32_t, std::string> g_hash_dict;

static size_t load_hash_dictionary(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) return 0;

    std::string line;
    while (std::getline(f, line)) {
        // Remove \r if present
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Lines look like: 0xDEADBEEF\tSOME_STRING
        if (line.size() < 4 || line[0] != '0' || line[1] != 'x') continue;
        auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        try {
            uint32_t h = (uint32_t)std::stoul(line.substr(0, tab), nullptr, 16);
            std::string val = line.substr(tab + 1);
            if (!val.empty() && val.size() >= 2) {
                g_hash_dict[h] = val;
            }
        } catch (...) {}
    }
    return g_hash_dict.size();
}

// Try to find dictionary file automatically
static std::string find_dictionary(const std::string& input_path) {
    namespace fs = std::filesystem;
    // Candidate filenames
    static const char* names[] = {
        "string_hash_dictionary.txt",
        "string_hash_dictionary.bin",
    };
    // Search in: same dir as input, current dir, exe dir (if different)
    std::vector<fs::path> dirs;
    dirs.push_back(fs::path(input_path).parent_path());
    dirs.push_back(fs::current_path());

    for (auto& dir : dirs) {
        for (auto& name : names) {
            auto p = dir / name;
            if (fs::exists(p)) return p.string();
        }
    }
    return {};
}

static const std::string* lookup_hash(uint32_t val) {
    if (g_hash_dict.empty()) return nullptr;
    auto it = g_hash_dict.find(val);
    return (it != g_hash_dict.end()) ? &it->second : nullptr;
}

// ---------------------------------------------------------------------------
//  Utility: Read / write entire files
// ---------------------------------------------------------------------------
static std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        std::cerr << "Error: Cannot open file: " << path << "\n";
        return {};
    }
    auto size = f.tellg();
    f.seekg(0);
    std::vector<uint8_t> buf(static_cast<size_t>(size));
    f.read(reinterpret_cast<char*>(buf.data()), size);
    return buf;
}

static bool write_file(const std::string& path, const std::vector<uint8_t>& data) {
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) {
        std::cerr << "Error: Cannot create file: " << path << "\n";
        return false;
    }
    f.write(reinterpret_cast<const char*>(data.data()), data.size());
    return f.good();
}

static bool write_text_file(const std::string& path, const std::string& text) {
    std::ofstream f(path);
    if (!f.is_open()) {
        std::cerr << "Error: Cannot create file: " << path << "\n";
        return false;
    }
    f << text;
    return f.good();
}

static std::string read_text_file(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) {
        std::cerr << "Error: Cannot open file: " << path << "\n";
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(f)),
                        std::istreambuf_iterator<char>());
}

// ---------------------------------------------------------------------------
//  Binary helpers
// ---------------------------------------------------------------------------
static uint32_t read_u32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24);
}

static float read_f32(const uint8_t* p) {
    uint32_t u = read_u32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static void write_u32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(v & 0xFF);
    out.push_back((v >> 8) & 0xFF);
    out.push_back((v >> 16) & 0xFF);
    out.push_back((v >> 24) & 0xFF);
}

// ---------------------------------------------------------------------------
//  Hex encoding / decoding
// ---------------------------------------------------------------------------
static std::string bytes_to_hex(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(len * 2);
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < len; i++) {
        out += hex[data[i] >> 4];
        out += hex[data[i] & 0xF];
    }
    return out;
}

static std::vector<uint8_t> hex_to_bytes(const std::string& hex_str) {
    std::vector<uint8_t> out;
    out.reserve(hex_str.size() / 2);
    for (size_t i = 0; i + 1 < hex_str.size(); i += 2) {
        auto nibble = [](char c) -> uint8_t {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return 0;
        };
        out.push_back((nibble(hex_str[i]) << 4) | nibble(hex_str[i + 1]));
    }
    return out;
}

// ---------------------------------------------------------------------------
//  String detection in binary data
// ---------------------------------------------------------------------------
static bool is_printable_ascii(uint8_t b) {
    return b >= 0x20 && b <= 0x7E;
}

static std::string extract_null_string(const uint8_t* data, size_t max_len) {
    std::string s;
    for (size_t i = 0; i < max_len; i++) {
        if (data[i] == 0) break;
        if (!is_printable_ascii(data[i])) return {};
        s += static_cast<char>(data[i]);
    }
    return s;
}

// ---------------------------------------------------------------------------
//  Data type heuristics for a 4-byte value
// ---------------------------------------------------------------------------
enum class DwordType {
    Zero,
    Marker,      // 0x7ACE5BAD
    DebugFill,   // CDCDCDCD, E3E3E3E3, etc.
    Float,       // Looks like a reasonable IEEE-754 float
    SmallUint,   // 0..65535
    Hash,        // Large value, likely a hash/ID
    Other,       // Unknown
};

static DwordType classify_dword(uint32_t val) {
    if (val == 0) return DwordType::Zero;
    if (val == SECTION_MARKER) return DwordType::Marker;
    if (val == UNINIT_PATTERN || val == FREED_PATTERN ||
        val == BADFOOD_1 || val == BADFOOD_2 ||
        val == 0xCDCDCD00 || val == 0xCDCDCD01 ||
        val == 0xCDCD0000 || val == 0xCDCD0101 ||
        val == 0xE3E3E300 || val == 0xE3E3E3E3)
        return DwordType::DebugFill;

    // Check if it's a plausible float
    float f;
    memcpy(&f, &val, 4);
    if (std::isfinite(f) && f != 0.0f) {
        float abs_f = std::abs(f);
        // Common game float ranges: -1000..1000, or normalized -1..1
        if (abs_f >= 1e-7f && abs_f <= 1e6f) {
            return DwordType::Float;
        }
    }

    if (val <= 0xFFFF) return DwordType::SmallUint;
    return DwordType::Hash;
}

// ---------------------------------------------------------------------------
//  Section info for analysis
// ---------------------------------------------------------------------------
struct SectionInfo {
    uint32_t file_offset;
    uint32_t size;
    std::vector<uint8_t> raw_data;

    // Detected embedded strings with their offsets relative to section start
    struct EmbStr {
        uint32_t local_offset;
        std::string value;
    };
    std::vector<EmbStr> embedded_strings;
};

// ---------------------------------------------------------------------------
//  ENT Parser
// ---------------------------------------------------------------------------
struct EntFile {
    std::string entity_name;
    uint32_t file_size = 0;
    std::vector<SectionInfo> sections;

    // All embedded strings found
    struct GlobalString {
        uint32_t file_offset;
        std::string value;
    };
    std::vector<GlobalString> all_strings;
};

static void find_embedded_strings(const uint8_t* data, size_t len, uint32_t base_offset,
                                   std::vector<EntFile::GlobalString>& out_strings,
                                   std::vector<SectionInfo::EmbStr>& sec_strings) {
    size_t i = 0;
    while (i < len) {
        if (is_printable_ascii(data[i])) {
            size_t start = i;
            while (i < len && is_printable_ascii(data[i])) i++;
            // Must end with null and be at least 4 printable chars with alphabetic content
            size_t str_len = i - start;
            if (str_len >= 4 && i < len && data[i] == 0) {
                std::string s(reinterpret_cast<const char*>(data + start), str_len);
                int alpha = 0, alnum_under = 0, special = 0;
                for (char c : s) {
                    if (std::isalpha(static_cast<unsigned char>(c))) alpha++;
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') alnum_under++;
                    if (c == '?' || c == '@' || c == '<' || c == '>' || c == '{' || c == '}') special++;
                }
                // Require: majority of chars are alphanumeric/underscore/slash/dot,
                // at least 3 alpha chars, and not too many special chars (filters out float garbage)
                bool looks_real = (alpha >= 3) && 
                                  (alnum_under + (int)std::count(s.begin(), s.end(), '/') +
                                   (int)std::count(s.begin(), s.end(), '.') +
                                   (int)std::count(s.begin(), s.end(), '_') >= (int)(str_len * 0.6)) &&
                                  (special <= (int)(str_len * 0.2));
                if (looks_real) {
                    out_strings.push_back({base_offset + (uint32_t)start, s});
                    sec_strings.push_back({(uint32_t)start, s});
                }
            }
        }
        i++;
    }
}

static EntFile parse_ent(const std::vector<uint8_t>& data) {
    EntFile ent;
    ent.file_size = (uint32_t)data.size();

    if (data.size() < 16) {
        std::cerr << "Error: File too small to be a valid ENT file\n";
        return ent;
    }

    // Find all marker positions
    std::vector<uint32_t> marker_positions;
    for (size_t i = 0; i + 3 < data.size(); i++) {
        if (read_u32(&data[i]) == SECTION_MARKER) {
            marker_positions.push_back((uint32_t)i);
        }
    }

    // Build sections: region before first marker, between markers, after last marker
    if (marker_positions.empty()) {
        // No markers found - treat entire file as one section
        SectionInfo sec;
        sec.file_offset = 0;
        sec.size = (uint32_t)data.size();
        sec.raw_data.assign(data.begin(), data.end());
        find_embedded_strings(data.data(), data.size(), 0, ent.all_strings, sec.embedded_strings);
        ent.sections.push_back(std::move(sec));
    } else {
        // Pre-marker region (if first marker isn't at offset 0)
        if (marker_positions[0] > 0) {
            SectionInfo sec;
            sec.file_offset = 0;
            sec.size = marker_positions[0];
            sec.raw_data.assign(data.begin(), data.begin() + sec.size);
            find_embedded_strings(sec.raw_data.data(), sec.size, 0, ent.all_strings, sec.embedded_strings);
            ent.sections.push_back(std::move(sec));
        }

        // Marker-delimited sections
        for (size_t i = 0; i < marker_positions.size(); i++) {
            uint32_t start = marker_positions[i];
            uint32_t end = (i + 1 < marker_positions.size())
                           ? marker_positions[i + 1]
                           : (uint32_t)data.size();

            SectionInfo sec;
            sec.file_offset = start;
            sec.size = end - start;
            sec.raw_data.assign(data.begin() + start, data.begin() + end);
            find_embedded_strings(sec.raw_data.data(), sec.size, start, ent.all_strings, sec.embedded_strings);
            ent.sections.push_back(std::move(sec));
        }
    }

    // Extract entity name - search backwards from end for a recognizable string
    // Entity name is typically ~100-200 bytes from the end
    for (int search_offset = (int)data.size() - 200; search_offset < (int)data.size() - 4; search_offset++) {
        if (search_offset < 0) search_offset = 0;
        // Entity names start with a lowercase letter
        if (!std::isalpha(data[search_offset]) || !std::islower(data[search_offset]))
            continue;
        std::string s = extract_null_string(&data[search_offset], std::min<size_t>(64, data.size() - search_offset));
        if (s.size() >= 4) {
            int alpha = 0;
            bool has_underscore_or_alnum = false;
            for (char c : s) {
                if (std::isalpha(static_cast<unsigned char>(c))) alpha++;
                if (c == '_' || std::isalnum(static_cast<unsigned char>(c))) has_underscore_or_alnum = true;
            }
            // Must look like an identifier: mostly alpha/digit/underscore, no path separators
            if (alpha >= 3 && has_underscore_or_alnum &&
                s.find('/') == std::string::npos && s.find('.') == std::string::npos) {
                ent.entity_name = s;
                break;
            }
        }
    }

    return ent;
}

// ---------------------------------------------------------------------------
//  JSON Escape helpers
// ---------------------------------------------------------------------------
static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04X", (unsigned char)c);
                    out += buf;
                } else {
                    out += c;
                }
                break;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
//  ENT -> JSON Conversion
// ---------------------------------------------------------------------------

// Interpret a section's raw data into annotated dword entries for JSON
struct AnnotatedDword {
    uint32_t offset;    // Relative to section start
    uint32_t raw;
    DwordType type;
    float float_val;
    std::string string_val; // If this starts a string
    uint32_t string_len;    // Length of string (including null terminator in bytes)
    std::string hash_name;  // Resolved name from dictionary (if hash type)
};

static std::vector<AnnotatedDword> annotate_section(const SectionInfo& sec) {
    std::vector<AnnotatedDword> result;
    const uint8_t* d = sec.raw_data.data();
    size_t len = sec.raw_data.size();

    // Build a set of string start offsets
    std::map<uint32_t, std::string> string_starts;
    for (auto& es : sec.embedded_strings) {
        string_starts[es.local_offset] = es.value;
    }

    size_t i = 0;
    while (i + 3 < len) {
        // Check if this offset starts a string
        auto it = string_starts.find((uint32_t)i);
        if (it != string_starts.end()) {
            AnnotatedDword ad;
            ad.offset = (uint32_t)i;
            ad.raw = read_u32(&d[i]);
            ad.type = DwordType::Other;
            ad.float_val = 0;
            ad.string_val = it->second;
            // String + null, aligned to 4 bytes
            uint32_t str_bytes = (uint32_t)(it->second.size() + 1);
            uint32_t aligned = (str_bytes + 3) & ~3u;
            ad.string_len = aligned;
            result.push_back(ad);
            i += aligned;
            continue;
        }

        AnnotatedDword ad;
        ad.offset = (uint32_t)i;
        ad.raw = read_u32(&d[i]);
        ad.type = classify_dword(ad.raw);
        ad.float_val = read_f32(&d[i]);
        ad.string_len = 0;

        // Try to resolve hash from dictionary
        if (ad.type == DwordType::Hash || ad.type == DwordType::SmallUint) {
            auto* name = lookup_hash(ad.raw);
            if (name) {
                ad.hash_name = *name;
                // Reclassify as hash if it was SmallUint but has a name
                ad.type = DwordType::Hash;
            }
        }

        result.push_back(ad);
        i += 4;
    }

    // Handle trailing bytes (< 4)
    if (i < len) {
        AnnotatedDword ad;
        ad.offset = (uint32_t)i;
        ad.raw = 0;
        for (size_t j = i; j < len; j++) {
            ad.raw |= (d[j] << ((j - i) * 8));
        }
        ad.type = DwordType::Other;
        ad.float_val = 0;
        ad.string_len = 0;
        result.push_back(ad);
    }

    return result;
}

static std::string ent_to_json(const EntFile& ent, const std::string& source_name, bool annotated = true) {
    std::ostringstream out;
    out << std::setprecision(9);

    out << "{\n";
    out << "  \"format\": \"USM_ENT_v1\",\n";
    out << "  \"source_file\": \"" << json_escape(source_name) << "\",\n";
    out << "  \"file_size\": " << ent.file_size << ",\n";
    out << "  \"entity_name\": \"" << json_escape(ent.entity_name) << "\",\n";
    out << "  \"section_count\": " << ent.sections.size() << ",\n";
    if (!g_hash_dict.empty()) {
        out << "  \"hash_dictionary_loaded\": true,\n";
        out << "  \"hash_dictionary_size\": " << g_hash_dict.size() << ",\n";
    }

    // Embedded strings summary
    out << "  \"embedded_strings\": [\n";
    for (size_t i = 0; i < ent.all_strings.size(); i++) {
        auto& s = ent.all_strings[i];
        out << "    { \"offset\": " << s.file_offset
            << ", \"value\": \"" << json_escape(s.value) << "\" }";
        if (i + 1 < ent.all_strings.size()) out << ",";
        out << "\n";
    }
    out << "  ],\n";

    // Sections
    out << "  \"sections\": [\n";
    for (size_t si = 0; si < ent.sections.size(); si++) {
        auto& sec = ent.sections[si];
        out << "    {\n";
        out << "      \"index\": " << si << ",\n";
        out << "      \"file_offset\": " << sec.file_offset << ",\n";
        out << "      \"size\": " << sec.size << ",\n";

        // Is this a marker section?
        bool has_marker = (sec.size >= 4 && read_u32(sec.raw_data.data()) == SECTION_MARKER);
        if (has_marker) {
            out << "      \"starts_with_marker\": true,\n";
        }

        // Embedded strings in this section
        if (!sec.embedded_strings.empty()) {
            out << "      \"strings\": [\n";
            for (size_t j = 0; j < sec.embedded_strings.size(); j++) {
                auto& es = sec.embedded_strings[j];
                out << "        { \"local_offset\": " << es.local_offset
                    << ", \"value\": \"" << json_escape(es.value) << "\" }";
                if (j + 1 < sec.embedded_strings.size()) out << ",";
                out << "\n";
            }
            out << "      ],\n";
        }

        if (annotated && sec.size <= 4096) {
            // Annotated view for smaller sections
            auto dwords = annotate_section(sec);
            out << "      \"annotated_data\": [\n";
            for (size_t di = 0; di < dwords.size(); di++) {
                auto& ad = dwords[di];
                out << "        { ";
                out << "\"off\": " << ad.offset;

                char hex_buf[16];
                snprintf(hex_buf, sizeof(hex_buf), "%08X", ad.raw);
                out << ", \"hex\": \"" << hex_buf << "\"";

                if (!ad.string_val.empty()) {
                    out << ", \"type\": \"string\"";
                    out << ", \"string\": \"" << json_escape(ad.string_val) << "\"";
                    out << ", \"string_bytes\": " << ad.string_len;
                } else {
                    switch (ad.type) {
                        case DwordType::Zero:
                            out << ", \"type\": \"zero\"";
                            break;
                        case DwordType::Marker:
                            out << ", \"type\": \"marker\"";
                            break;
                        case DwordType::DebugFill:
                            out << ", \"type\": \"debug_fill\"";
                            break;
                        case DwordType::Float:
                            out << ", \"type\": \"float\", \"value\": " << ad.float_val;
                            break;
                        case DwordType::SmallUint:
                            out << ", \"type\": \"uint\", \"value\": " << ad.raw;
                            break;
                        case DwordType::Hash:
                            out << ", \"type\": \"hash\"";
                            if (!ad.hash_name.empty()) {
                                out << ", \"name\": \"" << json_escape(ad.hash_name) << "\"";
                            }
                            break;
                        default:
                            out << ", \"type\": \"raw\"";
                            break;
                    }
                }
                out << " }";
                if (di + 1 < dwords.size()) out << ",";
                out << "\n";
            }
            out << "      ],\n";
        }

        // Raw hex (always included for perfect roundtrip)
        // Split into 64-byte lines for readability
        out << "      \"raw_hex\": [\n";
        const size_t LINE_BYTES = 64;
        for (size_t off = 0; off < sec.raw_data.size(); off += LINE_BYTES) {
            size_t chunk = std::min(LINE_BYTES, sec.raw_data.size() - off);
            out << "        \"" << bytes_to_hex(&sec.raw_data[off], chunk) << "\"";
            if (off + chunk < sec.raw_data.size()) out << ",";
            out << "\n";
        }
        out << "      ]\n";

        out << "    }";
        if (si + 1 < ent.sections.size()) out << ",";
        out << "\n";
    }
    out << "  ]\n";
    out << "}\n";

    return out.str();
}

// ---------------------------------------------------------------------------
//  JSON -> ENT Conversion (minimal JSON parser for our known format)
// ---------------------------------------------------------------------------

// Minimal JSON tokenizer/parser
class JsonParser {
public:
    explicit JsonParser(const std::string& text) : m_text(text), m_pos(0) {}

    // Skip whitespace
    void skip_ws() {
        while (m_pos < m_text.size() && (m_text[m_pos] == ' ' || m_text[m_pos] == '\t' ||
               m_text[m_pos] == '\n' || m_text[m_pos] == '\r'))
            m_pos++;
    }

    char peek() {
        skip_ws();
        return m_pos < m_text.size() ? m_text[m_pos] : '\0';
    }

    char next() {
        skip_ws();
        return m_pos < m_text.size() ? m_text[m_pos++] : '\0';
    }

    void expect(char c) {
        char got = next();
        if (got != c) {
            std::cerr << "JSON parse error at pos " << m_pos << ": expected '"
                      << c << "', got '" << got << "'\n";
        }
    }

    // Parse a JSON string (returns unescaped content)
    std::string parse_string() {
        expect('"');
        std::string result;
        while (m_pos < m_text.size()) {
            char c = m_text[m_pos++];
            if (c == '"') return result;
            if (c == '\\') {
                if (m_pos >= m_text.size()) break;
                char esc = m_text[m_pos++];
                switch (esc) {
                    case '"': result += '"'; break;
                    case '\\': result += '\\'; break;
                    case 'n': result += '\n'; break;
                    case 'r': result += '\r'; break;
                    case 't': result += '\t'; break;
                    case 'u': {
                        // Parse 4 hex digits
                        std::string hex_str = m_text.substr(m_pos, 4);
                        m_pos += 4;
                        int code = std::stoi(hex_str, nullptr, 16);
                        result += (char)code; // simplified
                        break;
                    }
                    default: result += esc; break;
                }
            } else {
                result += c;
            }
        }
        return result;
    }

    // Parse a number (as string, to handle both int and float)
    std::string parse_number_str() {
        skip_ws();
        std::string num;
        while (m_pos < m_text.size()) {
            char c = m_text[m_pos];
            if (c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E' ||
                (c >= '0' && c <= '9')) {
                num += c;
                m_pos++;
            } else {
                break;
            }
        }
        return num;
    }

    double parse_number() {
        return std::stod(parse_number_str());
    }

    int64_t parse_int() {
        return std::stoll(parse_number_str());
    }

    // Parse boolean
    bool parse_bool() {
        skip_ws();
        if (m_text.substr(m_pos, 4) == "true") { m_pos += 4; return true; }
        if (m_text.substr(m_pos, 5) == "false") { m_pos += 5; return false; }
        std::cerr << "JSON parse error: expected bool at pos " << m_pos << "\n";
        return false;
    }

    // Skip any JSON value
    void skip_value() {
        skip_ws();
        char c = peek();
        if (c == '"') { parse_string(); return; }
        if (c == '{') { skip_object(); return; }
        if (c == '[') { skip_array(); return; }
        if (c == 't' || c == 'f') { parse_bool(); return; }
        if (c == 'n') { m_pos += 4; return; } // null
        parse_number_str();
    }

    void skip_object() {
        expect('{');
        if (peek() == '}') { next(); return; }
        while (true) {
            parse_string(); // key
            expect(':');
            skip_value();
            if (peek() == ',') { next(); continue; }
            break;
        }
        expect('}');
    }

    void skip_array() {
        expect('[');
        if (peek() == ']') { next(); return; }
        while (true) {
            skip_value();
            if (peek() == ',') { next(); continue; }
            break;
        }
        expect(']');
    }

    size_t pos() const { return m_pos; }
    bool eof() const { return m_pos >= m_text.size(); }

private:
    const std::string& m_text;
    size_t m_pos;
};

static std::vector<uint8_t> json_to_ent(const std::string& json_text) {
    std::vector<uint8_t> result;
    JsonParser jp(json_text);

    jp.expect('{');

    // We need to find "sections" array and reconstruct from raw_hex
    while (jp.peek() != '}' && !jp.eof()) {
        std::string key = jp.parse_string();
        jp.expect(':');

        if (key == "sections") {
            jp.expect('[');

            while (jp.peek() != ']' && !jp.eof()) {
                // Parse section object
                jp.expect('{');

                std::vector<std::string> hex_lines;

                while (jp.peek() != '}' && !jp.eof()) {
                    std::string sec_key = jp.parse_string();
                    jp.expect(':');

                    if (sec_key == "raw_hex") {
                        jp.expect('[');
                        while (jp.peek() != ']' && !jp.eof()) {
                            hex_lines.push_back(jp.parse_string());
                            if (jp.peek() == ',') jp.next();
                        }
                        jp.expect(']');
                    } else {
                        jp.skip_value();
                    }

                    if (jp.peek() == ',') jp.next();
                }
                jp.expect('}');

                // Reconstruct section bytes from hex lines
                for (auto& line : hex_lines) {
                    auto bytes = hex_to_bytes(line);
                    result.insert(result.end(), bytes.begin(), bytes.end());
                }

                if (jp.peek() == ',') jp.next();
            }
            jp.expect(']');
        } else {
            jp.skip_value();
        }

        if (jp.peek() == ',') jp.next();
    }

    return result;
}

// ---------------------------------------------------------------------------
//  Analysis mode - print human-readable summary
// ---------------------------------------------------------------------------
static void analyze_ent(const EntFile& ent, const std::string& filename) {
    std::cout << "========================================\n";
    std::cout << "  ENT File Analysis\n";
    std::cout << "========================================\n";
    std::cout << "File:          " << filename << "\n";
    std::cout << "Size:          " << ent.file_size << " bytes\n";
    std::cout << "Entity Name:   " << (ent.entity_name.empty() ? "(not found)" : ent.entity_name) << "\n";
    std::cout << "Sections:      " << ent.sections.size() << "\n";
    if (!g_hash_dict.empty()) {
        std::cout << "Dictionary:    " << g_hash_dict.size() << " entries loaded\n";
    }
    std::cout << "\n";

    // Section summary
    std::cout << "--- Section Layout ---\n";
    std::map<uint32_t, int> size_histogram;
    for (size_t i = 0; i < ent.sections.size(); i++) {
        auto& sec = ent.sections[i];
        bool has_marker = (sec.size >= 4 && read_u32(sec.raw_data.data()) == SECTION_MARKER);

        std::cout << "  [" << std::setw(3) << i << "] offset=0x"
                  << std::hex << std::setw(6) << std::setfill('0') << sec.file_offset
                  << std::dec << std::setfill(' ')
                  << "  size=" << std::setw(6) << sec.size;
        if (has_marker) std::cout << "  MARKER";

        // Show strings in this section
        for (auto& es : sec.embedded_strings) {
            std::cout << "  str=\"" << es.value << "\"";
        }
        std::cout << "\n";
        size_histogram[sec.size]++;
    }

    std::cout << "\n--- Section Size Distribution ---\n";
    for (auto& [sz, cnt] : size_histogram) {
        std::cout << "  " << std::setw(6) << sz << " bytes: " << cnt << " section(s)\n";
    }

    std::cout << "\n--- Embedded Strings (" << ent.all_strings.size() << " found) ---\n";
    for (auto& s : ent.all_strings) {
        std::cout << "  0x" << std::hex << std::setw(6) << std::setfill('0') << s.file_offset
                  << std::dec << std::setfill(' ')
                  << ": \"" << s.value << "\"\n";
    }

    // Resolved hashes section (if dictionary loaded)
    if (!g_hash_dict.empty()) {
        std::cout << "\n--- Resolved Hashes ---\n";
        int count = 0;
        for (auto& sec : ent.sections) {
            const uint8_t* d = sec.raw_data.data();
            for (size_t off = 0; off + 3 < sec.size; off += 4) {
                uint32_t val = read_u32(&d[off]);
                auto* name = lookup_hash(val);
                if (name) {
                    std::cout << "  0x" << std::hex << std::setw(6) << std::setfill('0')
                              << (sec.file_offset + off) << std::dec << std::setfill(' ')
                              << ": 0x" << std::hex << std::setw(8) << std::setfill('0')
                              << val << std::dec << std::setfill(' ')
                              << " = \"" << *name << "\"\n";
                    count++;
                }
            }
        }
        std::cout << "  Total: " << count << " resolved hashes\n";
    }

    // Data type analysis of first section (header)
    if (!ent.sections.empty()) {
        auto& header = ent.sections[0];
        std::cout << "\n--- Header Analysis (first section, " << header.size << " bytes) ---\n";
        const uint8_t* d = header.raw_data.data();
        for (size_t off = 0; off + 3 < header.size && off < 256; off += 4) {
            uint32_t val = read_u32(&d[off]);
            float fval = read_f32(&d[off]);
            auto dtype = classify_dword(val);

            std::cout << "  [0x" << std::hex << std::setw(4) << std::setfill('0')
                      << (header.file_offset + off)
                      << std::dec << std::setfill(' ') << "] ";

            char hex_buf[16];
            snprintf(hex_buf, sizeof(hex_buf), "0x%08X", val);
            std::cout << hex_buf;

            switch (dtype) {
                case DwordType::Zero:      std::cout << "  (zero)"; break;
                case DwordType::Marker:    std::cout << "  (SECTION_MARKER)"; break;
                case DwordType::DebugFill: std::cout << "  (debug_fill)"; break;
                case DwordType::Float:     std::cout << "  (float: " << fval << ")"; break;
                case DwordType::SmallUint: {
                    auto* name = lookup_hash(val);
                    if (name) std::cout << "  (\"" << *name << "\")";
                    else std::cout << "  (uint: " << val << ")";
                    break;
                }
                case DwordType::Hash: {
                    auto* name = lookup_hash(val);
                    if (name) std::cout << "  (\"" << *name << "\")";
                    else std::cout << "  (hash/id)";
                    break;
                }
                default: break;
            }
            std::cout << "\n";
        }
    }

    std::cout << "\n========================================\n";
}

// ---------------------------------------------------------------------------
//  Main
// ---------------------------------------------------------------------------
static void print_usage(const char* exe) {
    std::cout << "Ultimate Spider-Man ENT <-> JSON Converter\n\n"
              << "Usage:\n"
              << "  " << exe << " --to-json  <input.ENT> [output.json] [--dict <hash_dict.txt>]\n"
              << "  " << exe << " --to-ent   <input.json> [output.ENT]\n"
              << "  " << exe << " --analyze  <input.ENT>  [--dict <hash_dict.txt>]\n"
              << "\n"
              << "Options:\n"
              << "  --to-json   Convert an ENT binary file to annotated JSON\n"
              << "  --to-ent    Convert a JSON file back to ENT binary (roundtrip)\n"
              << "  --analyze   Print a human-readable analysis of the ENT file\n"
              << "  --dict      Path to string_hash_dictionary.txt for hash name resolution\n"
              << "              (auto-detected in input dir or current dir if not specified)\n"
              << "\n"
              << "If no output file is specified, the default is:\n"
              << "  input.ENT  -> input.json\n"
              << "  input.json -> input.ENT\n"
              << "\n"
              << "The JSON format preserves all raw hex data for bit-perfect roundtrips,\n"
              << "plus annotated type information for human readability.\n"
              << "When a hash dictionary is loaded, hash values are resolved to names\n"
              << "(bone names, sound events, material types, etc.).\n"
              << "\n"
              << "Format: USM_ENT_v1 (Ultimate Spider-Man 2005 PC Entity)\n";
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 1;
    }

    std::string mode = argv[1];
    std::string input_path = argv[2];
    std::string output_path;
    std::string dict_path;

    // Parse remaining args
    for (int i = 3; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--dict" && i + 1 < argc) {
            dict_path = argv[++i];
        } else if (output_path.empty() && arg[0] != '-') {
            output_path = arg;
        }
    }

    // Auto-discover dictionary if not explicitly set
    if (dict_path.empty()) {
        dict_path = find_dictionary(input_path);
    }

    // Load dictionary if available (for --to-json and --analyze)
    if (!dict_path.empty() && mode != "--to-ent") {
        size_t n = load_hash_dictionary(dict_path);
        if (n > 0) {
            std::cout << "Dictionary: Loaded " << n << " hash entries from "
                      << dict_path << "\n";
        }
    }

    namespace fs = std::filesystem;

    if (mode == "--to-json") {
        auto data = read_file(input_path);
        if (data.empty()) return 1;

        auto ent = parse_ent(data);
        std::string filename = fs::path(input_path).filename().string();
        std::string json = ent_to_json(ent, filename);

        if (output_path.empty()) {
            output_path = fs::path(input_path).replace_extension(".json").string();
        }

        if (!write_text_file(output_path, json)) return 1;

        std::cout << "Converted: " << input_path << " -> " << output_path << "\n";
        std::cout << "Entity:    " << (ent.entity_name.empty() ? "(unknown)" : ent.entity_name) << "\n";
        std::cout << "Sections:  " << ent.sections.size() << "\n";
        std::cout << "Strings:   " << ent.all_strings.size() << "\n";
        if (!g_hash_dict.empty()) {
            // Count resolved hashes
            int resolved = 0;
            for (auto& sec : ent.sections) {
                const uint8_t* d = sec.raw_data.data();
                for (size_t off = 0; off + 3 < sec.size; off += 4) {
                    if (lookup_hash(read_u32(&d[off]))) resolved++;
                }
            }
            std::cout << "Resolved:  " << resolved << " hash values\n";
        }

    } else if (mode == "--to-ent") {
        std::string json = read_text_file(input_path);
        if (json.empty()) return 1;

        auto data = json_to_ent(json);
        if (data.empty()) {
            std::cerr << "Error: Failed to reconstruct ENT data from JSON\n";
            return 1;
        }

        if (output_path.empty()) {
            output_path = fs::path(input_path).replace_extension(".ENT").string();
        }

        if (!write_file(output_path, data)) return 1;

        std::cout << "Converted: " << input_path << " -> " << output_path << "\n";
        std::cout << "Size:      " << data.size() << " bytes\n";

    } else if (mode == "--analyze") {
        auto data = read_file(input_path);
        if (data.empty()) return 1;

        auto ent = parse_ent(data);
        analyze_ent(ent, input_path);

    } else {
        std::cerr << "Unknown mode: " << mode << "\n";
        print_usage(argv[0]);
        return 1;
    }

    return 0;
}
