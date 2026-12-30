#pragma once

#include "core/sql_utils.hpp"
#include "core/types.hpp"

#include <QString>
#include <QStringView>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace aurry::ui {

using namespace Qt::StringLiterals;

// Zero-copy std::string_view -> QString (UTF-8)
[[nodiscard]] inline QString utf8ToQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

// Zero-std::string-alloc integer grouping directly into QString via std::to_chars
[[nodiscard]] inline QString formatIntGroupedQ(int64_t value, bool enableGrouping = true) {
    char buf[48];
    const size_t n = aurry::format_int_grouped_to(value, enableGrouping, std::span<char>{buf});
    return QString::fromLatin1(buf, static_cast<qsizetype>(n));
}

// Fast locale-independent numeric string grouping into QString using a stack fast path
[[nodiscard]] inline QString formatNumericTextGroupedQ(std::string_view raw, bool enableGrouping) {
    if (raw.empty()) return {};
    if (!enableGrouping) {
        return QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
    }
    // Check if pure ASCII decimal fits in stack buffer (covers 99.9% of numeric cells)
    if (raw.size() <= 80) {
        for (char c : raw) {
            if (c == 'e' || c == 'E' || c == 'N' || c == 'n' || c == 'I' || c == 'i') {
                return QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
            }
        }
        size_t start = 0;
        char sign = '\0';
        if (raw[0] == '-' || raw[0] == '+') {
            sign = raw[0];
            start = 1;
        }
        const size_t dot = raw.find('.', start);
        const std::string_view intPart =
            (dot == std::string_view::npos) ? raw.substr(start) : raw.substr(start, dot - start);
        const std::string_view fracPart =
            (dot == std::string_view::npos) ? std::string_view{} : raw.substr(dot);

        if (intPart.size() <= 3) {
            return QString::fromLatin1(raw.data(), static_cast<qsizetype>(raw.size()));
        }
        bool allDigits = true;
        for (char c : intPart) {
            if (c < '0' || c > '9') {
                allDigits = false;
                break;
            }
        }
        if (allDigits) {
            char buf[128];
            char* p = buf;
            if (sign != '\0') *p++ = sign;
            const size_t rem = intPart.size() % 3;
            size_t i = 0;
            if (rem > 0) {
                std::memcpy(p, intPart.data(), rem);
                p += rem;
                i = rem;
            }
            for (; i < intPart.size(); i += 3) {
                if (i > 0) *p++ = ',';
                std::memcpy(p, intPart.data() + i, 3);
                p += 3;
            }
            if (!fracPart.empty()) {
                std::memcpy(p, fracPart.data(), fracPart.size());
                p += fracPart.size();
            }
            return QString::fromLatin1(buf, static_cast<qsizetype>(p - buf));
        }
    }
    const std::string grouped = aurry::format_number_grouped(raw, true);
    return QString::fromUtf8(grouped.data(), static_cast<qsizetype>(grouped.size()));
}

// Fast double delta formatter (+1,500 / -24.5) using C++26 std::to_chars(double)
[[nodiscard]] inline QString formatDeltaNumberQ(double delta, bool enableGrouping) {
    if (!std::isfinite(delta) || std::abs(delta) < 1e-12) return {};
    const char sign = (delta > 0.0) ? '+' : '-';
    const double absVal = std::abs(delta);

    char raw[64];
    size_t rawLen = 0;
    if (std::abs(absVal - std::round(absVal)) < 1e-6 && absVal < 1e12) {
        const auto rounded = static_cast<int64_t>(std::llround(absVal));
        auto [ptr, ec] = std::to_chars(raw, raw + sizeof(raw), rounded);
        if (ec != std::errc{}) return {};
        rawLen = static_cast<size_t>(ptr - raw);
    } else {
        auto [ptr, ec] = std::to_chars(raw, raw + sizeof(raw), absVal, std::chars_format::fixed, 2);
        if (ec != std::errc{}) return {};
        rawLen = static_cast<size_t>(ptr - raw);
        if (rawLen >= 3 && raw[rawLen - 3] == '.' && raw[rawLen - 2] == '0' &&
            raw[rawLen - 1] == '0') {
            rawLen -= 3;
        }
    }

    char signedBuf[68];
    signedBuf[0] = sign;
    std::memcpy(signedBuf + 1, raw, rawLen);
    return formatNumericTextGroupedQ(std::string_view(signedBuf, rawLen + 1), enableGrouping);
}

// Unified numeric cell parser (zero <xlocale.h> duplication, zero heap alloc)
[[nodiscard]] inline std::optional<double> parseNumericCellFast(const CellValue& cell,
                                                                const ColumnSchema& schema) noexcept {
    if (cell.is_null) return std::nullopt;
    if (cell.numeric_hint.has_value()) {
        return std::isfinite(*cell.numeric_hint) ? cell.numeric_hint : std::nullopt;
    }
    if (!is_numeric_category(schema.category) || schema.is_code_like || cell.text.empty()) {
        return std::nullopt;
    }
    return aurry::parse_double_ascii(cell.text, false);
}

// Compact single-line cell preview for display cache (pre-decoded once per page)
[[nodiscard]] inline QString compactCellPreviewQ(std::string_view raw, int maxChars = 280) {
    if (raw.empty()) return {};
    // Fast scan in UTF-8 bytes before decoding: if short and no CR/LF, single UTF-8 decode!
    bool hasNewline = false;
    for (char c : raw) {
        if (c == '\n' || c == '\r') {
            hasNewline = true;
            break;
        }
    }
    if (!hasNewline && raw.size() <= static_cast<size_t>(maxChars)) {
        return QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
    }
    // Bound UTF-8 input slice safely (max 4 UTF-8 bytes per code point) to avoid decoding 10MB cells
    const size_t safeBytes = std::min(raw.size(), static_cast<size_t>(maxChars) * 4 + 16);
    QString s = QString::fromUtf8(raw.data(), static_cast<qsizetype>(safeBytes));
    const bool truncated = (raw.size() > safeBytes) || (s.size() > maxChars);
    if (s.size() > maxChars) {
        s.truncate(maxChars);
    }
    if (truncated) {
        s.append(u"…"_s);
    }
    if (hasNewline) {
        s.replace(u'\r', u' ');
        s.replace(u"\n"_s, u" ↵ "_s);
    }
    return s;
}

} // namespace aurry::ui
