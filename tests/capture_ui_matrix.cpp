#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/grid/profile_header_view.hpp"
#include "ui/studio/command_palette.hpp"
#include "ui/studio/drill_bar.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/import_wizard.hpp"
#include "ui/studio/main_window.hpp"
#include "ui/studio/pipeline_panel.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/step_editors.hpp"
#include "ui/studio/table_diff_view.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/o3_palette.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace aurry;
using namespace aurry::ui;

namespace {

struct ShotO3Audit {
    bool o3Verified = false;
    bool darkCanvas = false;
    double meanLuminance = 0.0;
    double lightPixelRatio = 0.0;
    double darkPixelRatio = 0.0;
    double o3PaletteMatchRatio = 0.0;
    double o3SurfaceRatio = 0.0;
    double legacyDriftRatio = 0.0;
};

struct ShotRecord {
    QString filename;
    QString category;
    QString description;
    int width = 0;
    int height = 0;
    ShotO3Audit audit;
};

inline int rgbChebyshevDist(QRgb a, QRgb b) noexcept {
    const int dr = std::abs(qRed(a) - qRed(b));
    const int dg = std::abs(qGreen(a) - qGreen(b));
    const int db = std::abs(qBlue(a) - qBlue(b));
    return std::max({dr, dg, db});
}

inline QRgb lerpRgbChannel(QRgb a, QRgb b, double t) noexcept {
    const int r = static_cast<int>(std::lround(qRed(a) * (1.0 - t) + qRed(b) * t));
    const int g = static_cast<int>(std::lround(qGreen(a) * (1.0 - t) + qGreen(b) * t));
    const int bl = static_cast<int>(std::lround(qBlue(a) * (1.0 - t) + qBlue(b) * t));
    return qRgb(r, g, bl);
}

ShotO3Audit auditImageForO3(const QImage& rawImg) {
    ShotO3Audit res;
    if (rawImg.isNull() || rawImg.width() <= 0 || rawImg.height() <= 0) {
        res.darkCanvas = true;
        return res;
    }

    const QImage img = (rawImg.format() == QImage::Format_ARGB32)
                           ? rawImg
                           : rawImg.convertToFormat(QImage::Format_ARGB32);

    // Canonical Origami O3 surfaces (including scrim-composited Paper/White)
    static const std::array<QRgb, 7> kO3LightSurfaces = {
        o3::kPaper,
        o3::kWhite,
        o3::kWheat,
        o3::kBlack5,
        o3::kBlack10,
        o3::blendOver(o3::kScrimOverlay, o3::kPaper),
        o3::blendOver(o3::kScrimOverlay, o3::kWhite),
    };

    // Canonical Origami O3 tokens + key alpha-composited states + accent AA midpoints
    static const std::vector<QRgb> kO3ReferenceColors = []() {
        std::vector<QRgb> refs = {
            o3::kPaper,       o3::kWhite,       o3::kWheat,        o3::kBlack5,
            o3::kBlack10,     o3::kSky,         o3::kTeal100,      o3::kJade100,
            o3::kMandarin100, o3::kClaret100,   o3::kBlack90,      o3::kBlack80,
            o3::kBlack70,     o3::kBlack60,     o3::kBlack30,      o3::kBlack20,
            o3::kSlate,       o3::kTeal,        o3::kTeal40,       o3::kOxford,
            o3::kOxford50,    o3::kClaret,      o3::kClaret40,     o3::kCrimson,
            o3::kJade,        o3::kJade40,      o3::kMandarin,     o3::kMandarin40,
            o3::kVelvet,
        };
        const std::array<QRgb, 2> bases = {o3::kPaper, o3::kWhite};
        const std::array<QRgb, 7> overlays = {
            o3::kScrimOverlay,
            o3::kSearchMatchActive,
            o3::kSearchMatchInactive,
            o3::kScrollHandle,
            o3::kScrollHandleHover,
            o3::kSegmentHoverWash,
            o3::kTealFocusRing,
        };
        for (const QRgb base : bases) {
            for (const QRgb ov : overlays) {
                refs.push_back(o3::blendOver(ov, base));
            }
        }
        // Standard Qt font/vector anti-aliasing midpoints between O3 accents and light surfaces
        const std::array<QRgb, 7> accents = {
            o3::kTeal, o3::kOxford, o3::kClaret, o3::kCrimson,
            o3::kJade, o3::kMandarin, o3::kVelvet,
        };
        for (const QRgb base : bases) {
            for (const QRgb acc : accents) {
                refs.push_back(lerpRgbChannel(acc, base, 0.25));
                refs.push_back(lerpRgbChannel(acc, base, 0.50));
                refs.push_back(lerpRgbChannel(acc, base, 0.75));
            }
        }
        return refs;
    }();

    // Legacy Alabaster-Zinc / Cobalt-Iris sentinel signatures (must not dominate canvas)
    static constexpr std::array<QRgb, 3> kLegacyDriftSentinels = {
        qRgb(0xF4, 0xF5, 0xF7), // legacy Alabaster-Zinc cool canvas
        qRgb(0x2E, 0x5B, 0xFF), // legacy Cobalt-Iris primary accent
        qRgb(0x2E, 0x60, 0xDA), // legacy Cobalt-Iris secondary accent
    };

    const int w = img.width();
    const int h = img.height();
    uint64_t totalPixels = 0;
    uint64_t lightPixels = 0;
    uint64_t darkPixels = 0;
    uint64_t o3MatchedPixels = 0;
    uint64_t o3SurfacePixels = 0;
    uint64_t legacyDriftPixels = 0;
    double lumSum = 0.0;

    for (int y = 0; y < h; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb rawPx = row[x];
            const QRgb px = (qAlpha(rawPx) >= 255) ? rawPx : o3::blendOver(rawPx, o3::kPaper);
            ++totalPixels;

            const double lum = o3::relativeLuminance(px);
            lumSum += lum;
            if (lum >= 0.50) ++lightPixels;
            if (lum < 0.18) ++darkPixels;

            bool isLegacy = false;
            for (const QRgb leg : kLegacyDriftSentinels) {
                if (rgbChebyshevDist(px, leg) <= 4) {
                    isLegacy = true;
                    break;
                }
            }
            if (isLegacy) {
                ++legacyDriftPixels;
            }

            bool isO3Surface = false;
            for (const QRgb surf : kO3LightSurfaces) {
                if (rgbChebyshevDist(px, surf) <= 10) {
                    isO3Surface = true;
                    break;
                }
            }
            if (isO3Surface) {
                ++o3SurfacePixels;
                ++o3MatchedPixels;
                continue;
            }

            // Warm-neutral / achromatic anti-aliasing ramp (tolerates Qt font subpixel AA & shadows)
            const int r = qRed(px);
            const int g = qGreen(px);
            const int b = qBlue(px);
            const int chroma = std::max({r, g, b}) - std::min({r, g, b});
            if (!isLegacy && chroma <= 32 && r >= b - 8) {
                ++o3MatchedPixels;
                continue;
            }

            bool matchedRef = false;
            for (const QRgb ref : kO3ReferenceColors) {
                if (rgbChebyshevDist(px, ref) <= 12) {
                    matchedRef = true;
                    break;
                }
            }
            if (matchedRef) {
                ++o3MatchedPixels;
            }
        }
    }

    if (totalPixels == 0) {
        res.darkCanvas = true;
        return res;
    }

    const double invTotal = 1.0 / static_cast<double>(totalPixels);
    res.meanLuminance = lumSum * invTotal;
    res.lightPixelRatio = static_cast<double>(lightPixels) * invTotal;
    res.darkPixelRatio = static_cast<double>(darkPixels) * invTotal;
    res.o3PaletteMatchRatio = static_cast<double>(o3MatchedPixels) * invTotal;
    res.o3SurfaceRatio = static_cast<double>(o3SurfacePixels) * invTotal;
    res.legacyDriftRatio = static_cast<double>(legacyDriftPixels) * invTotal;

    res.darkCanvas = (res.meanLuminance < 0.35 || res.darkPixelRatio > 0.50 || res.lightPixelRatio < 0.25);
    res.o3Verified = (!res.darkCanvas && res.o3PaletteMatchRatio >= 0.70 &&
                      res.o3SurfaceRatio >= 0.25 && res.legacyDriftRatio < 0.05);
    return res;
}

void pumpEventsMs(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

bool seedUniversalDemoDataset(IQueryEngine* engine) {
    if (!engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE orders_2025 AS
        SELECT
            '0002025' || LPAD(CAST(i AS VARCHAR), 11, '0') AS order_no,
            CASE (i % 4)
                WHEN 0 THEN '华东'
                WHEN 1 THEN '华南'
                WHEN 2 THEN '华北'
                ELSE '西南'
            END AS region,
            CASE (i % 8)
                WHEN 0 THEN '江苏'
                WHEN 1 THEN '广东'
                WHEN 2 THEN '北京'
                WHEN 3 THEN '四川'
                WHEN 4 THEN '浙江'
                WHEN 5 THEN '福建'
                WHEN 6 THEN '山东'
                ELSE '重庆'
            END AS province,
            CASE (i % 4)
                WHEN 0 THEN '电子设备'
                WHEN 1 THEN '办公用品'
                WHEN 2 THEN '工业配件'
                ELSE '软件服务'
            END AS category,
            DATE '2025-01-01' + CAST((i % 90) AS INTEGER) AS order_date,
            CAST(ROUND(1500.0 + ((i * 7919) % 48000) / 10.0, 2) AS DECIMAL(18,2)) AS amount,
            CAST(ROUND(2000.0 + ((i * 4127) % 42000) / 10.0, 2) AS DECIMAL(18,2)) AS budget,
            CAST(1 + (i % 25) AS INTEGER) AS qty,
            CASE WHEN (i % 13) = 0 THEN NULL
                 WHEN (i % 17) = 0 THEN '{"channel":"direct","warehouse":"east-01","notes":"大宗标准交付批次备注文本用于长文本抽屉检视"}'
                 ELSE '常规批次-' || CAST((i % 6) + 1 AS VARCHAR) END AS note
        FROM range(1, 241) AS t(i);
    )SQL").has_value()) {
        return false;
    }

    if (!engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE orders_snapshot_a AS
        SELECT order_no, region, category, amount, qty
        FROM orders_2025
        WHERE order_no <= '000202500000000020';
    )SQL").has_value()) {
        return false;
    }

    if (!engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE orders_snapshot_b AS
        SELECT
            order_no,
            region,
            category,
            CASE WHEN order_no IN ('000202500000000002', '000202500000000005')
                 THEN amount + 500.00 ELSE amount END AS amount,
            qty
        FROM orders_2025
        WHERE order_no > '000202500000000001' AND order_no <= '000202500000000023';
    )SQL").has_value()) {
        return false;
    }

    if (!engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE dim_region AS
        SELECT * FROM (VALUES
            ('华东', '华东中心', 'A级'),
            ('华南', '华南中心', 'A级'),
            ('华北', '华北中心', 'B级'),
            ('西南', '西南中心', 'B级')
        ) AS t(region, hub_name, tier);
    )SQL").has_value()) {
        return false;
    }

    if (!engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE dim_region_dup AS
        SELECT * FROM dim_region
        UNION ALL
        SELECT '华东', '华东副中心', 'B级';
    )SQL").has_value()) {
        return false;
    }

    if (!engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE sample_catalog_items AS
        SELECT
            'SKU-' || LPAD(CAST(i AS VARCHAR), 5, '0') AS sku_code,
            CASE (i % 4)
                WHEN 0 THEN '电子设备'
                WHEN 1 THEN '办公用品'
                WHEN 2 THEN '工业配件'
                ELSE '软件服务'
            END AS category,
            CAST(ROUND(99.0 + i * 17.5, 2) AS DECIMAL(12,2)) AS unit_price
        FROM range(1, 31) AS t(i);
    )SQL").has_value()) {
        return false;
    }

    return true;
}

class CaptureRunner {
public:
    explicit CaptureRunner(const QDir& outDir) : outDir_(outDir) {}

    void captureWindow(QWidget& win, const QString& filename,
                       const QString& category, const QString& desc, int settleMs = 180) {
        pumpEventsMs(settleMs);
        const QPixmap pm = win.grab();
        savePixmap(pm, filename, category, desc);
    }

    void captureWithPopup(QWidget& win, QWidget* popup, const QString& filename,
                          const QString& category, const QString& desc,
                          std::optional<QPoint> overridePos = std::nullopt) {
        QPixmap base = win.grab();
        if (popup && popup->isVisible()) {
            const QPixmap popPm = popup->grab();
            QPoint pos;
            if (overridePos.has_value()) {
                pos = *overridePos;
            } else {
                const QPoint rel = popup->pos() - win.pos();
                pos = QPoint(std::clamp(rel.x(), 0, std::max(0, base.width() - popPm.width())),
                             std::clamp(rel.y(), 0, std::max(0, base.height() - popPm.height())));
            }
            QPainter p(&base);
            p.drawPixmap(pos, popPm);
            p.end();
        }
        savePixmap(base, filename, category, desc);
    }

    void captureOverlayCentered(QWidget& win, QWidget* overlay, const QString& filename,
                                const QString& category, const QString& desc,
                                double topRatio = -1.0) {
        QPixmap base = win.grab();
        if (overlay && overlay->isVisible()) {
            const QPixmap ovPm = overlay->grab();
            const int px = std::max(0, (base.width() - ovPm.width()) / 2);
            const int py = (topRatio > 0.0)
                               ? std::max(48, static_cast<int>(std::lround(base.height() * topRatio)))
                               : std::max(0, (base.height() - ovPm.height()) / 2);
            QPainter p(&base);
            p.drawPixmap(px, py, ovPm);
            p.end();
        }
        savePixmap(base, filename, category, desc);
    }

    [[nodiscard]] const std::vector<ShotRecord>& records() const noexcept { return records_; }

    [[nodiscard]] size_t darkCanvasRegressionCount() const noexcept {
        size_t count = 0;
        for (const auto& r : records_) {
            if (r.audit.darkCanvas) ++count;
        }
        return count;
    }

    [[nodiscard]] size_t paletteDriftRegressionCount() const noexcept {
        size_t count = 0;
        for (const auto& r : records_) {
            if (!r.audit.o3Verified) ++count;
        }
        return count;
    }

    [[nodiscard]] bool allShotsO3Verified() const noexcept {
        return !records_.empty() && darkCanvasRegressionCount() == 0 &&
               paletteDriftRegressionCount() == 0;
    }

    void writeReports() const {
        const size_t darkRegressions = darkCanvasRegressionCount();
        const size_t driftRegressions = paletteDriftRegressionCount();
        const bool auditPassed = records_.size() >= 50 && darkRegressions == 0 && driftRegressions == 0;

        // 1. manifest.json (with per-shot O3 palette & dark-canvas verification metadata)
        QFile mf(outDir_.filePath(QStringLiteral("manifest.json")));
        if (mf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QTextStream ts(&mf);
            ts << "{\n"
               << "  \"count\": " << records_.size() << ",\n"
               << "  \"min_required\": 50,\n"
               << "  \"theme\": \"origami-o3-light\",\n"
               << "  \"o3_audit_passed\": " << (auditPassed ? "true" : "false") << ",\n"
               << "  \"dark_canvas_regressions\": " << darkRegressions << ",\n"
               << "  \"palette_drift_regressions\": " << driftRegressions << ",\n"
               << "  \"screenshots\": [\n";
            for (size_t i = 0; i < records_.size(); ++i) {
                const auto& r = records_[i];
                ts << "    {\"file\": \"" << r.filename
                   << "\", \"category\": \"" << r.category
                   << "\", \"description\": \"" << r.description
                   << "\", \"width\": " << r.width
                   << ", \"height\": " << r.height
                   << ", \"o3_verified\": " << (r.audit.o3Verified ? "true" : "false")
                   << ", \"dark_canvas\": " << (r.audit.darkCanvas ? "true" : "false")
                   << ", \"mean_luminance\": " << QString::number(r.audit.meanLuminance, 'f', 4)
                   << ", \"light_pixel_ratio\": " << QString::number(r.audit.lightPixelRatio, 'f', 4)
                   << ", \"dark_pixel_ratio\": " << QString::number(r.audit.darkPixelRatio, 'f', 4)
                   << ", \"o3_palette_match_ratio\": " << QString::number(r.audit.o3PaletteMatchRatio, 'f', 4)
                   << ", \"o3_surface_ratio\": " << QString::number(r.audit.o3SurfaceRatio, 'f', 4)
                   << ", \"legacy_drift_ratio\": " << QString::number(r.audit.legacyDriftRatio, 'f', 4)
                   << "}" << (i + 1 < records_.size() ? "," : "") << "\n";
            }
            ts << "  ]\n}\n";
        }

        // 2. index.html contact sheet styled dynamically from ThemeManager::instance().palette()
        const auto& pal = ThemeManager::instance().palette();
        QFile hf(outDir_.filePath(QStringLiteral("index.html")));
        if (hf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QTextStream ts(&hf);
            ts << "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
               << "<title>Aurry Origami O3 UI Operation Matrix (" << records_.size() << " shots)</title>"
               << "<style>body{font-family:system-ui,-apple-system,sans-serif;background:"
               << pal.bg_canvas.name() << ";color:" << pal.text_primary.name() << ";margin:24px;}"
               << "h1{font-size:20px;margin:0 0 16px;} .grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(440px,1fr));gap:16px;}"
               << ".card{background:" << pal.bg_surface.name() << ";border:1px solid "
               << pal.border_hairline.name() << ";border-radius:10px;overflow:hidden;}"
               << ".card img{width:100%;display:block;border-bottom:1px solid "
               << pal.border_hairline.name() << ";}"
               << ".meta{padding:10px 12px;font-size:13px;} .tag{color:"
               << pal.text_muted.name() << ";font-size:12px;margin-right:8px;}"
               << ".badge-pass{display:inline-block;padding:1px 6px;border-radius:4px;font-size:11px;font-weight:600;background:"
               << pal.semantic_added_bg.name() << ";color:" << pal.semantic_added.name() << ";margin-left:6px;}"
               << ".badge-fail{display:inline-block;padding:1px 6px;border-radius:4px;font-size:11px;font-weight:600;background:"
               << pal.semantic_removed_bg.name() << ";color:" << pal.semantic_removed.name() << ";margin-left:6px;}"
               << "</style></head><body>"
               << "<h1>Aurry Origami O3 UI Operation Matrix — " << records_.size()
               << " Screenshots</h1><div class=\"grid\">\n";
            for (const auto& r : records_) {
                ts << "<div class=\"card\"><a href=\"" << r.filename << "\"><img src=\"" << r.filename
                   << "\" loading=\"lazy\"></a><div class=\"meta\"><span class=\"tag\">[" << r.category
                   << "]</span><strong>" << r.filename << "</strong>"
                   << "<span class=\"" << (r.audit.o3Verified ? "badge-pass\">O3 PASS" : "badge-fail\">O3 FAIL")
                   << "</span><br>" << r.description
                   << " (" << r.width << "×" << r.height
                   << ", L=" << QString::number(r.audit.meanLuminance, 'f', 2)
                   << ", O3=" << QString::number(r.audit.o3PaletteMatchRatio * 100.0, 'f', 1) << "%)</div></div>\n";
            }
            ts << "</div></body></html>\n";
        }
    }

private:
    void savePixmap(const QPixmap& pm, const QString& filename,
                    const QString& category, const QString& desc) {
        const QString fullPath = outDir_.filePath(filename);
        if (!pm.isNull() && pm.save(fullPath)) {
            const ShotO3Audit audit = auditImageForO3(pm.toImage());
            records_.push_back(ShotRecord{filename, category, desc, pm.width(), pm.height(), audit});
            if (!audit.o3Verified) {
                std::fprintf(stderr,
                             "[capture_ui_matrix] FAIL O3 audit for %s: dark_canvas=%d mean_lum=%.3f "
                             "light=%.3f dark=%.3f o3_match=%.3f o3_surf=%.3f legacy_drift=%.3f\n",
                             filename.toUtf8().constData(), audit.darkCanvas ? 1 : 0,
                             audit.meanLuminance, audit.lightPixelRatio, audit.darkPixelRatio,
                             audit.o3PaletteMatchRatio, audit.o3SurfaceRatio, audit.legacyDriftRatio);
            }
        } else {
            std::fprintf(stderr, "[capture_ui_matrix] WARN: failed to save %s\n",
                         filename.toUtf8().constData());
        }
    }

    QDir outDir_;
    std::vector<ShotRecord> records_;
};

DataGridView* findAnalysisGrid(MainWindow& win) {
    for (auto* g : win.findChildren<DataGridView*>()) {
        bool nested = false;
        for (QWidget* pw = g->parentWidget(); pw; pw = pw->parentWidget()) {
            if (qobject_cast<SqlWorkbench*>(pw) || qobject_cast<TableDiffView*>(pw)) {
                nested = true;
                break;
            }
        }
        if (!nested) return g;
    }
    return nullptr;
}

QPushButton* findButtonContaining(QWidget* root, const QString& sub) {
    if (!root) return nullptr;
    for (auto* b : root->findChildren<QPushButton*>()) {
        if (b->isVisible() && b->text().contains(sub)) return b;
    }
    return nullptr;
}

void triggerAndCaptureActivePopup(CaptureRunner& cap, MainWindow& win,
                                  const std::function<void()>& triggerFn,
                                  const QString& filename, const QString& category,
                                  const QString& desc) {
    bool captured = false;
    QTimer::singleShot(140, &win, [&]() {
        if (QWidget* pop = QApplication::activePopupWidget()) {
            cap.captureWithPopup(win, pop, filename, category, desc);
            captured = true;
            pop->close();
        } else {
            // Check visible top-level AurryPopover / QMenu fallback
            for (QWidget* tl : QApplication::topLevelWidgets()) {
                if ((qobject_cast<QMenu*>(tl) || qobject_cast<AurryPopover*>(tl)) && tl->isVisible()) {
                    cap.captureWithPopup(win, tl, filename, category, desc);
                    captured = true;
                    tl->close();
                    break;
                }
            }
        }
    });
    // Safety watchdog in case a modal/popup stays open
    QTimer::singleShot(600, &win, []() {
        if (QWidget* pop = QApplication::activePopupWidget()) pop->close();
    });
    triggerFn();
    pumpEventsMs(120);
    if (!captured) {
        cap.captureWindow(win, filename, category, desc + QStringLiteral(" (window state)"), 80);
    }
}

} // namespace

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    QString outPath = QStringLiteral("artifacts/ui_shots");
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromUtf8(argv[i]);
        if (arg == QStringLiteral("--out-dir") && i + 1 < argc) {
            outPath = QString::fromUtf8(argv[++i]);
        }
    }

    QDir outDir(outPath);
    if (!outDir.mkpath(QStringLiteral("."))) {
        std::fprintf(stderr, "Failed to create output directory: %s\n", outPath.toUtf8().constData());
        return 1;
    }

    auto engine = create_duckdb_engine();
    if (!engine->open_scratch().has_value()) {
        std::fprintf(stderr, "Failed to open scratch DuckDB engine\n");
        return 1;
    }
    auto compiler = create_pipeline_compiler();
    auto ingest = create_ingest_service(engine.get());

    CaptureRunner cap(outDir);

    MainWindow win(engine.get(), compiler.get(), ingest.get());
    win.resize(1440, 900);
    win.show();
    pumpEventsMs(220);

    // =========================================================================
    // 01–06: Welcome & TopBar / Shell Operations
    // =========================================================================
    cap.captureWindow(win, QStringLiteral("01_welcome_empty_workspace.png"),
                      QStringLiteral("Welcome"), QStringLiteral("空工作区首次进入欢迎页（1440x900）"), 160);

    if (!seedUniversalDemoDataset(engine.get())) {
        std::fprintf(stderr, "Failed to seed demo dataset\n");
        return 1;
    }
    win.refreshCatalog();
    cap.captureWindow(win, QStringLiteral("02_welcome_with_tables.png"),
                      QStringLiteral("Welcome"), QStringLiteral("已加载 6 张通用表的欢迎页（1440x900）"), 220);

    win.resize(1024, 660);
    cap.captureWindow(win, QStringLiteral("03_welcome_1024x660_narrow.png"),
                      QStringLiteral("Welcome"), QStringLiteral("窄屏 1024x660 欢迎页自适应"), 180);
    win.resize(1440, 900);
    pumpEventsMs(120);

    // 04: TopBar Workspace QMenu open (directly reproduces QMenu corner rendering!)
    QPushButton* wsBtn = win.findChild<QPushButton*>(QStringLiteral("workspacePillBtn"));
    if (!wsBtn) {
        wsBtn = findButtonContaining(win.findChild<QWidget*>(QStringLiteral("topBarLeftZone")),
                                     QStringLiteral("工作区"));
    }
    if (wsBtn) {
        triggerAndCaptureActivePopup(
            cap, win, [&]() { wsBtn->click(); },
            QStringLiteral("04_topbar_workspace_menu_open.png"),
            QStringLiteral("MenuBugCheck"),
            QStringLiteral("顶栏工作区下拉 QMenu 打开态（验证四角圆角无白底溢出）"));
    } else {
        cap.captureWindow(win, QStringLiteral("04_topbar_workspace_menu_open.png"),
                          QStringLiteral("MenuBugCheck"), QStringLiteral("顶栏工作区状态"), 100);
    }

    // 05: Welcome with Catalog toggled open
    win.setCatalogVisible(true);
    cap.captureWindow(win, QStringLiteral("05_welcome_catalog_open.png"),
                      QStringLiteral("Welcome"), QStringLiteral("欢迎页手动展开左侧数据目录"), 160);
    win.setCatalogVisible(false);

    // 06: Welcome saved project name state
    QTemporaryDir wsTmp;
    const QString demoWsPath = wsTmp.filePath(QStringLiteral("demo_project.aurrydb"));
    (void)win.saveWorkspaceAs(demoWsPath);
    cap.captureWindow(win, QStringLiteral("06_welcome_saved_project.png"),
                      QStringLiteral("Welcome"), QStringLiteral("保存为 demo_project.aurrydb 后的欢迎页"), 160);

    // =========================================================================
    // 07–18: Analysis Core, Catalog & DataGrid Interactions
    // =========================================================================
    (void)win.createSheetFromRelation(QStringLiteral("orders_2025"), QStringLiteral("2025 订单分析"));
    cap.captureWindow(win, QStringLiteral("07_analysis_fresh_table.png"),
                      QStringLiteral("Analysis"), QStringLiteral("新建分析工作表初始视图（0 步骤）"), 340);

    PipelineStep s1;
    s1.id = generate_id("stp");
    s1.kind = StepKind::Filter;
    s1.label = "筛选金额 >= 2,000";
    FilterSpec fspec;
    fspec.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "2000", "number"));
    s1.spec = fspec;
    win.appendStepToActiveSheet(s1);

    PipelineStep s2;
    s2.id = generate_id("stp");
    s2.kind = StepKind::ComputeWindow;
    s2.label = "派生差额与区域占比";
    ComputeWindowSpec cspec;
    ComputeItem cDiff;
    cDiff.output_column = "差额";
    cDiff.mode = ComputeMode::Expression;
    cDiff.expression = "\"amount\" - \"budget\"";
    ComputeItem cShare;
    cShare.output_column = "区域占比";
    cShare.mode = ComputeMode::Window;
    cShare.window_func = WindowFunc::PctOfGroup;
    cShare.target_column = "amount";
    cShare.partition_by = {"region"};
    cspec.items = {cDiff, cShare};
    s2.spec = cspec;
    win.appendStepToActiveSheet(s2);

    PipelineStep s3;
    s3.id = generate_id("stp");
    s3.kind = StepKind::SortSlice;
    s3.label = "按金额降序";
    SortSliceSpec sspec;
    sspec.sort_keys = {SortSpec{"amount", false, false}};
    s3.spec = sspec;
    win.appendStepToActiveSheet(s3);

    cap.captureWindow(win, QStringLiteral("08_analysis_multi_step_focus.png"),
                      QStringLiteral("Analysis"), QStringLiteral("3 步流水线专注分析视图（1440x900）"), 360);

    win.setCatalogVisible(false);
    cap.captureWindow(win, QStringLiteral("09_analysis_catalog_collapsed.png"),
                      QStringLiteral("Analysis"), QStringLiteral("折叠左侧目录后的全宽分析视图"), 180);
    win.setCatalogVisible(true);
    pumpEventsMs(120);

    // 10: Catalog search filter active
    if (auto* catFilter = win.findChild<QLineEdit*>(QStringLiteral("catalogFilterEdit"))) {
        catFilter->setVisible(true);
        catFilter->setText(QStringLiteral("orders"));
        cap.captureWindow(win, QStringLiteral("10_analysis_catalog_filtered.png"),
                          QStringLiteral("Analysis"), QStringLiteral("左侧数据目录按关键词 orders 过滤"), 160);
        catFilter->clear();
    } else {
        cap.captureWindow(win, QStringLiteral("10_analysis_catalog_filtered.png"),
                          QStringLiteral("Analysis"), QStringLiteral("左侧数据目录状态"), 100);
    }

    // 11: Catalog item right-click QMenu open
    if (auto* catTree = win.findChild<QTreeWidget*>()) {
        QTreeWidgetItem* targetItem = nullptr;
        for (int i = 0; i < catTree->topLevelItemCount(); ++i) {
            if (auto* grp = catTree->topLevelItem(i); grp && grp->childCount() > 0) {
                targetItem = grp->child(0);
                break;
            }
        }
        if (targetItem) {
            const QRect r = catTree->visualItemRect(targetItem);
            const QPoint vpPt = r.center();
            triggerAndCaptureActivePopup(
                cap, win,
                [&]() {
                    emit catTree->customContextMenuRequested(vpPt);
                },
                QStringLiteral("11_analysis_catalog_context_menu.png"),
                QStringLiteral("MenuBugCheck"),
                QStringLiteral("左侧目录表项右键 QMenu 打开态（检查圆角与阴影）"));
        }
    }

    DataGridView* grid = findAnalysisGrid(win);
    ProfileHeaderView* mainHdr = nullptr;
    if (grid) {
        for (auto* h : grid->findChildren<ProfileHeaderView*>()) {
            if (h->isVisible() && h->count() >= 6 && h->width() > 300) {
                mainHdr = h;
                break;
            }
        }
    }

    // 12 & 13: Header click sort ASC & DESC
    if (mainHdr) {
        int regionCol = 1;
        for (int c = 0; c < mainHdr->count(); ++c) {
            if (mainHdr->model() &&
                mainHdr->model()->headerData(c, Qt::Horizontal).toString().contains(QStringLiteral("region"))) {
                regionCol = c;
                break;
            }
        }
        auto clickHdr = [&](int col) {
            const int vx = mainHdr->sectionViewportPosition(col) + std::max(10, mainHdr->sectionSize(col) / 2);
            const QPointF pt(static_cast<qreal>(vx), 14.0);
            const QPointF gPt = mainHdr->viewport()->mapToGlobal(pt);
            QMouseEvent pr(QEvent::MouseButtonPress, pt, gPt, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent rl(QEvent::MouseButtonRelease, pt, gPt, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(mainHdr->viewport(), &pr);
            QApplication::sendEvent(mainHdr->viewport(), &rl);
        };
        clickHdr(regionCol);
        cap.captureWindow(win, QStringLiteral("12_analysis_header_sort_asc.png"),
                          QStringLiteral("Grid"), QStringLiteral("点击 region 列头升序排序（region ↑ 完整无裁切）"), 300);
        clickHdr(regionCol);
        cap.captureWindow(win, QStringLiteral("13_analysis_header_sort_desc.png"),
                          QStringLiteral("Grid"), QStringLiteral("二次点击 region 列头翻转降序（region ↓）"), 300);

        // 14: Header right-click QMenu open
        const int vx = mainHdr->sectionViewportPosition(regionCol) + std::max(12, mainHdr->sectionSize(regionCol) / 2);
        const QPoint hdrPt(vx, 18);
        triggerAndCaptureActivePopup(
            cap, win,
            [&]() {
                emit mainHdr->customContextMenuRequested(hdrPt);
            },
            QStringLiteral("14_analysis_header_context_menu.png"),
            QStringLiteral("MenuBugCheck"),
            QStringLiteral("列头右键 12 项操作 QMenu 打开态（验证圆角与菜单排版）"));
    }

    // 15: Multi-cell selection HUD pill
    QTableView* mainTv = nullptr;
    if (grid) {
        for (auto* tv : grid->findChildren<QTableView*>()) {
            if (tv->isVisible() && tv->model() && tv->model()->rowCount() >= 8 && tv->width() > 300) {
                mainTv = tv;
                break;
            }
        }
    }
    if (mainTv && mainTv->selectionModel()) {
        const QModelIndex tl = mainTv->model()->index(0, 4);
        const QModelIndex br = mainTv->model()->index(6, std::min(6, mainTv->model()->columnCount() - 1));
        mainTv->selectionModel()->select(QItemSelection(tl, br), QItemSelectionModel::ClearAndSelect);
        cap.captureWindow(win, QStringLiteral("15_analysis_grid_selection_hud.png"),
                          QStringLiteral("Grid"), QStringLiteral("框选数值单元格浮现底部统计 HUD 胶囊"), 220);
        mainTv->selectionModel()->clearSelection();
        pumpEventsMs(80);
    }

    // 16: Grid Ctrl+F quick find bar
    if (grid) {
        QKeyEvent findKey(QEvent::KeyPress, Qt::Key_F, Qt::ControlModifier);
        QApplication::sendEvent(grid, &findKey);
        pumpEventsMs(120);
        if (auto* findInput = grid->findChild<QLineEdit*>()) {
            findInput->setText(QStringLiteral("华东"));
        }
        cap.captureWindow(win, QStringLiteral("16_analysis_grid_quick_find_bar.png"),
                          QStringLiteral("Grid"), QStringLiteral("网格内联 ⌘F 查找栏与全表匹配计数"), 220);
        QKeyEvent escKey(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(grid, &escKey);
        pumpEventsMs(80);
    }

    // 17: Long-text / JSON inspector drawer in rightPaneStack[2]
    if (grid) {
        emit grid->longTextInspectRequested(
            QStringLiteral("note"), 16,
            QStringLiteral("{\"channel\":\"direct\",\"warehouse\":\"east-01\",\"priority\":\"high\",\"items\":[{\"sku\":\"SKU-00012\",\"qty\":8}]}"),
            false);
        cap.captureWindow(win, QStringLiteral("17_analysis_long_text_drawer.png"),
                          QStringLiteral("Grid"), QStringLiteral("右侧长文本/JSON 格式化检视抽屉"), 220);
        win.setInspectorVisible(false);
        pumpEventsMs(100);
    }

    // 18: Narrow 1024x660 Analysis responsive view
    win.resize(1024, 660);
    cap.captureWindow(win, QStringLiteral("18_analysis_1024x660_narrow.png"),
                      QStringLiteral("Analysis"), QStringLiteral("窄屏 1024x660 分析视图自适应"), 220);
    win.resize(1440, 900);
    pumpEventsMs(140);

    // =========================================================================
    // 19–25: Pipeline Ribbon, Time-Travel & 3-Tab Inspector
    // =========================================================================
    if (auto* addStepBtn = findButtonContaining(win.findChild<QWidget*>(QStringLiteral("pipelineRibbon")), QStringLiteral("步骤"))) {
        triggerAndCaptureActivePopup(
            cap, win, [&]() { addStepBtn->click(); },
            QStringLiteral("19_pipeline_add_step_menu_open.png"),
            QStringLiteral("MenuBugCheck"),
            QStringLiteral("流水线「+ 步骤」8 步 QMenu 打开态（检查圆角与菜单层级）"));
    }

    win.setActiveSheetPreviewStep(0);
    cap.captureWindow(win, QStringLiteral("20_pipeline_time_travel_step1.png"),
                      QStringLiteral("Pipeline"), QStringLiteral("时间旅行回溯至第 1 步（顶部 DrillBar 上下文条）"), 260);

    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewSourceOnly);
    cap.captureWindow(win, QStringLiteral("21_pipeline_time_travel_source.png"),
                      QStringLiteral("Pipeline"), QStringLiteral("时间旅行回溯至原始数据源"), 260);

    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewAllSteps);
    pumpEventsMs(200);

    win.setInspectorVisible(true);
    win.setInspectorTab(0);
    cap.captureWindow(win, QStringLiteral("22_inspector_tab0_steps_detail.png"),
                      QStringLiteral("Inspector"), QStringLiteral("右侧检查器 Tab 0：步骤时间轴与详情"), 220);

    win.setInspectorTab(1);
    cap.captureWindow(win, QStringLiteral("23_inspector_tab1_compiled_sql.png"),
                      QStringLiteral("Inspector"), QStringLiteral("右侧检查器 Tab 1：编译生成的只读 CTE SQL"), 220);

    if (grid) {
        grid->inspectColumnProfile(QStringLiteral("amount"));
    }
    cap.captureWindow(win, QStringLiteral("24_inspector_tab2_profile_numeric.png"),
                      QStringLiteral("Inspector"), QStringLiteral("右侧检查器 Tab 2：数值列画像（共 X 轴直方图+箱线图+极值）"), 360);

    if (grid) {
        grid->inspectColumnProfile(QStringLiteral("province"));
    }
    cap.captureWindow(win, QStringLiteral("25_inspector_tab2_profile_categorical.png"),
                      QStringLiteral("Inspector"), QStringLiteral("右侧检查器 Tab 2：分类文本列画像与 Top-20 频次"), 360);
    win.setInspectorVisible(false);
    pumpEventsMs(100);

    // =========================================================================
    // 26–34: All 8 Non-Modal Step Editor Drawers + Open QComboBox Popup
    // =========================================================================
    struct DrawerShot {
        StepKind kind;
        int editIdx;
        const char* file;
        const char* desc;
    };
    const DrawerShot drawerShots[] = {
        {StepKind::ColumnOps, -1, "26_drawer_01_column_ops.png", "非模态步骤抽屉 1/8：列清洗与类型转换"},
        {StepKind::Filter, 0, "27_drawer_02_filter_live.png", "非模态步骤抽屉 2/8：条件筛选与实时预览"},
        {StepKind::ComputeWindow, 1, "29_drawer_03_compute_window.png", "非模态步骤抽屉 3/8：派生表达式与窗口函数"},
        {StepKind::AggregatePivot, -1, "30_drawer_04_aggregate_pivot.png", "非模态步骤抽屉 4/8：分组汇总/透视（含 ROLLUP/CUBE）"},
        {StepKind::JoinSetOp, -1, "31_drawer_05_join_preflight.png", "非模态步骤抽屉 5/8：表关联/集合运算（含 ASOF 与预检）"},
        {StepKind::DedupeSample, -1, "32_drawer_06_dedupe_sample.png", "非模态步骤抽屉 6/8：去重、查重与随机抽样"},
        {StepKind::SortSlice, 2, "33_drawer_07_sort_slice.png", "非模态步骤抽屉 7/8：排序与 Top-N 切片"},
        {StepKind::RawSql, -1, "34_drawer_08_raw_sql.png", "非模态步骤抽屉 8/8：自定义 DuckDB SQL 步骤"},
    };

    for (const auto& ds : drawerShots) {
        win.openStepEditorDrawer(ds.kind, ds.editIdx);
        cap.captureWindow(win, QString::fromUtf8(ds.file),
                          QStringLiteral("StepDrawer"), QString::fromUtf8(ds.desc), 280);

        // 28: Open QComboBox dropdown inside Filter drawer (checks combo popup corner rendering!)
        if (ds.kind == StepKind::Filter) {
            if (auto* drawerHost = win.findChild<QWidget*>(QStringLiteral("stepEditorDrawerHost"))) {
                for (auto* cb : drawerHost->findChildren<QComboBox*>()) {
                    if (cb->isVisible() && cb->count() >= 3) {
                        cb->showPopup();
                        pumpEventsMs(140);
                        QWidget* popWin = cb->view() ? cb->view()->window() : QApplication::activePopupWidget();
                        cap.captureWithPopup(
                            win, popWin,
                            QStringLiteral("28_drawer_02_filter_combobox_open.png"),
                            QStringLiteral("MenuBugCheck"),
                            QStringLiteral("筛选抽屉 QComboBox 下拉弹层打开态（验证圆角无白底溢出）"));
                        cb->hidePopup();
                        pumpEventsMs(80);
                        break;
                    }
                }
            }
        }
        win.closeStepEditorDrawer(true);
        pumpEventsMs(90);
    }

    // =========================================================================
    // 35–39: Exploratory Charts (Bar, Line, Scatter, BoxPlot, Region Bar)
    // =========================================================================
    win.setActiveSheetChartVisible(true);
    {
        ChartSpec cs;
        cs.type = ChartType::Bar;
        cs.x_column = "province";
        cs.y_column = "amount";
        cs.title = "各省份订单金额分布";
        win.setActiveSheetChartSpec(cs);
        cap.captureWindow(win, QStringLiteral("35_chart_bar_province.png"),
                          QStringLiteral("Chart"), QStringLiteral("探索图表：按省份柱状图与均值标尺"), 360);
    }
    {
        ChartSpec cs;
        cs.type = ChartType::Bar;
        cs.x_column = "category";
        cs.y_column = "budget";
        cs.title = "各品类预算汇总";
        win.setActiveSheetChartSpec(cs);
        cap.captureWindow(win, QStringLiteral("36_chart_bar_category.png"),
                          QStringLiteral("Chart"), QStringLiteral("探索图表：按品类柱状图"), 340);
    }
    {
        ChartSpec cs;
        cs.type = ChartType::Line;
        cs.x_column = "order_date";
        cs.y_column = "amount";
        cs.title = "按日期金额趋势";
        win.setActiveSheetChartSpec(cs);
        cap.captureWindow(win, QStringLiteral("37_chart_line_trend.png"),
                          QStringLiteral("Chart"), QStringLiteral("探索图表：按日期折线趋势图"), 340);
    }
    {
        ChartSpec cs;
        cs.type = ChartType::Scatter;
        cs.x_column = "budget";
        cs.y_column = "amount";
        cs.title = "预算与金额散点回归";
        win.setActiveSheetChartSpec(cs);
        cap.captureWindow(win, QStringLiteral("38_chart_scatter_ols.png"),
                          QStringLiteral("Chart"), QStringLiteral("探索图表：散点图与 OLS 回归（水库抽样）"), 340);
    }
    {
        ChartSpec cs;
        cs.type = ChartType::Boxplot;
        cs.x_column = "region";
        cs.y_column = "amount";
        cs.title = "各大区金额箱线分布";
        win.setActiveSheetChartSpec(cs);
        cap.captureWindow(win, QStringLiteral("39_chart_boxplot_region.png"),
                          QStringLiteral("Chart"), QStringLiteral("探索图表：各大区 Tukey 箱线图"), 340);
    }
    win.setActiveSheetChartVisible(false);
    pumpEventsMs(100);

    // =========================================================================
    // 40–45: SQL Workbench States
    // =========================================================================
    win.switchViewMode(1);
    pumpEventsMs(180);
    if (auto* sqlWb = win.findChild<SqlWorkbench*>()) {
        sqlWb->setCurrentSql(QStringLiteral(
            "SELECT\n"
            "    region,\n"
            "    category,\n"
            "    COUNT(*) AS order_cnt,\n"
            "    SUM(amount) AS total_amount,\n"
            "    ROUND(AVG(amount), 2) AS avg_amount,\n"
            "    RANK() OVER (PARTITION BY region ORDER BY SUM(amount) DESC) AS region_rank\n"
            "FROM orders_2025\n"
            "WHERE amount >= 2000\n"
            "GROUP BY region, category\n"
            "ORDER BY region, region_rank;"));
        sqlWb->runCurrentStatement();
        cap.captureWindow(win, QStringLiteral("40_sql_results_grid.png"),
                          QStringLiteral("SQL"), QStringLiteral("SQL 工作台：查询执行与底部结果网格"), 320);

        sqlWb->runExplainAnalyze();
        cap.captureWindow(win, QStringLiteral("41_sql_explain_compact.png"),
                          QStringLiteral("SQL"), QStringLiteral("SQL 工作台：默认折叠双语 EXPLAIN 瀑布"), 340);

        // 42: Expand full EXPLAIN tree
        if (auto* toggleCompact = findButtonContaining(sqlWb, QStringLiteral("精简视图"))) {
            toggleCompact->click();
            cap.captureWindow(win, QStringLiteral("42_sql_explain_full_tree.png"),
                              QStringLiteral("SQL"), QStringLiteral("SQL 工作台：展开完整 EXPLAIN 算子树"), 200);
            toggleCompact->click();
            pumpEventsMs(100);
        }

        // 43: Switch bottom tab to Messages
        for (auto* tb : sqlWb->findChildren<AurryTabBar*>()) {
            if (tb->count() == 3) {
                tb->setCurrentIndex(2, false);
                break;
            }
        }
        cap.captureWindow(win, QStringLiteral("43_sql_messages_tab.png"),
                          QStringLiteral("SQL"), QStringLiteral("SQL 工作台：执行消息历史日志页"), 180);

        // 44: Trigger real DuckDB binder error diagnostic (typo column name -> Did You Mean!)
        sqlWb->setCurrentSql(QStringLiteral(
            "SELECT region, SUM(amoutn) AS total_amt\n"
            "FROM orders_2025\n"
            "GROUP BY region;"));
        sqlWb->runCurrentStatement();
        cap.captureWindow(win, QStringLiteral("44_sql_error_diagnostic.png"),
                          QStringLiteral("SQL"), QStringLiteral("SQL 工作台：精准波浪下划线错误与 Did-You-Mean 诊断条"), 320);

        // 45: Parameterized query state
        sqlWb->setCurrentSql(QStringLiteral(
            "SELECT order_no, region, province, amount\n"
            "FROM orders_2025\n"
            "WHERE amount >= :min_amount\n"
            "ORDER BY amount DESC\n"
            "LIMIT 50;"));
        if (auto* paramBtn = findButtonContaining(sqlWb, QStringLiteral("参数"))) {
            paramBtn->click();
        }
        cap.captureWindow(win, QStringLiteral("45_sql_parameters_bar.png"),
                          QStringLiteral("SQL"), QStringLiteral("SQL 工作台：命名参数面板展开态"), 220);
    }

    // =========================================================================
    // 46–50: Table Diff States & Popovers
    // =========================================================================
    win.switchViewMode(2);
    pumpEventsMs(180);
    if (auto* diffView = win.findChild<TableDiffView*>()) {
        diffView->refreshRelations();
        TableDiffSpec dspec;
        dspec.left_relation = "orders_snapshot_a";
        dspec.right_relation = "orders_snapshot_b";
        dspec.key_columns = {"order_no"};
        dspec.compare_columns = {"region", "category", "amount", "qty"};
        diffView->setSpec(dspec);
        diffView->setStatusFilter(QString());
        diffView->runDiff();
        cap.captureWindow(win, QStringLiteral("46_diff_merged_all_rows.png"),
                          QStringLiteral("TableDiff"), QStringLiteral("表对比：合并对照全量结果（34px 紧凑列头 + 抬升 KPI）"), 340);

        diffView->setStatusFilter(QStringLiteral("变更"));
        cap.captureWindow(win, QStringLiteral("47_diff_only_changed.png"),
                          QStringLiteral("TableDiff"), QStringLiteral("表对比：筛选「仅变更」行"), 260);
        diffView->setStatusFilter(QString());
        pumpEventsMs(200);

        // 48: Side-by-side layout toggle
        if (auto* seg = diffView->findChild<AurrySegmentedControl*>()) {
            seg->setCurrentIndex(1, false);
            cap.captureWindow(win, QStringLiteral("48_diff_side_by_side.png"),
                              QStringLiteral("TableDiff"), QStringLiteral("表对比：并排双列对照视图"), 260);
            seg->setCurrentIndex(0, false);
            pumpEventsMs(160);
        }

        // 49: Options popover open
        if (auto* optBtn = diffView->findChild<QPushButton*>(QStringLiteral("diffOptionsBtn"))) {
            triggerAndCaptureActivePopup(
                cap, win, [&]() { optBtn->click(); },
                QStringLiteral("49_diff_options_popover.png"),
                QStringLiteral("TableDiff"),
                QStringLiteral("表对比：「选项」锚定浮层（容差/忽略空白/大小写）"));
        }

        // 50: Compare columns popover open
        if (auto* cmpBtn = diffView->findChild<QPushButton*>(QStringLiteral("diffCompareColsBtn"))) {
            triggerAndCaptureActivePopup(
                cap, win, [&]() { cmpBtn->click(); },
                QStringLiteral("50_diff_columns_popover.png"),
                QStringLiteral("TableDiff"),
                QStringLiteral("表对比：「对比列」锚定多选浮层"));
        }
    }

    // =========================================================================
    // 51–55: Toast, Command Palette, Import (CSV / Clipboard), Export
    // =========================================================================
    win.switchViewMode(0);
    win.setCatalogVisible(true);
    pumpEventsMs(220);

    // 51: Active Toast banner over Analysis
    if (auto* toastHost = AurryToastHost::forWidget(&win)) {
        toastHost->success(QStringLiteral("已导出 219 行结果至本地文件"), QStringLiteral("打开目录"), []() {});
        cap.captureWindow(win, QStringLiteral("51_toast_notification_active.png"),
                          QStringLiteral("Overlay"), QStringLiteral("底部无阻塞 Sonner 吐司通知与操作链接"), 180);
        if (auto* closeBtn = win.findChild<QPushButton*>(QStringLiteral("aurryToastCloseBtn"))) {
            closeBtn->click();
            pumpEventsMs(80);
        }
    }

    // 52: Command Palette (anchored non-modal dropdown beneath ⌘K pill)
    {
        win.openCommandPalette();
        pumpEventsMs(160);
        cap.captureWindow(win, QStringLiteral("52_command_palette_inline.png"),
                          QStringLiteral("Overlay"),
                          QStringLiteral("命令面板 ⌘K：锚定右上角胶囊的非模态下拉面板"), 80);
        win.openCommandPalette(); // toggle close
        pumpEventsMs(80);
    }

    // 53 & 54: Full-canvas Import CSV preview & Clipboard mode inside MainWindow
    QTemporaryDir csvTmp;
    const QString demoCsv = csvTmp.filePath(QStringLiteral("customer_transactions_2025.csv"));
    {
        QFile f(demoCsv);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write("\xEF\xBB\xBF");
            f.write("交易流水号,证件编号,机构代码,大区,城市,品类,交易日期,金额\n");
            f.write("6222020200123456789,11010119900101123X,000123,华东,上海,电子设备,2025-03-01,18500.50\n");
            f.write("6222020200987654321,310101198812120019,000456,华南,深圳,软件服务,2025-03-02,24300.00\n");
            f.write("6222020200555666777,440101199205064568,001088,华北,北京,工业配件,2025-03-03,9620.75\n");
            f.write("6222020200111222333,51010119950819002X,000007,西南,成都,办公用品,2025-03-04,5480.20\n");
            f.write("6222020200444333222,330101199103240081,000219,华东,杭州,电子设备,2025-03-05,31200.00\n");
            f.write("6222020200777888999,320101199411112233,000602,华东,南京,软件服务,2025-03-06,12980.40\n");
        }
    }
    {
        win.openImportWizard(demoCsv);
        pumpEventsMs(240);
        cap.captureWindow(win, QStringLiteral("53_import_csv_preview_full_canvas.png"),
                          QStringLiteral("ImportExport"),
                          QStringLiteral("导入向导全画布页：单文件 CSV 8 列长编码保护预览"), 100);

        win.openClipboardImportWizard(
            QStringLiteral("订单编号\t大区\t金额\nORD-9001\t华东\t18500.50\nORD-9002\t华南\t24300.00\n"));
        pumpEventsMs(180);
        cap.captureWindow(win, QStringLiteral("54_import_clipboard_mode_full_canvas.png"),
                          QStringLiteral("ImportExport"),
                          QStringLiteral("导入向导全画布页：剪贴板粘贴建表实时解析"), 100);

        win.switchViewMode(0);
        pumpEventsMs(120);
    }

    // 55: Full-canvas Export page inside MainWindow
    {
        win.openExportDialog();
        pumpEventsMs(180);
        cap.captureWindow(win, QStringLiteral("55_export_page_full_canvas.png"),
                          QStringLiteral("ImportExport"),
                          QStringLiteral("导出向导全画布页：统一承接全应用导出流程"), 100);
        win.switchViewMode(0);
        pumpEventsMs(120);
    }

    // 56: Non-modal docked HierarchyEditorPanel in rightPaneStack beside live DataGridView
    {
        win.openHierarchyEditor();
        pumpEventsMs(180);
        cap.captureWindow(win, QStringLiteral("56_hierarchy_editor_docked.png"),
                          QStringLiteral("Drawer"),
                          QStringLiteral("维度层级编辑器：右侧停靠非模态面板与实时网格并排"), 100);
        win.closeHierarchyEditor();
        pumpEventsMs(100);
    }

    // 57: Responsive StepEditorDrawerHost at 1024x660 narrow viewport (zero modal fallback)
    {
        win.resize(1024, 660);
        pumpEventsMs(140);
        win.openStepEditorDrawer(StepKind::Filter, -1);
        pumpEventsMs(200);
        cap.captureWindow(win, QStringLiteral("57_step_drawer_narrow_1024x660.png"),
                          QStringLiteral("Drawer"),
                          QStringLiteral("1024×660 窄视口响应式右侧步骤抽屉（零模态降级）"), 100);
        win.closeStepEditorDrawer(true);
        win.resize(1440, 900);
        pumpEventsMs(120);
    }

    cap.writeReports();
    std::fprintf(stdout,
                 "[capture_ui_matrix] Captured %zu single-light screenshots into %s "
                 "(dark_canvas_regressions=%zu, palette_drift_regressions=%zu)\n",
                 cap.records().size(), outDir.absolutePath().toUtf8().constData(),
                 cap.darkCanvasRegressionCount(), cap.paletteDriftRegressionCount());
    if (cap.records().size() < 50) {
        std::fprintf(stderr, "[capture_ui_matrix] ERROR: captured %zu screenshots (< 50 required)\n",
                     cap.records().size());
        return 2;
    }
    if (!cap.allShotsO3Verified()) {
        std::fprintf(stderr,
                     "[capture_ui_matrix] ERROR: Origami O3 pixel audit failed "
                     "(dark_canvas_regressions=%zu, palette_drift_regressions=%zu)\n",
                     cap.darkCanvasRegressionCount(), cap.paletteDriftRegressionCount());
        return 3;
    }
    return 0;
}
