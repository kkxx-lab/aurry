#include "ui/theme/embedded_resources.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPointer>
#include <QStringList>
#include <QTranslator>

#include <array>

// Must be at global scope (outside any namespace, including anonymous) because
// Q_INIT_RESOURCE expands to an extern declaration of qInitResources_<name>().
static void ensureAurryEmbeddedResourceBundleLinked() {
    static const bool linked = []() {
        Q_INIT_RESOURCE(aurry_embedded_assets);
        return true;
    }();
    (void)linked;
}

namespace aurry::ui {
namespace {

constexpr const char* kEmbeddedTranslationPath = ":/aurry/i18n/qtbase_zh_CN.qm";

struct EmbeddedResourceState {
    EmbeddedFontFamilies families;
    const QCoreApplication* fontsLoadedApp = nullptr;
    const QCoreApplication* translationApp = nullptr;
    QPointer<QTranslator> translator;
    bool translationInstalled = false;
};

EmbeddedResourceState& resourceState() {
    static EmbeddedResourceState state;
    return state;
}

QString loadEmbeddedFontFile(const QString& resourcePath) {
    const int fontId = QFontDatabase::addApplicationFont(resourcePath);
    if (fontId < 0) {
        return {};
    }
    const QStringList families = QFontDatabase::applicationFontFamilies(fontId);
    return families.isEmpty() ? QString{} : families.front();
}

void loadEmbeddedFontsIfReady(EmbeddedResourceState& state) {
    const QCoreApplication* app = QGuiApplication::instance();
    if (app == nullptr) {
        return;
    }
    if (state.fontsLoadedApp == app && !state.families.ui_latin.isEmpty() &&
        !state.families.ui_cjk.isEmpty() && !state.families.mono.isEmpty()) {
        return;
    }

    // Load Inter v4.1 (Static Regular 400 / Medium 500 / SemiBold 600, OFL 1.1)
    static constexpr std::array<const char*, 3> kLatinFontPaths = {
        ":/aurry/fonts/Inter-Regular.ttf",
        ":/aurry/fonts/Inter-Medium.ttf",
        ":/aurry/fonts/Inter-SemiBold.ttf",
    };
    for (const char* path : kLatinFontPaths) {
        const QString fam = loadEmbeddedFontFile(QString::fromLatin1(path));
        if (state.families.ui_latin.isEmpty() && !fam.isEmpty()) {
            state.families.ui_latin = fam;
        }
    }

    // Load IBM Plex Sans SC v1.1.0 Hinted Static TTF (400 / 500 / 600, OFL 1.1)
    // Native static SemiBold (600) guarantees identical CJK weight stepping in QSS & C++
    // across macOS CoreText, Windows DirectWrite, and Linux FreeType.
    static constexpr std::array<const char*, 3> kCjkFontPaths = {
        ":/aurry/fonts/IBMPlexSansSC-Regular.ttf",
        ":/aurry/fonts/IBMPlexSansSC-Medium.ttf",
        ":/aurry/fonts/IBMPlexSansSC-SemiBold.ttf",
    };
    for (const char* path : kCjkFontPaths) {
        const QString fam = loadEmbeddedFontFile(QString::fromLatin1(path));
        if (state.families.ui_cjk.isEmpty() && !fam.isEmpty()) {
            state.families.ui_cjk = fam;
        }
    }

    // Load JetBrains Mono v2.304 (Static Regular 400 / Medium 500 / SemiBold 600, OFL 1.1)
    static constexpr std::array<const char*, 3> kMonoFontPaths = {
        ":/aurry/fonts/JetBrainsMono-Regular.ttf",
        ":/aurry/fonts/JetBrainsMono-Medium.ttf",
        ":/aurry/fonts/JetBrainsMono-SemiBold.ttf",
    };
    for (const char* path : kMonoFontPaths) {
        const QString fam = loadEmbeddedFontFile(QString::fromLatin1(path));
        if (state.families.mono.isEmpty() && !fam.isEmpty()) {
            state.families.mono = fam;
        }
    }

    state.fontsLoadedApp = app;
}

void installEmbeddedTranslationIfReady(EmbeddedResourceState& state) {
    QCoreApplication* app = QCoreApplication::instance();
    if (app == nullptr) {
        return;
    }
    if (state.translationApp == app && state.translationInstalled && !state.translator.isNull()) {
        return;
    }

    auto* translator = new QTranslator(app);
    if (translator->load(QString::fromLatin1(kEmbeddedTranslationPath))) {
        app->installTranslator(translator);
        state.translator = translator;
        state.translationApp = app;
        state.translationInstalled = true;
    } else {
        delete translator;
        state.translator.clear();
        state.translationApp = app;
        state.translationInstalled = false;
    }
}

} // namespace

const EmbeddedFontFamilies& initializeEmbeddedResources() {
    ensureAurryEmbeddedResourceBundleLinked();
    auto& state = resourceState();
    loadEmbeddedFontsIfReady(state);
    installEmbeddedTranslationIfReady(state);
    return state.families;
}

bool hasEmbeddedChineseTranslation() {
    ensureAurryEmbeddedResourceBundleLinked();
    const auto& state = resourceState();
    if (QCoreApplication::instance() != nullptr) {
        return state.translationInstalled && !state.translator.isNull();
    }
    return QFile::exists(QString::fromLatin1(kEmbeddedTranslationPath));
}

} // namespace aurry::ui
