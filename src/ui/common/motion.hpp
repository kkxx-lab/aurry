#pragma once

#include <QByteArray>
#include <QGuiApplication>
#include <QStyleHints>

#include <algorithm>

namespace aurry::ui {

// ============================================================================
// Native Qt 6 Micro-Motion & Offscreen Determinism Primitives
// ============================================================================

inline constexpr int kMotionMicroMs = 140; // ToggleSwitch, hover subtle fade
inline constexpr int kMotionSlideMs = 160; // AurryTabBar tonal pill, AurrySegmentedControl thumb
inline constexpr int kMotionToastMs = 180; // AurryToastHost entry/exit glide
inline constexpr int kMotionShimmerCycleMs = 1200; // AurryWorkspaceCard 1.5px top-seam shimmer

// Returns true under QT_QPA_PLATFORM=offscreen/minimal or AURRY_REDUCED_MOTION=1.
// Guarantees 100% deterministic pixel-exact frames in automated tests & screenshots!
[[nodiscard]] inline bool isReducedMotionEnabled() noexcept {
    if (qEnvironmentVariableIntValue("AURRY_REDUCED_MOTION") > 0) {
        return true;
    }
    const QByteArray qpa = qgetenv("QT_QPA_PLATFORM");
    if (qpa == "offscreen" || qpa == "minimal") {
        return true;
    }
    if (QGuiApplication::instance()) {
        const QString platform = QGuiApplication::platformName();
        if (platform == QLatin1StringView("offscreen") ||
            platform == QLatin1StringView("minimal")) {
            return true;
        }
    }
    return false;
}

// Desktop: silky desktopMs (140–180ms); Offscreen / Reduced-Motion: exact 0ms snap.
[[nodiscard]] inline int motionDuration(int desktopMs) noexcept {
    return isReducedMotionEnabled() ? 0 : std::max(0, desktopMs);
}

// Qt 6.8 QStyleHints::colorScheme() system appearance query (offline, zero platform #ifdef)
[[nodiscard]] inline bool systemPrefersDarkColorScheme() noexcept {
    if (!QGuiApplication::instance()) return false;
    if (const QStyleHints* hints = QGuiApplication::styleHints()) {
        return hints->colorScheme() == Qt::ColorScheme::Dark;
    }
    return false;
}

} // namespace aurry::ui
