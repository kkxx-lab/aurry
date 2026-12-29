#include "core/sql_utils.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <sstream>

namespace aurry {

std::string quote_ident(std::string_view name) {
    std::string out;
    out.reserve(name.size() + 2);
    out.push_back('"');
    for (char c : name) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string quote_literal(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('\'');
    for (char c : text) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

bool is_valid_number_literal(std::string_view text) {
    if (text.empty()) return false;
    size_t i = 0;
    if (text[i] == '+' || text[i] == '-') ++i;
    if (i >= text.size()) return false;

    bool has_digits = false;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
        has_digits = true;
        ++i;
    }
    if (i < text.size() && text[i] == '.') {
        ++i;
        while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
            has_digits = true;
            ++i;
        }
    }
    if (!has_digits) return false;
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
        bool has_exp = false;
        while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
            has_exp = true;
            ++i;
        }
        if (!has_exp) return false;
    }
    return i == text.size();
}

std::string format_sql_literal(std::string_view raw, std::string_view value_type) {
    if (value_type == "number") {
        // 去除首尾空白
        size_t s = 0, e = raw.size();
        while (s < e && std::isspace(static_cast<unsigned char>(raw[s]))) ++s;
        while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
        auto trimmed = raw.substr(s, e - s);
        if (is_valid_number_literal(trimmed)) {
            return std::string(trimmed);
        }
        return quote_literal(raw);
    }
    if (value_type == "bool") {
        if (raw == "true" || raw == "TRUE" || raw == "1" || raw == "是") return "TRUE";
        if (raw == "false" || raw == "FALSE" || raw == "0" || raw == "否") return "FALSE";
        return quote_literal(raw);
    }
    if (value_type == "date") {
        return "DATE " + quote_literal(raw);
    }
    if (value_type == "timestamp") {
        return "TIMESTAMP " + quote_literal(raw);
    }
    return quote_literal(raw);
}

std::string format_number_grouped(std::string_view raw_numeric_text, bool enable_grouping) {
    if (!enable_grouping || raw_numeric_text.empty()) {
        return std::string(raw_numeric_text);
    }
    // 跳过已含科学计数法或非纯十进制文本
    for (char c : raw_numeric_text) {
        if (c == 'e' || c == 'E' || c == 'N' || c == 'n' || c == 'I' || c == 'i') {
            return std::string(raw_numeric_text);
        }
    }
    size_t start = 0;
    std::string sign;
    if (raw_numeric_text[0] == '-' || raw_numeric_text[0] == '+') {
        sign.push_back(raw_numeric_text[0]);
        start = 1;
    }
    size_t dot = raw_numeric_text.find('.', start);
    std::string_view int_part = (dot == std::string_view::npos)
                                    ? raw_numeric_text.substr(start)
                                    : raw_numeric_text.substr(start, dot - start);
    std::string_view frac_part = (dot == std::string_view::npos)
                                     ? std::string_view{}
                                     : raw_numeric_text.substr(dot);

    if (int_part.size() <= 3) {
        return std::string(raw_numeric_text);
    }
    for (char c : int_part) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return std::string(raw_numeric_text);
        }
    }

    std::string out;
    out.reserve(raw_numeric_text.size() + int_part.size() / 3);
    out += sign;
    size_t rem = int_part.size() % 3;
    if (rem > 0) {
        out.append(int_part.substr(0, rem));
    }
    for (size_t i = rem; i < int_part.size(); i += 3) {
        if (!out.empty() && out.size() > sign.size()) {
            out.push_back(',');
        }
        out.append(int_part.substr(i, 3));
    }
    out.append(frac_part);
    return out;
}

bool is_long_id_candidate(std::string_view s) {
    size_t start = 0, end = s.size();
    while (start < end && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    std::string_view t = s.substr(start, end - start);
    if (t.empty()) return false;

    // 检查前导零纯数字（例如 "001234", "01"）
    if (t.size() >= 2 && t[0] == '0') {
        bool all_digits = true;
        for (char c : t) {
            if (!std::isdigit(static_cast<unsigned char>(c))) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) return true;
    }

    // 检查 >= 15 位纯数字（避免被双精度浮点或办公软件转成科学计数法）
    size_t idx = (t[0] == '+' || t[0] == '-') ? 1 : 0;
    size_t digit_count = 0;
    for (size_t i = idx; i < t.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(t[i]))) {
            return false;
        }
        ++digit_count;
    }
    return digit_count >= 15;
}

std::string sanitize_table_name(std::string_view raw_name) {
    std::string out;
    out.reserve(raw_name.size() + 4);
    bool prev_underscore = false;
    for (unsigned char c : raw_name) {
        if (c >= 0x80 || std::isalnum(c) || c == '_') {
            out.push_back(static_cast<char>(c));
            prev_underscore = (c == '_');
        } else {
            if (!out.empty() && !prev_underscore) {
                out.push_back('_');
                prev_underscore = true;
            }
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    if (out.empty()) {
        out = "table_1";
    }
    if (std::isdigit(static_cast<unsigned char>(out[0]))) {
        out = "t_" + out;
    }
    if (out.rfind("_aurry_", 0) == 0) {
        out = "u" + out;
    }
    return out;
}

std::string generate_id(std::string_view prefix) {
    static std::atomic<uint64_t> counter{1};
    uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
    std::ostringstream oss;
    oss << prefix << "_" << std::hex << (now_ms & 0xFFFFFFFFULL) << "_" << std::dec << seq;
    return oss.str();
}

} // namespace aurry
