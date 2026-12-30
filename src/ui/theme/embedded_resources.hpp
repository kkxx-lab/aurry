#pragma once

#include <QString>

namespace aurry::ui {

struct EmbeddedFontFamilies {
    QString ui_latin;   // e.g. "Inter"
    QString ui_cjk;     // e.g. "IBM Plex Sans SC"
    QString mono;       // e.g. "JetBrains Mono"
};

// Idempotent, safe to call multiple times (from main() & unit tests!)
// Loads all embedded :/aurry/fonts/* via QFontDatabase::addApplicationFont
// and installs :/aurry/i18n/qtbase_zh_CN.qm onto QCoreApplication if present.
const EmbeddedFontFamilies& initializeEmbeddedResources();

[[nodiscard]] bool hasEmbeddedChineseTranslation();

} // namespace aurry::ui
