#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <locale.h>
#include <string>
#include <string_view>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace aurry::ingest_detail {

// 线程安全 C Locale 封装，用于 Apple libc++ 缺失 std::from_chars(double) 时的区域无关浮点解析
inline locale_t get_c_locale() noexcept {
    struct Holder {
        locale_t loc = nullptr;
        Holder() : loc(newlocale(LC_NUMERIC_MASK, "C", nullptr)) {}
        ~Holder() {
            if (loc != nullptr) {
                freelocale(loc);
            }
        }
    };
    static Holder holder;
    return holder.loc;
}

[[nodiscard]] inline bool parse_double_c(std::string_view sv, double& out) noexcept {
    // 去除首尾空白
    size_t s = 0;
    size_t e = sv.size();
    while (s < e && (sv[s] == ' ' || sv[s] == '\t' || sv[s] == '\r' || sv[s] == '\n')) ++s;
    while (e > s && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
    if (s >= e) return false;
    std::string buf(sv.substr(s, e - s));
    char* end = nullptr;
    errno = 0;
    double val = strtod_l(buf.c_str(), &end, get_c_locale());
    if (end != buf.c_str() + buf.size() || errno == ERANGE || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] inline bool parse_int64_strict(std::string_view sv, int64_t& out) noexcept {
    size_t s = 0;
    size_t e = sv.size();
    while (s < e && (sv[s] == ' ' || sv[s] == '\t' || sv[s] == '\r' || sv[s] == '\n')) ++s;
    while (e > s && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
    if (s >= e) return false;
    auto trimmed = sv.substr(s, e - s);
    // std::from_chars 不接受前导 '+'
    if (trimmed[0] == '+') {
        trimmed.remove_prefix(1);
        if (trimmed.empty()) return false;
    }
    int64_t val = 0;
    auto [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), val);
    if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size()) {
        return false;
    }
    out = val;
    return true;
}

// ============================================================================
// Howard Hinnant 无时区日历算法：公历日期 <-> Unix 纪元天数（1970-01-01 = 0）
// ============================================================================

[[nodiscard]] constexpr int32_t days_from_civil(int32_t y, uint32_t m, uint32_t d) noexcept {
    y -= (m <= 2) ? 1 : 0;
    const int32_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153 * (m + (m > 2 ? -3u : 9u)) + 2) / 5 + d - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

struct CivilDate {
    int32_t year = 1970;
    uint32_t month = 1;
    uint32_t day = 1;
};

[[nodiscard]] constexpr CivilDate civil_from_days(int32_t z) noexcept {
    z += 719468;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = static_cast<uint32_t>(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t y = static_cast<int32_t>(yoe) + era * 400;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    const uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t m = mp + (mp < 10 ? 3u : -9u);
    y += (m <= 2) ? 1 : 0;
    return CivilDate{y, m, d};
}

[[nodiscard]] inline bool is_valid_calendar_date(int32_t y, uint32_t m, uint32_t d) noexcept {
    if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1) return false;
    static constexpr uint32_t kDaysInMonth[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint32_t max_d = kDaysInMonth[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) {
        max_d = 29;
    }
    return d <= max_d;
}

// 解析 YYYY-MM-DD 或 YYYY/MM/DD -> days since 1970-01-01
[[nodiscard]] inline bool parse_iso_date(std::string_view sv, int32_t& days_out) noexcept {
    size_t s = 0;
    size_t e = sv.size();
    while (s < e && sv[s] == ' ') ++s;
    while (e > s && sv[e - 1] == ' ') --e;
    auto t = sv.substr(s, e - s);
    if (t.size() < 8 || t.size() > 10) return false;

    size_t sep1 = t.find('-');
    char sep = '-';
    if (sep1 == std::string_view::npos) {
        sep1 = t.find('/');
        sep = '/';
    }
    if (sep1 != 4) return false;
    size_t sep2 = t.find(sep, sep1 + 1);
    if (sep2 == std::string_view::npos || sep2 == sep1 + 1 || sep2 + 1 >= t.size()) return false;

    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    auto r1 = std::from_chars(t.data(), t.data() + sep1, y);
    auto r2 = std::from_chars(t.data() + sep1 + 1, t.data() + sep2, m);
    auto r3 = std::from_chars(t.data() + sep2 + 1, t.data() + t.size(), d);
    if (r1.ec != std::errc{} || r1.ptr != t.data() + sep1) return false;
    if (r2.ec != std::errc{} || r2.ptr != t.data() + sep2) return false;
    if (r3.ec != std::errc{} || r3.ptr != t.data() + t.size()) return false;
    if (!is_valid_calendar_date(y, m, d)) return false;

    days_out = days_from_civil(y, m, d);
    return true;
}

// 解析 YYYY-MM-DD[ T]HH:MM:SS(.ffffff)? -> micros since 1970-01-01 00:00:00
[[nodiscard]] inline bool parse_iso_timestamp(std::string_view sv, int64_t& micros_out) noexcept {
    size_t s = 0;
    size_t e = sv.size();
    while (s < e && sv[s] == ' ') ++s;
    while (e > s && sv[e - 1] == ' ') --e;
    auto t = sv.substr(s, e - s);
    size_t sp = t.find(' ');
    if (sp == std::string_view::npos) sp = t.find('T');
    if (sp == std::string_view::npos || sp + 8 > t.size()) return false;

    int32_t days = 0;
    if (!parse_iso_date(t.substr(0, sp), days)) return false;

    auto time_part = t.substr(sp + 1);
    // 去掉可能的尾随 Z
    if (!time_part.empty() && (time_part.back() == 'Z' || time_part.back() == 'z')) {
        time_part.remove_suffix(1);
    }
    size_t c1 = time_part.find(':');
    if (c1 == std::string_view::npos || c1 < 1 || c1 > 2) return false;
    size_t c2 = time_part.find(':', c1 + 1);
    if (c2 == std::string_view::npos || c2 - c1 - 1 < 1 || c2 - c1 - 1 > 2) return false;

    size_t dot = time_part.find('.', c2 + 1);
    auto sec_sv = (dot == std::string_view::npos)
                      ? time_part.substr(c2 + 1)
                      : time_part.substr(c2 + 1, dot - c2 - 1);
    if (sec_sv.empty() || sec_sv.size() > 2) return false;

    uint32_t hh = 0, mm = 0, ss = 0;
    auto rh = std::from_chars(time_part.data(), time_part.data() + c1, hh);
    auto rm = std::from_chars(time_part.data() + c1 + 1, time_part.data() + c2, mm);
    auto rs = std::from_chars(sec_sv.data(), sec_sv.data() + sec_sv.size(), ss);
    if (rh.ec != std::errc{} || rh.ptr != time_part.data() + c1) return false;
    if (rm.ec != std::errc{} || rm.ptr != time_part.data() + c2) return false;
    if (rs.ec != std::errc{} || rs.ptr != sec_sv.data() + sec_sv.size()) return false;
    if (hh > 23 || mm > 59 || ss > 59) return false;

    int64_t frac_us = 0;
    if (dot != std::string_view::npos) {
        auto frac_sv = time_part.substr(dot + 1);
        if (frac_sv.empty()) return false;
        int64_t scale = 100000;
        for (char c : frac_sv) {
            if (c < '0' || c > '9') return false;
            if (scale > 0) {
                frac_us += (c - '0') * scale;
                scale /= 10;
            }
        }
    }

    const int64_t day_us = static_cast<int64_t>(days) * 86400000000LL;
    const int64_t tod_us =
        (static_cast<int64_t>(hh) * 3600LL + static_cast<int64_t>(mm) * 60LL + static_cast<int64_t>(ss)) *
            1000000LL +
        frac_us;
    micros_out = day_us + tod_us;
    return true;
}

[[nodiscard]] inline std::string format_civil_date(int32_t days_since_epoch) {
    CivilDate c = civil_from_days(days_since_epoch);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u", c.year, c.month, c.day);
    return std::string(buf);
}

[[nodiscard]] inline std::string format_timestamp_us(int64_t micros_since_epoch) {
    constexpr int64_t kUsPerDay = 86400000000LL;
    int64_t days = micros_since_epoch / kUsPerDay;
    int64_t rem = micros_since_epoch % kUsPerDay;
    if (rem < 0) {
        rem += kUsPerDay;
        --days;
    }
    int64_t total_sec = rem / 1000000LL;
    int64_t us = rem % 1000000LL;
    int32_t hh = static_cast<int32_t>(total_sec / 3600LL);
    int32_t mm = static_cast<int32_t>((total_sec % 3600LL) / 60LL);
    int32_t ss = static_cast<int32_t>(total_sec % 60LL);
    CivilDate c = civil_from_days(static_cast<int32_t>(days));
    char buf[48];
    if (us == 0) {
        std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u %02d:%02d:%02d",
                      c.year, c.month, c.day, hh, mm, ss);
    } else {
        std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u %02d:%02d:%02d.%06lld",
                      c.year, c.month, c.day, hh, mm, ss, static_cast<long long>(us));
    }
    return std::string(buf);
}

// ============================================================================
// Excel 序列号日期互转（1900 系统含 Lotus 1-2-3 闰年修正 & 1904 系统）
// ============================================================================

[[nodiscard]] inline int32_t excel_serial_to_unix_days(double serial, bool date1904) noexcept {
    const int64_t whole = static_cast<int64_t>(std::floor(serial));
    if (date1904) {
        return static_cast<int32_t>(whole - 24107LL);
    }
    // 1900 日期系统：1900-02-29 为序列号 60（Lotus 1-2-3 历史闰年错误）
    if (whole >= 61) {
        return static_cast<int32_t>(whole - 25569LL);
    }
    if (whole == 60) {
        // 钳制到 1900-02-28
        return days_from_civil(1900, 2, 28);
    }
    return static_cast<int32_t>(whole - 25568LL);
}

[[nodiscard]] inline int64_t excel_serial_to_unix_micros(double serial, bool date1904) noexcept {
    double whole = std::floor(serial);
    double frac = serial - whole;
    int64_t tod_us = static_cast<int64_t>(std::llround(frac * 86400.0 * 1000000.0));
    int32_t days = excel_serial_to_unix_days(whole, date1904);
    if (tod_us >= 86400000000LL) {
        tod_us -= 86400000000LL;
        ++days;
    } else if (tod_us < 0) {
        tod_us = 0;
    }
    return static_cast<int64_t>(days) * 86400000000LL + tod_us;
}

[[nodiscard]] inline double unix_days_to_excel_serial_1900(int32_t unix_days) noexcept {
    // 1900-03-01 对应 unix_days = -25508，序列号 61
    if (unix_days >= -25508) {
        return static_cast<double>(unix_days + 25569);
    }
    return static_cast<double>(unix_days + 25568);
}

[[nodiscard]] inline double unix_micros_to_excel_serial_1900(int64_t unix_micros) noexcept {
    constexpr int64_t kUsPerDay = 86400000000LL;
    int64_t days = unix_micros / kUsPerDay;
    int64_t rem = unix_micros % kUsPerDay;
    if (rem < 0) {
        rem += kUsPerDay;
        --days;
    }
    return unix_days_to_excel_serial_1900(static_cast<int32_t>(days)) +
           static_cast<double>(rem) / static_cast<double>(kUsPerDay);
}

// ============================================================================
// Excel 列字母转换（0 -> "A", 25 -> "Z", 26 -> "AA", 54 -> "BC"）
// ============================================================================

[[nodiscard]] inline std::string col_index_to_letters(uint32_t col_idx) {
    std::string res;
    uint32_t n = col_idx + 1;
    while (n > 0) {
        uint32_t rem = (n - 1) % 26;
        res.push_back(static_cast<char>('A' + rem));
        n = (n - 1) / 26;
    }
    for (size_t i = 0, j = res.size(); i + 1 < j; ++i, --j) {
        std::swap(res[i], res[j - 1]);
    }
    return res;
}

[[nodiscard]] inline bool parse_cell_ref(std::string_view ref, uint32_t& col_out,
                                         uint64_t& row_out) noexcept {
    if (ref.empty()) return false;
    size_t i = 0;
    uint32_t col = 0;
    bool has_col = false;
    while (i < ref.size()) {
        char c = ref[i];
        if (c >= 'A' && c <= 'Z') {
            col = col * 26 + static_cast<uint32_t>(c - 'A' + 1);
            has_col = true;
            ++i;
        } else if (c >= 'a' && c <= 'z') {
            col = col * 26 + static_cast<uint32_t>(c - 'a' + 1);
            has_col = true;
            ++i;
        } else {
            break;
        }
    }
    if (!has_col || col == 0) return false;
    col_out = col - 1;
    row_out = 0;
    if (i < ref.size()) {
        uint64_t r = 0;
        auto [ptr, ec] = std::from_chars(ref.data() + i, ref.data() + ref.size(), r);
        if (ec != std::errc{} || ptr != ref.data() + ref.size()) {
            return false;
        }
        row_out = r;
    }
    return true;
}

// ============================================================================
// XML 1.0 转义与反转义（剔除非法控制字符、支持数字实体）
// ============================================================================

inline void append_utf8_codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

[[nodiscard]] inline std::string xml_escape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:
                // XML 1.0 合法字符：0x09, 0x0A, 0x0D 或 >= 0x20
                if (c == 0x09 || c == 0x0A || c == 0x0D || c >= 0x20) {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

[[nodiscard]] inline std::string xml_unescape(std::string_view input) {
    if (input.find('&') == std::string_view::npos) {
        return std::string(input);
    }
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size();) {
        if (input[i] != '&') {
            out.push_back(input[i++]);
            continue;
        }
        size_t semi = input.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(input[i++]);
            continue;
        }
        std::string_view ent = input.substr(i + 1, semi - i - 1);
        if (ent == "amp") {
            out.push_back('&');
            i = semi + 1;
        } else if (ent == "lt") {
            out.push_back('<');
            i = semi + 1;
        } else if (ent == "gt") {
            out.push_back('>');
            i = semi + 1;
        } else if (ent == "quot") {
            out.push_back('"');
            i = semi + 1;
        } else if (ent == "apos") {
            out.push_back('\'');
            i = semi + 1;
        } else if (ent.size() >= 2 && ent[0] == '#') {
            uint32_t cp = 0;
            bool ok = false;
            if (ent[1] == 'x' || ent[1] == 'X') {
                if (ent.size() > 2) {
                    auto [ptr, ec] = std::from_chars(ent.data() + 2, ent.data() + ent.size(), cp, 16);
                    ok = (ec == std::errc{} && ptr == ent.data() + ent.size());
                }
            } else {
                auto [ptr, ec] = std::from_chars(ent.data() + 1, ent.data() + ent.size(), cp, 10);
                ok = (ec == std::errc{} && ptr == ent.data() + ent.size());
            }
            if (ok && cp > 0 && cp <= 0x10FFFFu) {
                append_utf8_codepoint(out, cp);
                i = semi + 1;
            } else {
                out.push_back(input[i++]);
            }
        } else {
            out.push_back(input[i++]);
        }
    }
    return out;
}

// 小端字节读写（用于 ZIP 容器头解析与生成）
[[nodiscard]] inline uint16_t read_u16_le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

[[nodiscard]] inline uint32_t read_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

[[nodiscard]] inline uint64_t read_u64_le(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(read_u32_le(p)) |
           (static_cast<uint64_t>(read_u32_le(p + 4)) << 32);
}

inline void append_u16_le(std::string& buf, uint16_t v) {
    buf.push_back(static_cast<char>(v & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

inline void append_u32_le(std::string& buf, uint32_t v) {
    buf.push_back(static_cast<char>(v & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

inline void append_u64_le(std::string& buf, uint64_t v) {
    append_u32_le(buf, static_cast<uint32_t>(v & 0xFFFFFFFFu));
    append_u32_le(buf, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFu));
}

} // namespace aurry::ingest_detail
