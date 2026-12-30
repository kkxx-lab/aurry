#include "core/sql_utils.hpp"

#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(__APPLE__)
#    include <xlocale.h>
#elif defined(_WIN32)
#    include <locale.h>
#elif defined(__linux__) || defined(__unix__)
#    include <locale.h>
#endif

namespace aurry {

namespace {

template <typename T>
concept HasDoubleFromChars = requires(const char* first, const char* last, T& value) {
    std::from_chars(first, last, value);
};

template <typename T>
[[nodiscard]] bool parse_double_impl(const char* nulSrc, size_t cleanLen, T& out) noexcept {
    if constexpr (HasDoubleFromChars<T>) {
        // C++17/23 zero-locale path on MSVC & GCC libstdc++ (only instantiated when supported)
        const char* first = nulSrc;
        if (*first == '+') ++first; // std::from_chars rejects leading '+'
        T v{};
        auto [ptr, ec] = std::from_chars(first, nulSrc + cleanLen, v);
        if (ec == std::errc{} && ptr == nulSrc + cleanLen && std::isfinite(v)) {
            out = v;
            return true;
        }
        return false;
    } else {
        (void)cleanLen;
        if (!nulSrc || *nulSrc == '\0') return false;
#if defined(__APPLE__) || defined(__linux__) || defined(__unix__)
        struct CLocaleGuard {
            locale_t loc = nullptr;
            CLocaleGuard() noexcept : loc(newlocale(LC_NUMERIC_MASK, "C", nullptr)) {}
            ~CLocaleGuard() {
                if (loc) freelocale(loc);
            }
        };
        static const CLocaleGuard kCLoc;
        char* endPtr = nullptr;
        const double v =
            kCLoc.loc ? strtod_l(nulSrc, &endPtr, kCLoc.loc) : std::strtod(nulSrc, &endPtr);
#elif defined(_WIN32)
        struct CLocaleGuard {
            _locale_t loc = nullptr;
            CLocaleGuard() noexcept : loc(_create_locale(LC_NUMERIC, "C")) {}
            ~CLocaleGuard() {
                if (loc) _free_locale(loc);
            }
        };
        static const CLocaleGuard kCLoc;
        char* endPtr = nullptr;
        const double v =
            kCLoc.loc ? _strtod_l(nulSrc, &endPtr, kCLoc.loc) : std::strtod(nulSrc, &endPtr);
#else
        char* endPtr = nullptr;
        const double v = std::strtod(nulSrc, &endPtr);
#endif
        if (endPtr == nulSrc) return false;
        while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
        if (*endPtr != '\0' || !std::isfinite(v)) return false;
        out = static_cast<T>(v);
        return true;
    }
}

} // namespace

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
        size_t s = 0, e = raw.size();
        while (s < e && std::isspace(static_cast<unsigned char>(raw[s]))) ++s;
        while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
        const auto trimmed = raw.substr(s, e - s);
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
    // 跳过已含科学计数法或 NaN/Inf 文本
    for (char c : raw_numeric_text) {
        if (c == 'e' || c == 'E' || c == 'N' || c == 'n' || c == 'I' || c == 'i') {
            return std::string(raw_numeric_text);
        }
    }
    size_t start = 0;
    char sign_char = '\0';
    if (raw_numeric_text[0] == '-' || raw_numeric_text[0] == '+') {
        sign_char = raw_numeric_text[0];
        start = 1;
    }
    const size_t dot = raw_numeric_text.find('.', start);
    const std::string_view int_part = (dot == std::string_view::npos)
                                          ? raw_numeric_text.substr(start)
                                          : raw_numeric_text.substr(start, dot - start);
    const std::string_view frac_part = (dot == std::string_view::npos)
                                           ? std::string_view{}
                                           : raw_numeric_text.substr(dot);

    if (int_part.size() <= 3) {
        return std::string(raw_numeric_text);
    }
    for (char c : int_part) {
        if (c < '0' || c > '9') {
            return std::string(raw_numeric_text);
        }
    }

    const size_t comma_count = (int_part.size() - 1) / 3;
    std::string out;
    out.resize_and_overwrite(raw_numeric_text.size() + comma_count, [&](char* dst, size_t) noexcept {
        char* p = dst;
        if (sign_char != '\0') *p++ = sign_char;
        const size_t rem = int_part.size() % 3;
        size_t i = 0;
        if (rem > 0) {
            std::memcpy(p, int_part.data(), rem);
            p += rem;
            i = rem;
        }
        for (; i < int_part.size(); i += 3) {
            if (i > 0) *p++ = ',';
            std::memcpy(p, int_part.data() + i, 3);
            p += 3;
        }
        if (!frac_part.empty()) {
            std::memcpy(p, frac_part.data(), frac_part.size());
            p += frac_part.size();
        }
        return static_cast<size_t>(p - dst);
    });
    return out;
}

size_t format_int_grouped_to(int64_t value, bool enable_grouping, std::span<char> out) noexcept {
    char raw[32];
    auto [endPtr, ec] = std::to_chars(raw, raw + sizeof(raw), value);
    if (ec != std::errc{}) return 0;

    const std::string_view sv(raw, static_cast<size_t>(endPtr - raw));
    const bool neg = (!sv.empty() && sv[0] == '-');
    const std::string_view digits = neg ? sv.substr(1) : sv;

    if (!enable_grouping || digits.size() <= 3) {
        if (sv.size() > out.size()) return 0;
        std::memcpy(out.data(), sv.data(), sv.size());
        return sv.size();
    }

    const size_t commas = (digits.size() - 1) / 3;
    const size_t total = sv.size() + commas;
    if (total > out.size()) return 0;

    char* p = out.data();
    if (neg) *p++ = '-';
    const size_t rem = digits.size() % 3;
    size_t i = 0;
    if (rem > 0) {
        std::memcpy(p, digits.data(), rem);
        p += rem;
        i = rem;
    }
    for (; i < digits.size(); i += 3) {
        if (i > 0) *p++ = ',';
        std::memcpy(p, digits.data() + i, 3);
        p += 3;
    }
    return static_cast<size_t>(p - out.data());
}

std::optional<double> parse_double_ascii(std::string_view raw, bool strip_commas) noexcept {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && (raw[start] == ' ' || raw[start] == '\t')) ++start;
    while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t')) --end;
    if (start >= end) return std::nullopt;

    const std::string_view trimmed = raw.substr(start, end - start);

    // Fast stack buffer (covers 99.99% of numeric cells without any heap allocation)
    char stackBuf[128];
    std::string heapFallback;
    const char* nulSrc = nullptr;
    size_t cleanLen = 0;

    if (!strip_commas && trimmed.size() < sizeof(stackBuf)) {
        std::memcpy(stackBuf, trimmed.data(), trimmed.size());
        stackBuf[trimmed.size()] = '\0';
        nulSrc = stackBuf;
        cleanLen = trimmed.size();
    } else if (trimmed.size() < sizeof(stackBuf)) {
        for (char c : trimmed) {
            if (strip_commas && (c == ',' || c == ' ')) continue;
            stackBuf[cleanLen++] = c;
        }
        if (cleanLen == 0) return std::nullopt;
        stackBuf[cleanLen] = '\0';
        nulSrc = stackBuf;
    } else {
        heapFallback.reserve(trimmed.size());
        for (char c : trimmed) {
            if (strip_commas && (c == ',' || c == ' ')) continue;
            heapFallback.push_back(c);
        }
        if (heapFallback.empty()) return std::nullopt;
        nulSrc = heapFallback.c_str();
        cleanLen = heapFallback.size();
    }

    double v = 0.0;
    if (parse_double_impl(nulSrc, cleanLen, v)) {
        return v;
    }
    return std::nullopt;
}

std::optional<int64_t> parse_int64_ascii(std::string_view raw) noexcept {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && (raw[start] == ' ' || raw[start] == '\t')) ++start;
    while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t')) --end;
    if (start >= end) return std::nullopt;

    if (raw[start] == '+') ++start;
    if (start >= end) return std::nullopt;

    int64_t v = 0;
    auto [ptr, ec] = std::from_chars(raw.data() + start, raw.data() + end, v);
    if (ec != std::errc{} || ptr != raw.data() + end) {
        return std::nullopt;
    }
    return v;
}

bool is_long_id_candidate(std::string_view s) {
    size_t start = 0, end = s.size();
    while (start < end && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    const std::string_view t = s.substr(start, end - start);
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
    const size_t idx = (t[0] == '+' || t[0] == '-') ? 1 : 0;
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
    if (out.starts_with("_aurry_")) {
        out = "u" + out;
    }
    return out;
}

std::string generate_id(std::string_view prefix) {
    static std::atomic<uint64_t> counter{1};
    const uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
    const auto now_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());

    // Zero std::ostringstream / zero locale lock: pure C++26 std::to_chars into stack buffer
    char suffixBuf[48];
    char* p = suffixBuf;
    *p++ = '_';
    auto [hexEnd, ec1] = std::to_chars(p, suffixBuf + sizeof(suffixBuf), now_ms & 0xFFFFFFFFULL, 16);
    if (ec1 == std::errc{}) p = hexEnd;
    *p++ = '_';
    auto [decEnd, ec2] = std::to_chars(p, suffixBuf + sizeof(suffixBuf), seq, 10);
    if (ec2 == std::errc{}) p = decEnd;

    const auto suffixLen = static_cast<size_t>(p - suffixBuf);
    std::string out;
    out.resize_and_overwrite(prefix.size() + suffixLen, [&](char* dst, size_t) noexcept {
        if (!prefix.empty()) std::memcpy(dst, prefix.data(), prefix.size());
        std::memcpy(dst + prefix.size(), suffixBuf, suffixLen);
        return prefix.size() + suffixLen;
    });
    return out;
}

} // namespace aurry
