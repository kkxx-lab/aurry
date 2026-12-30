#pragma once

#include <QColor>

#include <cmath>
#include <cstdint>
#include <string_view>

namespace aurry::ui::o3 {

// ============================================================================
// Financial Times Origami O3 Core — Immutable Light Palette (C++26 constexpr)
// Header-only, zero runtime allocations, zero QApplication dependencies.
// ============================================================================

// Surfaces
inline constexpr QRgb kPaper       = qRgb(0xFF, 0xF1, 0xE5); // #FFF1E5
inline constexpr QRgb kWhite       = qRgb(0xFF, 0xFF, 0xFF); // #FFFFFF
inline constexpr QRgb kWheat       = qRgb(0xF2, 0xDF, 0xCE); // #F2DFCE
inline constexpr QRgb kBlack5      = qRgb(0xF2, 0xE5, 0xDA); // #F2E5DA
inline constexpr QRgb kBlack10     = qRgb(0xE6, 0xD9, 0xCE); // #E6D9CE
inline constexpr QRgb kSky         = qRgb(0xCC, 0xE6, 0xFF); // #CCE6FF
inline constexpr QRgb kTeal100     = qRgb(0xE7, 0xF5, 0xF6); // #E7F5F6
inline constexpr QRgb kJade100     = qRgb(0xE6, 0xF5, 0xED); // #E6F5ED
inline constexpr QRgb kMandarin100 = qRgb(0xFF, 0xF0, 0xE5); // #FFF0E5
inline constexpr QRgb kClaret100   = qRgb(0xFC, 0xE8, 0xEE); // #FCE8EE

// Ink and borders
inline constexpr QRgb kBlack90     = qRgb(0x1A, 0x18, 0x17); // #1A1817
inline constexpr QRgb kBlack80     = qRgb(0x33, 0x30, 0x2E); // #33302E
inline constexpr QRgb kBlack70     = qRgb(0x4D, 0x48, 0x45); // #4D4845
inline constexpr QRgb kBlack60     = qRgb(0x66, 0x60, 0x5C); // #66605C
inline constexpr QRgb kBlack30     = qRgb(0xB3, 0xA9, 0xA0); // #B3A9A0
inline constexpr QRgb kBlack20     = qRgb(0xCC, 0xC1, 0xB7); // #CCC1B7
inline constexpr QRgb kSlate       = qRgb(0x26, 0x2A, 0x33); // #262A33

// Accents and semantics
inline constexpr QRgb kTeal        = qRgb(0x0D, 0x76, 0x80); // #0D7680
inline constexpr QRgb kTeal40      = qRgb(0x0A, 0x5E, 0x66); // #0A5E66
inline constexpr QRgb kOxford      = qRgb(0x0F, 0x54, 0x99); // #0F5499
inline constexpr QRgb kOxford50    = qRgb(0x0D, 0x46, 0x80); // #0D4680
inline constexpr QRgb kClaret      = qRgb(0x99, 0x0F, 0x3D); // #990F3D
inline constexpr QRgb kClaret40    = qRgb(0x7A, 0x0C, 0x31); // #7A0C31
inline constexpr QRgb kCrimson     = qRgb(0xCC, 0x00, 0x00); // #CC0000
inline constexpr QRgb kJade        = qRgb(0x00, 0x99, 0x4D); // #00994D (non-text chart fills/bars only)
inline constexpr QRgb kJade40      = qRgb(0x00, 0x66, 0x33); // #006633 (WCAG AA text/semantic)
inline constexpr QRgb kMandarin    = qRgb(0xFF, 0x88, 0x33); // #FF8833 (non-text chart fills/bars only)
inline constexpr QRgb kMandarin40  = qRgb(0x9E, 0x47, 0x00); // #9E4700 (WCAG AA text/semantic)
inline constexpr QRgb kVelvet      = qRgb(0x59, 0x33, 0x80); // #593380

// Alpha / translucent structural tokens derived from O3 Core bases
inline constexpr QRgb kTransparent         = qRgba(0x00, 0x00, 0x00, 0x00);
inline constexpr QRgb kSpecularTop         = qRgba(0xFF, 0xFF, 0xFF, 190);
inline constexpr QRgb kTealFocusRing       = qRgba(0x0D, 0x76, 0x80, 71);
inline constexpr QRgb kScrollHandle        = qRgba(0x33, 0x30, 0x2E, 41); // Black-80 @ 16%
inline constexpr QRgb kScrollHandleHover   = qRgba(0x33, 0x30, 0x2E, 77); // Black-80 @ 30%
inline constexpr QRgb kBrandChamfer        = qRgba(0xFF, 0xFF, 0xFF, 34); // White @ 13%
inline constexpr QRgb kSegmentHoverWash    = qRgba(0x1A, 0x18, 0x17, 10); // Black-90 @ 4%
inline constexpr QRgb kScrimOverlay        = qRgba(0x1A, 0x18, 0x17, 56); // Black-90 @ 22%
inline constexpr QRgb kFrozenShadowStart   = qRgba(0x1A, 0x18, 0x17, 24); // Black-90 @ 9%
inline constexpr QRgb kSplitButtonDivider  = qRgba(0xFF, 0xFF, 0xFF, 48); // White @ 19%
inline constexpr QRgb kSearchMatchActive   = qRgba(0xFF, 0x88, 0x33, 140); // Mandarin @ 55%
inline constexpr QRgb kSearchMatchInactive = qRgba(0xFF, 0x88, 0x33, 72);  // Mandarin @ 28%

// Canonical uppercase sRGB hex strings
inline constexpr std::string_view kPaperHex       = "#FFF1E5";
inline constexpr std::string_view kWhiteHex       = "#FFFFFF";
inline constexpr std::string_view kWheatHex       = "#F2DFCE";
inline constexpr std::string_view kBlack5Hex      = "#F2E5DA";
inline constexpr std::string_view kBlack10Hex     = "#E6D9CE";
inline constexpr std::string_view kSkyHex         = "#CCE6FF";
inline constexpr std::string_view kTeal100Hex     = "#E7F5F6";
inline constexpr std::string_view kJade100Hex     = "#E6F5ED";
inline constexpr std::string_view kMandarin100Hex = "#FFF0E5";
inline constexpr std::string_view kClaret100Hex   = "#FCE8EE";

inline constexpr std::string_view kBlack90Hex     = "#1A1817";
inline constexpr std::string_view kBlack80Hex     = "#33302E";
inline constexpr std::string_view kBlack70Hex     = "#4D4845";
inline constexpr std::string_view kBlack60Hex     = "#66605C";
inline constexpr std::string_view kBlack30Hex     = "#B3A9A0";
inline constexpr std::string_view kBlack20Hex     = "#CCC1B7";
inline constexpr std::string_view kSlateHex       = "#262A33";

inline constexpr std::string_view kTealHex        = "#0D7680";
inline constexpr std::string_view kTeal40Hex      = "#0A5E66";
inline constexpr std::string_view kOxfordHex      = "#0F5499";
inline constexpr std::string_view kOxford50Hex    = "#0D4680";
inline constexpr std::string_view kClaretHex      = "#990F3D";
inline constexpr std::string_view kClaret40Hex    = "#7A0C31";
inline constexpr std::string_view kCrimsonHex     = "#CC0000";
inline constexpr std::string_view kJadeHex        = "#00994D";
inline constexpr std::string_view kJade40Hex      = "#006633";
inline constexpr std::string_view kMandarinHex    = "#FF8833";
inline constexpr std::string_view kMandarin40Hex  = "#9E4700";
inline constexpr std::string_view kVelvetHex      = "#593380";

// Zero-allocation QColor helper (works without QApplication initialization)
[[nodiscard]] inline QColor toColor(QRgb rgba) noexcept {
    return QColor::fromRgba(rgba);
}

// WCAG 2.1 relative luminance and contrast ratio helpers
[[nodiscard]] inline double srgbChannelToLinear(uint8_t channel) noexcept {
    const double c = static_cast<double>(channel) / 255.0;
    return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
}

[[nodiscard]] inline double relativeLuminance(QRgb rgb) noexcept {
    return 0.2126 * srgbChannelToLinear(static_cast<uint8_t>(qRed(rgb))) +
           0.7152 * srgbChannelToLinear(static_cast<uint8_t>(qGreen(rgb))) +
           0.0722 * srgbChannelToLinear(static_cast<uint8_t>(qBlue(rgb)));
}

[[nodiscard]] inline QRgb blendOver(QRgb fg, QRgb bg) noexcept {
    const double a = static_cast<double>(qAlpha(fg)) / 255.0;
    const double invA = 1.0 - a;
    const int r = static_cast<int>(std::lround(qRed(fg) * a + qRed(bg) * invA));
    const int g = static_cast<int>(std::lround(qGreen(fg) * a + qGreen(bg) * invA));
    const int b = static_cast<int>(std::lround(qBlue(fg) * a + qBlue(bg) * invA));
    return qRgb(r, g, b);
}

[[nodiscard]] inline double contrastRatio(QRgb fg, QRgb bg) noexcept {
    const double l1 = relativeLuminance(fg);
    const double l2 = relativeLuminance(bg);
    const double lighter = (l1 > l2) ? l1 : l2;
    const double darker = (l1 > l2) ? l2 : l1;
    return (lighter + 0.05) / (darker + 0.05);
}

// Compile-time channel sanity checks
static_assert(qRed(kPaper) == 0xFF && qGreen(kPaper) == 0xF1 && qBlue(kPaper) == 0xE5);
static_assert(qRed(kBlack80) == 0x33 && qGreen(kBlack80) == 0x30 && qBlue(kBlack80) == 0x2E);
static_assert(qRed(kTeal) == 0x0D && qGreen(kTeal) == 0x76 && qBlue(kTeal) == 0x80);
static_assert(qRed(kSlate) == 0x26 && qGreen(kSlate) == 0x2A && qBlue(kSlate) == 0x33);
static_assert(qAlpha(kTransparent) == 0);
static_assert(qAlpha(kScrimOverlay) == 56 && qAlpha(kFrozenShadowStart) == 24);
static_assert(qAlpha(kSearchMatchActive) == 140 && qAlpha(kSearchMatchInactive) == 72);

} // namespace aurry::ui::o3
