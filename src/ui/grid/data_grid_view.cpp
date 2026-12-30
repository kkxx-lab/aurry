#include "ui/grid/data_grid_view.hpp"

#include "core/sql_utils.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/grid/long_text_drawer.hpp"
#include "ui/grid/profile_header_view.hpp"
#include "ui/grid/virtual_table_model.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFrame>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShortcut>
#include <QShowEvent>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <xlocale.h>

namespace aurry::ui {

namespace {

constexpr int kRowHeight = GridCellDelegate::kRowHeight; // 32px
constexpr int kMaxSelectionStatCells = 50000;

std::optional<double> parseNumericCell(const CellValue& cell, const ColumnSchema& schema) {
    if (cell.is_null) return std::nullopt;
    if (cell.numeric_hint.has_value()) {
        const double v = *cell.numeric_hint;
        return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
    }
    if (!is_numeric_category(schema.category) || schema.is_code_like) {
        return std::nullopt;
    }
    if (cell.text.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    const double v = strtod_l(cell.text.c_str(), &endPtr, cLoc);
    if (endPtr == cell.text.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString fmtHudNum(double v) {
    if (!std::isfinite(v)) return QStringLiteral("-");
    QString s = QString::number(v, 'f', 2);
    if (s.endsWith(QStringLiteral(".00"))) {
        s.chop(3);
    }
    const std::string grouped = format_number_grouped(s.toStdString(), true);
    return QString::fromUtf8(grouped.data(), static_cast<qsizetype>(grouped.size()));
}

QString stripCommasForFilter(const std::string& raw) {
    QString out;
    out.reserve(static_cast<qsizetype>(raw.size()));
    for (char c : raw) {
        if (c != ',' && c != ' ') out.append(QLatin1Char(c));
    }
    return out;
}

QStringList parseClipboardList(const QString& text) {
    QStringList out;
    if (text.isEmpty()) return out;
    static const QRegularExpression kSplitRe(QStringLiteral(R"([\r\n\t,;，；]+)"));
    const QStringList parts = text.split(kSplitRe, Qt::SkipEmptyParts);
    std::unordered_set<std::string> seen;
    seen.reserve(static_cast<size_t>(parts.size()));
    for (const QString& raw : parts) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) continue;
        const std::string key = trimmed.toStdString();
        if (seen.insert(key).second) {
            out.push_back(trimmed);
        }
    }
    return out;
}

QString truncateForMenu(const QString& s, int maxLen = 28) {
    QString clean = s;
    clean.replace(QLatin1Char('\r'), QLatin1Char(' '));
    clean.replace(QLatin1Char('\n'), QLatin1Char(' '));
    if (clean.size() > maxLen) {
        clean.truncate(maxLen);
        clean.append(QStringLiteral("…"));
    }
    return clean;
}

// 浮动玻璃选区统计胶囊（仅 cell_count >= 2 时显示；点击复制到剪贴板并弹出 1.2s 翠绿 ✓ 已复制 微提示）
class SelectionHudPill : public QWidget {
public:
    explicit SelectionHudPill(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("selectionHudPill"));
        setProperty("hudShadowMargin", kShadowMargin);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_TranslucentBackground);
        setToolTip(QStringLiteral("点击复制汇总数值到剪贴板"));
        hide();

        toast_timer_.setSingleShot(true);
        toast_timer_.setInterval(1200);
        connect(&toast_timer_, &QTimer::timeout, this, [this]() {
            copied_toast_ = false;
            updateSizeAndPaint();
            if (onSizeChanged) onSizeChanged();
        });

        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
            update();
        });
    }

    static constexpr int kShadowMargin = 16;
    static constexpr int kPillHeight = 30;

    std::function<void()> onSizeChanged;

    void setViewportWidth(int vpW) {
        if (viewport_width_ == vpW) return;
        viewport_width_ = vpW;
        if (isVisible()) {
            updateSizeAndPaint();
        }
    }

    void setStats(const SelectionStats& stats) {
        stats_ = stats;
        if (stats_.cell_count < 2) {
            copied_toast_ = false;
            toast_timer_.stop();
            hide();
            return;
        }
        if (stats_.numeric_count > 0 && stats_.sum.has_value()) {
            const QString sumStr = fmtHudNum(*stats_.sum);
            const QString avgStr = stats_.avg.has_value() ? fmtHudNum(*stats_.avg) : QStringLiteral("-");
            compact_text_ = QStringLiteral("%1 格 · 求和 %2 · 均值 %3")
                                .arg(stats_.cell_count)
                                .arg(sumStr, avgStr);
            full_text_ = compact_text_;
            if (stats_.min_val.has_value() && stats_.max_val.has_value()) {
                full_text_ += QStringLiteral(" · 范围 %1–%2")
                                  .arg(fmtHudNum(*stats_.min_val), fmtHudNum(*stats_.max_val));
            }
            copy_value_ = sumStr;
        } else {
            compact_text_ = QStringLiteral("%1 格 · 非空 %2 · 去重 %3")
                                .arg(stats_.cell_count)
                                .arg(stats_.non_null_count)
                                .arg(stats_.distinct_count);
            full_text_ = compact_text_;
            copy_value_ = compact_text_;
        }
        updateSizeAndPaint();
        show();
        raise();
    }

    [[nodiscard]] QSize idealSize() const {
        const auto& tm = ThemeManager::instance();
        const QFont f = tm.monoFont(12.0, copied_toast_);
        const QFontMetrics fm(f);
        const QString disp = displayText();
        const int textW = std::max(fm.horizontalAdvance(disp), fm.boundingRect(disp).width());
        const int maxInnerW =
            (viewport_width_ > 0) ? std::max(60, std::min(460, viewport_width_ - 32)) : 460;
        const int minInnerW = std::min(136, maxInnerW);
        const int innerW = std::clamp(textW + 44, minInnerW, maxInnerW);
        return QSize(innerW + kShadowMargin * 2, kPillHeight + kShadowMargin * 2);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& pal = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF cardRect(kShadowMargin, kShadowMargin,
                              width() - kShadowMargin * 2, kPillHeight);
        paintFloatingSheet(p, cardRect, 15.0, true, false);

        if (copied_toast_) {
            QColor toastBg = pal.semantic_added_bg;
            toastBg.setAlpha(isDark ? 235 : 242);
            p.setPen(QPen(pal.semantic_added, 1.0));
            p.setBrush(toastBg);
            p.drawRoundedRect(cardRect.adjusted(0.5, 0.5, -0.5, -0.5), 15.0, 15.0);
        } else if (hovered_) {
            QColor hoverTint = pal.bg_hover;
            hoverTint.setAlpha(isDark ? 90 : 120);
            p.setPen(Qt::NoPen);
            p.setBrush(hoverTint);
            p.drawRoundedRect(cardRect.adjusted(1.0, 1.0, -1.0, -1.0), 14.0, 14.0);
        }

        const QFont f = tm.monoFont(12.0, copied_toast_);
        p.setFont(f);
        p.setPen(copied_toast_ ? pal.semantic_added : pal.text_primary);
        const QString disp = displayText();
        const QFontMetrics fm(f);
        const QRectF textRect = cardRect.adjusted(14.0, 0.0, -14.0, 0.0);
        p.drawText(textRect, Qt::AlignCenter,
                   fm.elidedText(disp, Qt::ElideRight, static_cast<int>(textRect.width())));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && !copy_value_.isEmpty()) {
            if (auto* cb = QApplication::clipboard()) {
                cb->setText(copy_value_);
            }
            copied_toast_ = true;
            toast_timer_.start();
            updateSizeAndPaint();
            if (onSizeChanged) onSizeChanged();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void enterEvent(QEnterEvent*) override {
        hovered_ = true;
        update();
    }

    void leaveEvent(QEvent*) override {
        hovered_ = false;
        update();
    }

private:
    [[nodiscard]] QString displayText() const {
        if (copied_toast_) {
            return QStringLiteral("✓ 已复制 ") + copy_value_;
        }
        if (viewport_width_ > 0 && viewport_width_ < 640) {
            return compact_text_;
        }
        return full_text_;
    }

    void updateSizeAndPaint() {
        const QSize sz = idealSize();
        resize(sz);
        update();
    }

    SelectionStats stats_;
    QString full_text_;
    QString compact_text_;
    QString copy_value_;
    int viewport_width_ = 0;
    bool hovered_ = false;
    bool copied_toast_ = false;
    QTimer toast_timer_;
};

// 冻结边界 6px 柔和渐变投影覆盖条（让滚动列优雅潜入冻结列下方）
class FrozenShadowStrip : public QWidget {
public:
    explicit FrozenShadowStrip(QWidget* parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setFixedWidth(6);
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const bool isDark = (ThemeManager::instance().mode() == ThemeMode::Dark);
        QPainter p(this);
        QLinearGradient grad(0.0, 0.0, static_cast<qreal>(width()), 0.0);
        grad.setColorAt(0.0, QColor(0, 0, 0, isDark ? 82 : 24));
        grad.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(rect(), grad);
    }
};

// 冻结列覆盖层视图（同步主表模型、悬停行与选区，右侧绘制 1.5px 精密脊线）
class FrozenOverlayTableView : public QTableView {
public:
    explicit FrozenOverlayTableView(QTableView* master, QWidget* parent = nullptr)
        : QTableView(parent), master_(master) {
        setFrameShape(QFrame::NoFrame);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        setShowGrid(false);
        setAlternatingRowColors(false);
        setSelectionBehavior(QAbstractItemView::SelectItems);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setContextMenuPolicy(Qt::CustomContextMenu);
        verticalHeader()->hide();
        verticalHeader()->setDefaultSectionSize(kRowHeight);
        verticalHeader()->setMinimumSectionSize(kRowHeight);
        verticalHeader()->setMaximumSectionSize(kRowHeight);
    }

    std::function<void(int)> onHoverRowChanged;

protected:
    void wheelEvent(QWheelEvent* event) override {
        if (master_ && master_->verticalScrollBar()) {
            QApplication::sendEvent(master_->verticalScrollBar(), event);
            return;
        }
        QTableView::wheelEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (onHoverRowChanged) {
            const QModelIndex idx = indexAt(event->pos());
            onHoverRowChanged(idx.isValid() ? idx.row() : -1);
        }
        QTableView::mouseMoveEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        if (onHoverRowChanged) onHoverRowChanged(-1);
        QTableView::leaveEvent(event);
    }

    void paintEvent(QPaintEvent* event) override {
        QTableView::paintEvent(event);
        QPainter painter(viewport());
        const auto& p = ThemeManager::instance().palette();
        const int x = viewport()->width() - 1;
        painter.setPen(QPen(p.border_strong, 1.5));
        painter.drawLine(x, 0, x, viewport()->height());
    }

private:
    QTableView* master_ = nullptr;
};

// 主表视图：监听几何变化、滚动条可见性与整行悬停
class MainGridTableView : public QTableView {
public:
    explicit MainGridTableView(QWidget* parent = nullptr) : QTableView(parent) {
        setMouseTracking(true);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        setShowGrid(false);
        setAlternatingRowColors(false);
        setSelectionBehavior(QAbstractItemView::SelectItems);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setWordWrap(false);
        verticalHeader()->setDefaultSectionSize(kRowHeight);
        verticalHeader()->setMinimumSectionSize(kRowHeight);
        verticalHeader()->setMaximumSectionSize(kRowHeight);
        verticalHeader()->setFixedWidth(44);
    }

    std::function<void()> onGeometryChanged;
    std::function<void()> onViewportResized;
    std::function<void(int)> onHoverRowChanged;

protected:
    void resizeEvent(QResizeEvent* event) override {
        QTableView::resizeEvent(event);
        if (onViewportResized) onViewportResized();
        if (onGeometryChanged) onGeometryChanged();
    }

    void showEvent(QShowEvent* event) override {
        QTableView::showEvent(event);
        if (onViewportResized) onViewportResized();
        if (onGeometryChanged) onGeometryChanged();
    }

    void scrollContentsBy(int dx, int dy) override {
        QTableView::scrollContentsBy(dx, dy);
        if (onGeometryChanged) onGeometryChanged();
    }

    void paintEvent(QPaintEvent* event) override {
        QTableView::paintEvent(event);
        auto* hbar = horizontalScrollBar();
        if (hbar && hbar->maximum() > 0 && hbar->value() < hbar->maximum()) {
            const int vpW = viewport()->width();
            const int vpH = viewport()->height();
            constexpr int kFadeW = 16;
            if (vpW > kFadeW && vpH > 0) {
                QPainter p(viewport());
                const auto& pal = ThemeManager::instance().palette();
                const bool isDark = (ThemeManager::instance().mode() == ThemeMode::Dark);
                QLinearGradient grad(vpW - kFadeW, 0.0, vpW, 0.0);
                QColor sc = pal.shadow_color;
                sc.setAlpha(0);
                grad.setColorAt(0.0, sc);
                sc.setAlpha(isDark ? 56 : 18);
                grad.setColorAt(1.0, sc);
                p.fillRect(QRect(vpW - kFadeW, 0, kFadeW, vpH), grad);
            }
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (onHoverRowChanged) {
            const QModelIndex idx = indexAt(event->pos());
            onHoverRowChanged(idx.isValid() ? idx.row() : -1);
        }
        QTableView::mouseMoveEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        if (onHoverRowChanged) onHoverRowChanged(-1);
        QTableView::leaveEvent(event);
    }
};

} // namespace

// ============================================================================
// DataGridView::Impl
// ============================================================================

struct DataGridView::Impl {
    DataGridView* q = nullptr;
    IQueryEngine* engine = nullptr;

    VirtualTableModel* model = nullptr;
    GridCellDelegate* delegate = nullptr;

    MainGridTableView* mainView = nullptr;
    FrozenOverlayTableView* frozenView = nullptr;
    FrozenShadowStrip* frozenShadow = nullptr;
    SelectionHudPill* hudPill = nullptr;
    ProfileHeaderView* mainHeader = nullptr;
    ProfileHeaderView* frozenHeader = nullptr;

    // 网格查找条
    QFrame* findBar = nullptr;
    QLineEdit* findEdit = nullptr;
    QLabel* findCountLabel = nullptr;
    QCheckBox* findCaseCheck = nullptr;
    QPushButton* findFilterAllBtn = nullptr;
    std::vector<std::pair<int, int>> findMatches;
    int findCurrentIndex = -1;

    // 右侧滑入抽屉栈（独立使用时展示列详细画像 / 长文本查看器）
    QStackedWidget* drawerStack = nullptr;
    ColumnProfileDrawer* profileDrawer = nullptr;
    LongTextDrawer* longTextDrawer = nullptr;

    // 当前表头列画像缓存（供 1-click bin filter 查找分箱范围/标签）
    std::unordered_map<std::string, ColumnBriefProfile> briefProfilesByCol;

    // 状态字段
    int frozenCols = 0;
    bool thousandSep = true;
    bool diffHighlightMode = false;
    bool diffMergedMode = true;
    bool diffOnlyChangedColumns = false;
    bool inlineDataBars = true;
    bool autoStretchColumns = true;
    bool externalProfileHost = false;
    bool externalLongTextHost = false;
    bool drillEnabled = false;
    bool isHierarchyMode = false;
    bool externalProfilesSet = false;
    uint64_t queryGeneration = 0;

    // 排序指示器同步状态（兼容 queryFinished 前/后调用）
    bool hasSortIndicator = false;
    QString sortIndicatorCol;
    bool sortIndicatorAsc = true;

    // 比例铺满基础列宽与防重入标志
    std::vector<int> baseColWidths;
    bool userManuallyResized = false;
    bool programmaticResize = false;
    int lastViewportWidth = -1;

    // 后台列画像异步任务
    std::atomic<uint64_t> briefProfileToken{0};
    std::atomic<uint64_t> fullProfileToken{0};
    std::thread briefProfileThread;
    std::thread fullProfileThread;

    ~Impl() {
        briefProfileToken.fetch_add(1, std::memory_order_release);
        fullProfileToken.fetch_add(1, std::memory_order_release);
        if (briefProfileThread.joinable()) briefProfileThread.join();
        if (fullProfileThread.joinable()) fullProfileThread.join();
    }

    void joinBriefThread() {
        briefProfileToken.fetch_add(1, std::memory_order_release);
        if (briefProfileThread.joinable()) briefProfileThread.join();
    }

    void joinFullThread() {
        fullProfileToken.fetch_add(1, std::memory_order_release);
        if (fullProfileThread.joinable()) fullProfileThread.join();
    }

    void setHoveredRow(int row) {
        if (delegate->hoveredRow() == row) return;
        delegate->setHoveredRow(row);
        mainView->viewport()->update();
        if (frozenView->isVisible()) {
            frozenView->viewport()->update();
        }
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        if (findBar) {
            findBar->setStyleSheet(
                QStringLiteral("QFrame#gridFindBar { background-color: %1; "
                               "border-bottom: 1px solid %2; }")
                    .arg(p.bg_subtle.name(), p.border_hairline.name()));
        }
        if (mainView) mainView->viewport()->update();
        if (frozenView) frozenView->viewport()->update();
        if (frozenShadow) frozenShadow->update();
        if (hudPill) hudPill->update();
        if (mainHeader) mainHeader->viewport()->update();
        if (frozenHeader) frozenHeader->viewport()->update();
    }

    void applySortIndicatorToHeaders() {
        if (!mainHeader || !frozenHeader) return;
        if (!hasSortIndicator || sortIndicatorCol.isEmpty()) {
            mainHeader->clearSortState();
            frozenHeader->clearSortState();
            return;
        }
        const std::string target = sortIndicatorCol.toStdString();
        const auto& cols = model->columns();
        for (int i = 0; i < static_cast<int>(cols.size()); ++i) {
            if (cols[static_cast<size_t>(i)].name == target) {
                mainHeader->setSortColumnState(i, sortIndicatorAsc);
                frozenHeader->setSortColumnState(i, sortIndicatorAsc);
                return;
            }
        }
        mainHeader->clearSortState();
        frozenHeader->clearSortState();
    }

    void positionHudPill() {
        if (!hudPill || !hudPill->isVisible() || !mainView) return;
        const QRect vp = mainView->viewport()->geometry();
        hudPill->setViewportWidth(vp.width());
        const QSize sz = hudPill->idealSize();
        hudPill->resize(sz);
        const int x = vp.right() - sz.width() + SelectionHudPill::kShadowMargin - 14;
        const int y = vp.bottom() - sz.height() + SelectionHudPill::kShadowMargin - 14;
        hudPill->move(std::max(vp.left() + 4 - SelectionHudPill::kShadowMargin, x),
                      std::max(vp.top() + 4 - SelectionHudPill::kShadowMargin, y));
        hudPill->raise();
    }

    void applyDiffColumnLayout() {
        model->setDiffHighlightMode(diffHighlightMode);
        model->setDiffMergedMode(diffMergedMode);
        delegate->setDiffHighlightMode(diffHighlightMode);
        delegate->setDiffMergedMode(diffMergedMode);
        mainHeader->setDiffMode(diffHighlightMode, diffMergedMode);
        frozenHeader->setDiffMode(diffHighlightMode, diffMergedMode);

        const auto& cols = model->columns();
        const int colCount = static_cast<int>(cols.size());
        if (colCount == 0) return;

        std::unordered_set<std::string> changedBases;
        if (diffHighlightMode && diffOnlyChangedColumns && model->changedColsColumn() >= 0) {
            const int ccCol = model->changedColsColumn();
            const int maxScan = std::min(model->rowCount(), 2000);
            for (int r = 0; r < maxScan; ++r) {
                if (!model->isRowCached(r)) continue;
                const CellValue* cv = model->cellAt(r, ccCol);
                if (!cv || cv->is_null || cv->text.empty()) continue;
                std::string_view sv(cv->text);
                size_t pos = 0;
                while (pos <= sv.size()) {
                    size_t comma = sv.find(',', pos);
                    size_t end = (comma == std::string_view::npos) ? sv.size() : comma;
                    std::string_view part = sv.substr(pos, end - pos);
                    while (!part.empty() && (part.front() == ' ' || part.front() == '\t'))
                        part.remove_prefix(1);
                    while (!part.empty() && (part.back() == ' ' || part.back() == '\t'))
                        part.remove_suffix(1);
                    if (!part.empty()) changedBases.emplace(part);
                    if (comma == std::string_view::npos) break;
                    pos = comma + 1;
                }
            }
        }

        for (int c = 0; c < colCount; ++c) {
            bool hideCol = false;
            if (diffHighlightMode) {
                if (diffMergedMode && model->isNewDiffColumn(c)) {
                    // Hide 新__X when a paired 旧__X exists (merged into 旧__X display)
                    const std::string base = cols[static_cast<size_t>(c)].name.substr(std::string_view("新__").size());
                    for (int k = 0; k < colCount; ++k) {
                        if (cols[static_cast<size_t>(k)].name == "旧__" + base) {
                            hideCol = true;
                            break;
                        }
                    }
                }
                if (!hideCol && diffOnlyChangedColumns &&
                    (model->isOldDiffColumn(c) || model->isNewDiffColumn(c))) {
                    const auto& nm = cols[static_cast<size_t>(c)].name;
                    const std::string base =
                        nm.substr(model->isOldDiffColumn(c) ? std::string_view("旧__").size()
                                                            : std::string_view("新__").size());
                    if (!changedBases.empty() && !changedBases.contains(base)) {
                        hideCol = true;
                    }
                }
            }
            mainView->setColumnHidden(c, hideCol);
        }

        autoSizeColumns();
        updateFrozenColumnsVisibility();
        mainView->viewport()->update();
        frozenView->viewport()->update();
    }

    void autoSizeColumns() {
        const auto& cols = model->columns();
        const int colCount = static_cast<int>(cols.size());
        if (colCount == 0) {
            baseColWidths.clear();
            updateOverflowIndicator();
            return;
        }

        const auto& tm = ThemeManager::instance();
        const QFontMetrics titleFm(tm.uiFont(13, QFont::DemiBold));
        const QFontMetrics tagFm(tm.captionFont(12, false));
        const QFontMetrics monoFm(tm.monoFont(13.0));
        const QFontMetrics uiFm(tm.uiFont(13, false));
        const int sampleRows = std::min(model->rowCount(), 60);

        baseColWidths.assign(static_cast<size_t>(colCount), 120);
        userManuallyResized = false;

        programmaticResize = true;
        for (int c = 0; c < colCount; ++c) {
            const auto& col = cols[static_cast<size_t>(c)];

            // Specialized crisp widths for Table Diff metadata columns
            if (diffHighlightMode && col.name == "_diff_status") {
                baseColWidths[static_cast<size_t>(c)] = 88;
                mainView->setColumnWidth(c, 88);
                frozenView->setColumnWidth(c, 88);
                continue;
            }
            if (diffHighlightMode && col.name == "_changed_cols") {
                baseColWidths[static_cast<size_t>(c)] = 144;
                mainView->setColumnWidth(c, 144);
                frozenView->setColumnWidth(c, 144);
                continue;
            }

            QString displayHeader = QString::fromStdString(col.name);
            if (diffHighlightMode) {
                if (col.name.rfind("旧__", 0) == 0) {
                    const QString base = QString::fromStdString(
                        col.name.substr(std::string_view("旧__").size()));
                    displayHeader = diffMergedMode ? base : (base + QStringLiteral(" · 基准"));
                } else if (col.name.rfind("新__", 0) == 0) {
                    const QString base = QString::fromStdString(
                        col.name.substr(std::string_view("新__").size()));
                    displayHeader = base + QStringLiteral(" · 对比");
                }
            }

            const bool isNum = is_numeric_category(col.category) && !col.is_code_like;
            const auto catSv = category_label_zh(col.category);
            const QString tagTxt =
                col.is_code_like
                    ? QStringLiteral("编码")
                    : QString::fromUtf8(catSv.data(), static_cast<qsizetype>(catSv.size()));

            int headerNeed =
                titleFm.horizontalAdvance(displayHeader) + tagFm.horizontalAdvance(tagTxt) + 46;
            int w = std::max(headerNeed, isNum ? 128 : (col.is_code_like ? 158 : 116));

            const bool isMergedDiffCol =
                diffHighlightMode && diffMergedMode && model->pairedNewColumnFor(c) >= 0;

            for (int r = 0; r < sampleRows; ++r) {
                const CellValue* cell = model->cellAt(r, c);
                if (isMergedDiffCol) {
                    const QModelIndex idx = model->index(r, c);
                    const QString status = idx.data(GridRoles::DiffStatusRole).toString();
                    const bool changed = idx.data(GridRoles::IsChangedCellRole).toBool();
                    if (status == QStringLiteral("变更") && changed) {
                        const QString oldS = (!cell || cell->is_null)
                                                 ? QStringLiteral("NULL")
                                                 : idx.data(Qt::DisplayRole).toString();
                        const bool newNull = idx.data(GridRoles::DiffNewIsNullRole).toBool();
                        const QString newS = newNull ? QStringLiteral("NULL")
                                                     : idx.data(GridRoles::DiffNewTextRole).toString();
                        const QString deltaS = idx.data(GridRoles::DiffDeltaTextRole).toString();
                        const QString merged =
                            oldS + QStringLiteral(" → ") + newS +
                            (deltaS.isEmpty() ? QString() : (QStringLiteral("  ") + deltaS));
                        const int cellW =
                            (isNum ? monoFm.horizontalAdvance(merged)
                                   : uiFm.horizontalAdvance(merged)) +
                            42;
                        w = std::max(w, cellW);
                        continue;
                    }
                    if (status == QStringLiteral("新增")) {
                        const QString newS = idx.data(GridRoles::DiffNewTextRole).toString();
                        const int cellW =
                            (isNum ? monoFm.horizontalAdvance(newS) : uiFm.horizontalAdvance(newS)) +
                            32;
                        w = std::max(w, cellW);
                        continue;
                    }
                }

                if (!cell || cell->is_null) continue;
                QString displayText;
                if (thousandSep && isNum) {
                    const std::string grouped = format_number_grouped(cell->text, true);
                    displayText = QString::fromUtf8(grouped.data(), static_cast<qsizetype>(grouped.size()));
                } else {
                    const size_t cap = col.is_code_like ? 48 : 34;
                    displayText = QString::fromUtf8(
                        cell->text.data(), static_cast<qsizetype>(std::min(cell->text.size(), cap)));
                }
                const int cellW =
                    ((isNum || col.is_code_like || col.category == LogicalCategory::Date ||
                      col.category == LogicalCategory::Timestamp)
                         ? monoFm.horizontalAdvance(displayText)
                         : uiFm.horizontalAdvance(displayText)) +
                    32;
                w = std::max(w, cellW);
            }

            const int minW = isMergedDiffCol ? 124 : (isNum ? 116 : 108);
            const int maxW = isMergedDiffCol ? 300 : (col.is_code_like ? 244 : 260);
            w = std::clamp(w, minW, maxW);
            baseColWidths[static_cast<size_t>(c)] = w;
            mainView->setColumnWidth(c, w);
            frozenView->setColumnWidth(c, w);
        }
        programmaticResize = false;

        applyAutoStretchColumns();
    }

    void applyAutoStretchColumns() {
        const auto& cols = model->columns();
        const int colCount = static_cast<int>(cols.size());
        if (colCount == 0 || static_cast<int>(baseColWidths.size()) != colCount) {
            updateOverflowIndicator();
            return;
        }

        const int vpW = mainView->viewport()->width();
        if (vpW <= 40) {
            updateOverflowIndicator();
            return;
        }
        lastViewportWidth = vpW;

        if (!autoStretchColumns || userManuallyResized) {
            updateOverflowIndicator();
            return;
        }

        int totalBaseW = 0;
        std::vector<int> targetW = baseColWidths;
        std::vector<double> weights(static_cast<size_t>(colCount), 0.0);
        double totalWeight = 0.0;

        for (int c = 0; c < colCount; ++c) {
            if (mainView->isColumnHidden(c)) continue;
            totalBaseW += baseColWidths[static_cast<size_t>(c)];

            const auto& col = cols[static_cast<size_t>(c)];
            if (diffHighlightMode && (col.name == "_diff_status" || col.name == "_rollup_level")) {
                continue; // keep narrow status column crisp
            }
            const bool isMergedDiffCol =
                diffHighlightMode && diffMergedMode && model->pairedNewColumnFor(c) >= 0;
            double wt = 0.0;
            if (isMergedDiffCol) {
                wt = 3.0; // highest priority: inline "old → new +delta" breathes cleanly
            } else if (diffHighlightMode && col.name == "_changed_cols") {
                wt = 1.5;
            } else if (col.is_code_like || c < frozenCols) {
                wt = 0.0; // keep narrow pin/code columns crisp while flexible cols exist
            } else if (col.category == LogicalCategory::Text) {
                wt = 2.0;
            } else if (is_numeric_category(col.category) ||
                       col.category == LogicalCategory::Date ||
                       col.category == LogicalCategory::Timestamp) {
                wt = 1.0;
            } else {
                wt = 0.6;
            }
            weights[static_cast<size_t>(c)] = wt;
            totalWeight += wt;
        }

        if (totalBaseW > 0 && totalBaseW < vpW) {
            const int slack = vpW - totalBaseW;
            if (totalWeight <= 0.0) {
                for (int c = 0; c < colCount; ++c) {
                    if (mainView->isColumnHidden(c)) continue;
                    if (diffHighlightMode && cols[static_cast<size_t>(c)].name == "_diff_status") {
                        continue;
                    }
                    weights[static_cast<size_t>(c)] = 1.0;
                    totalWeight += 1.0;
                }
            }
            if (totalWeight > 0.0) {
                int distributed = 0;
                int primaryCol = -1;
                double maxWt = -1.0;
                for (int c = 0; c < colCount; ++c) {
                    const double wt = weights[static_cast<size_t>(c)];
                    if (wt <= 0.0) continue;
                    const int add = static_cast<int>(
                        std::floor(static_cast<double>(slack) * (wt / totalWeight)));
                    targetW[static_cast<size_t>(c)] += add;
                    distributed += add;
                    if (wt > maxWt) {
                        maxWt = wt;
                        primaryCol = c;
                    }
                }
                if (primaryCol >= 0 && distributed < slack) {
                    targetW[static_cast<size_t>(primaryCol)] += (slack - distributed);
                }
            }
        }

        programmaticResize = true;
        for (int c = 0; c < colCount; ++c) {
            if (mainView->isColumnHidden(c)) continue;
            if (mainView->columnWidth(c) != targetW[static_cast<size_t>(c)]) {
                mainView->setColumnWidth(c, targetW[static_cast<size_t>(c)]);
            }
            if (c < frozenCols && frozenView->columnWidth(c) != targetW[static_cast<size_t>(c)]) {
                frozenView->setColumnWidth(c, targetW[static_cast<size_t>(c)]);
            }
        }
        programmaticResize = false;

        updateFrozenGeometry();
        updateOverflowIndicator();
    }

    void updateOverflowIndicator() {
        if (!mainView || !mainHeader) return;
        auto* hbar = mainView->horizontalScrollBar();
        const bool hasOverflow = (hbar != nullptr) && (hbar->maximum() > 0) &&
                                 (hbar->value() < hbar->maximum());
        int hiddenRight = 0;
        if (hasOverflow) {
            const int vpW = mainView->viewport()->width();
            const int colCount = model->columnCount();
            for (int c = 0; c < colCount; ++c) {
                if (mainView->isColumnHidden(c)) continue;
                const int secLeft = mainHeader->sectionViewportPosition(c);
                const int secRight = secLeft + mainHeader->sectionSize(c);
                if (secRight > vpW + 12) {
                    ++hiddenRight;
                }
            }
            if (hiddenRight == 0) hiddenRight = 1;
        }
        mainHeader->setRightOverflowState(hasOverflow, hiddenRight);
        mainView->viewport()->update();
    }

    void updateFrozenColumnsVisibility() {
        const int colCount = model->columnCount();
        const int effFrozen = std::clamp(frozenCols, 0, std::max(0, colCount));

        mainHeader->setFrozenColumnCount(effFrozen);
        frozenHeader->setFrozenColumnCount(effFrozen);

        if (effFrozen <= 0 || colCount <= 0) {
            frozenView->hide();
            if (frozenShadow) frozenShadow->hide();
            return;
        }

        programmaticResize = true;
        for (int c = 0; c < colCount; ++c) {
            const bool hiddenInMain = mainView->isColumnHidden(c);
            frozenView->setColumnHidden(c, (c >= effFrozen) || hiddenInMain);
            if (c < effFrozen && !hiddenInMain) {
                frozenView->setColumnWidth(c, mainView->columnWidth(c));
            }
        }
        programmaticResize = false;
        frozenView->show();
        frozenView->raise();
        updateFrozenGeometry();
    }

    void updateFrozenGeometry() {
        const int colCount = model->columnCount();
        const int effFrozen = std::clamp(frozenCols, 0, std::max(0, colCount));
        if (effFrozen <= 0 || colCount <= 0 || !frozenView->isVisible()) {
            if (frozenShadow) frozenShadow->hide();
            positionHudPill();
            return;
        }

        int frozenWidth = 0;
        for (int c = 0; c < effFrozen; ++c) {
            if (!mainView->isColumnHidden(c)) {
                frozenWidth += mainView->columnWidth(c);
            }
        }
        const int maxAllowW = std::max(0, mainView->viewport()->width() - 40);
        frozenWidth = std::min(frozenWidth, maxAllowW);

        const int x = mainView->verticalHeader()->width() + mainView->frameWidth();
        const int y = mainView->frameWidth();
        const int h = mainView->viewport()->height() + mainView->horizontalHeader()->height();

        frozenView->setGeometry(x, y, frozenWidth, std::max(0, h));
        frozenView->verticalScrollBar()->setValue(mainView->verticalScrollBar()->value());

        if (frozenShadow) {
            if (frozenWidth > 0) {
                frozenShadow->setGeometry(x + frozenWidth, y, 6, std::max(0, h));
                frozenShadow->show();
                frozenShadow->raise();
            } else {
                frozenShadow->hide();
            }
        }
        positionHudPill();
    }

    void storeBriefProfiles(const std::vector<ColumnBriefProfile>& profiles) {
        briefProfilesByCol.clear();
        std::unordered_map<std::string, int64_t> distinctCounts;
        distinctCounts.reserve(profiles.size());
        for (const auto& prof : profiles) {
            briefProfilesByCol[prof.column_name] = prof;
            distinctCounts[prof.column_name] = prof.distinct_count;
        }
        model->setColumnDistinctCounts(distinctCounts);
        mainHeader->setColumnProfiles(profiles);
        frozenHeader->setColumnProfiles(profiles);
    }

    void handleHeaderBinClick(int logicalIndex, int binIndex) {
        if (logicalIndex < 0 || logicalIndex >= static_cast<int>(model->columns().size())) return;
        const auto& schema = model->columns()[static_cast<size_t>(logicalIndex)];
        const auto it = briefProfilesByCol.find(schema.name);
        if (it == briefProfilesByCol.end()) return;
        const auto& bins = it->second.bins;
        if (binIndex < 0 || binIndex >= static_cast<int>(bins.size())) return;

        const QString colName = QString::fromStdString(schema.name);
        const auto& bin = bins[static_cast<size_t>(binIndex)];
        if (!bin.min_val.empty() && !bin.max_val.empty()) {
            emit q->quickFilterRequested(colName, FilterOp::Between,
                                         {stripCommasForFilter(bin.min_val),
                                          stripCommasForFilter(bin.max_val)});
        } else if (!bin.label.empty()) {
            if (bin.label == "NULL") {
                emit q->quickFilterRequested(colName, FilterOp::IsNull, {});
            } else {
                emit q->quickFilterRequested(colName, FilterOp::Eq,
                                             {QString::fromStdString(bin.label)});
            }
        }
    }

    void computeSelectionStats() {
        SelectionStats stats;
        auto* selModel = mainView->selectionModel();
        if (!selModel || model->columnCount() == 0 || model->rowCount() == 0) {
            if (hudPill) hudPill->setStats(stats);
            emit q->selectionStatsChanged(stats);
            return;
        }

        const QItemSelection ranges = selModel->selection();
        if (ranges.isEmpty()) {
            if (hudPill) hudPill->setStats(stats);
            emit q->selectionStatsChanged(stats);
            return;
        }

        const auto& cols = model->columns();
        std::unordered_set<std::string> distinctValues;
        double sum = 0.0;
        double kahanC = 0.0;
        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();

        int scanned = 0;
        for (const QItemSelectionRange& range : ranges) {
            const int rTop = std::max(0, range.top());
            const int rBot = std::min(model->rowCount() - 1, range.bottom());
            const int cLeft = std::max(0, range.left());
            const int cRight = std::min(model->columnCount() - 1, range.right());

            for (int r = rTop; r <= rBot; ++r) {
                for (int c = cLeft; c <= cRight; ++c) {
                    if (mainView->isColumnHidden(c)) continue;
                    ++stats.cell_count;
                    if (scanned >= kMaxSelectionStatCells) {
                        continue;
                    }
                    ++scanned;
                    const CellValue* cell = model->cellAt(r, c);
                    if (!cell || cell->is_null) continue;

                    ++stats.non_null_count;
                    distinctValues.insert(cell->text);

                    if (auto num = parseNumericCell(*cell, cols[static_cast<size_t>(c)])) {
                        ++stats.numeric_count;
                        const double v = *num;
                        const double y = v - kahanC;
                        const double t = sum + y;
                        kahanC = (t - sum) - y;
                        sum = t;
                        if (v < minV) minV = v;
                        if (v > maxV) maxV = v;
                    }
                }
            }
        }

        stats.distinct_count = static_cast<int64_t>(distinctValues.size());
        if (stats.numeric_count > 0) {
            stats.sum = sum;
            stats.avg = sum / static_cast<double>(stats.numeric_count);
            stats.min_val = minV;
            stats.max_val = maxV;
        }

        if (hudPill) {
            if (mainView) {
                hudPill->setViewportWidth(mainView->viewport()->width());
            }
            hudPill->setStats(stats);
            positionHudPill();
        }
        emit q->selectionStatsChanged(stats);
    }

    void triggerLocalStaticProfiles(const QueryResultTable& result) {
        std::vector<ColumnBriefProfile> profiles;
        const size_t maxCols = std::min<size_t>(result.columns.size(), 64);
        profiles.reserve(maxCols);

        std::vector<std::vector<CellValue>> sampleRows;
        const std::vector<std::vector<CellValue>>* rowSrc = &result.rows;
        if (result.rows.size() > 2000) {
            sampleRows.assign(result.rows.begin(), result.rows.begin() + 2000);
            rowSrc = &sampleRows;
        }

        for (size_t c = 0; c < maxCols; ++c) {
            profiles.push_back(ColumnProfileDrawer::computeLocalBriefProfile(
                result.columns[c], *rowSrc, static_cast<int>(c)));
        }
        storeBriefProfiles(profiles);
    }

    void launchAsyncBriefProfiles() {
        if (!engine || model->isStaticMode() || model->currentSql().trimmed().isEmpty() ||
            externalProfilesSet) {
            return;
        }
        joinBriefThread();
        const uint64_t token = briefProfileToken.fetch_add(1, std::memory_order_acq_rel) + 1;
        const uint64_t gen = queryGeneration;
        const std::string sqlStd = model->currentSql().toStdString();
        IQueryEngine* eng = engine;
        QPointer<DataGridView> self(q);

        briefProfileThread = std::thread([this, self, eng, sqlStd, token, gen]() {
            if (briefProfileToken.load(std::memory_order_acquire) != token) return;
            auto res = eng->profile_columns_brief(sqlStd, 64);
            if (briefProfileToken.load(std::memory_order_acquire) != token || !res.has_value()) {
                return;
            }
            auto sharedProfiles =
                std::make_shared<std::vector<ColumnBriefProfile>>(std::move(res.value()));
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, gen, sharedProfiles]() {
                    if (!self || self->d_->queryGeneration != gen || self->d_->externalProfilesSet) {
                        return;
                    }
                    self->d_->storeBriefProfiles(*sharedProfiles);
                },
                Qt::QueuedConnection);
        });
    }

    void openColumnProfile(int colIdx) {
        if (colIdx < 0 || colIdx >= static_cast<int>(model->columns().size())) return;
        const auto& schema = model->columns()[static_cast<size_t>(colIdx)];
        const QString colName = QString::fromStdString(schema.name);
        const auto catSv = category_label_zh(schema.category);
        const QString typeLabel =
            schema.duckdb_type.empty()
                ? QString::fromUtf8(catSv.data(), static_cast<qsizetype>(catSv.size()))
                : QString::fromStdString(schema.duckdb_type);

        emit q->columnProfileInspectRequested(colName);

        if (!externalProfileHost) {
            drawerStack->setCurrentWidget(profileDrawer);
            drawerStack->show();
        }

        if (model->isStaticMode() || !engine || model->currentSql().trimmed().isEmpty()) {
            std::vector<std::vector<CellValue>> rows;
            const int maxRows = std::min(model->rowCount(), 10000);
            rows.reserve(static_cast<size_t>(maxRows));
            for (int r = 0; r < maxRows; ++r) {
                if (!model->isRowCached(r)) continue;
                std::vector<CellValue> oneRow(static_cast<size_t>(colIdx) + 1);
                if (const CellValue* cv = model->cellAt(r, colIdx)) {
                    oneRow[static_cast<size_t>(colIdx)] = *cv;
                }
                rows.push_back(std::move(oneRow));
            }
            const ColumnFullProfile prof =
                ColumnProfileDrawer::computeLocalFullProfile(schema, rows, colIdx, 20);
            if (!externalProfileHost) {
                profileDrawer->setProfile(prof);
            }
            emit q->columnProfileLoaded(prof);
            return;
        }

        if (!externalProfileHost) {
            profileDrawer->showLoading(colName, typeLabel);
        }
        emit q->columnProfileLoading(colName, typeLabel);

        joinFullThread();
        const uint64_t token = fullProfileToken.fetch_add(1, std::memory_order_acq_rel) + 1;
        const std::string sqlStd = model->currentSql().toStdString();
        const std::string colStd = schema.name;
        IQueryEngine* eng = engine;
        QPointer<DataGridView> self(q);

        fullProfileThread = std::thread([this, self, eng, sqlStd, colStd, colName, token]() {
            if (fullProfileToken.load(std::memory_order_acquire) != token) return;
            auto res = eng->profile_column_full(sqlStd, colStd, 20);
            if (fullProfileToken.load(std::memory_order_acquire) != token) return;
            auto sharedRes = std::make_shared<Result<ColumnFullProfile>>(std::move(res));
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, colName, sharedRes]() {
                    if (!self) return;
                    if (sharedRes->has_value()) {
                        if (!self->d_->externalProfileHost) {
                            self->d_->profileDrawer->setProfile(sharedRes->value());
                        }
                        emit self->columnProfileLoaded(sharedRes->value());
                    } else {
                        const QString errMsg =
                            QString::fromStdString(sharedRes->error().full_message());
                        if (!self->d_->externalProfileHost) {
                            self->d_->profileDrawer->showError(colName, errMsg);
                        }
                        emit self->columnProfileFailed(colName, errMsg);
                    }
                },
                Qt::QueuedConnection);
        });
    }

    void openLongText(int row, int col) {
        if (row < 0 || col < 0 || col >= static_cast<int>(model->columns().size())) return;
        const QString colName = QString::fromStdString(model->columns()[static_cast<size_t>(col)].name);
        const CellValue* cell = model->cellAt(row, col);
        const bool isNull = !cell || cell->is_null;
        const QString raw = isNull ? QString()
                                   : QString::fromUtf8(cell->text.data(),
                                                       static_cast<qsizetype>(cell->text.size()));
        if (externalLongTextHost) {
            emit q->longTextInspectRequested(colName, static_cast<int64_t>(row), raw, isNull);
            return;
        }
        longTextDrawer->setCellContent(colName, row, raw, isNull);
        drawerStack->setCurrentWidget(longTextDrawer);
        drawerStack->show();
    }

    void handleDoubleClick(const QModelIndex& idx) {
        if (!idx.isValid()) return;
        const int row = idx.row();
        const int col = idx.column();
        if (col < 0 || col >= static_cast<int>(model->columns().size())) return;

        if (drillEnabled) {
            if (isHierarchyMode) {
                const CellValue* cell = model->cellAt(row, col);
                const bool isNull = !cell || cell->is_null;
                const QString val = isNull ? QString() : QString::fromStdString(cell->text);
                emit q->hierarchyDrillDownRequested(val, isNull);
            } else {
                emit q->drillThroughRequested(row, col, model->rowValues(row));
            }
            return;
        }

        const CellValue* cell = model->cellAt(row, col);
        if (cell && !cell->is_null) {
            const bool looksJson =
                (!cell->text.empty() && (cell->text.front() == '{' || cell->text.front() == '['));
            if (cell->text.size() >= 48 || cell->text.find('\n') != std::string::npos || looksJson) {
                openLongText(row, col);
            }
        }
    }

    void showHeaderContextMenu(int col, const QPoint& globalPos) {
        if (col < 0 || col >= static_cast<int>(model->columns().size())) return;
        const auto& schema = model->columns()[static_cast<size_t>(col)];
        const QString colName = QString::fromStdString(schema.name);

        QMenu menu(q);
        menu.setObjectName(QStringLiteral("columnHeaderContextMenu"));

        menu.addAction(QStringLiteral("升序排列"), q, [this, col, colName]() {
            hasSortIndicator = true;
            sortIndicatorCol = colName;
            sortIndicatorAsc = true;
            mainHeader->setSortColumnState(col, true);
            frozenHeader->setSortColumnState(col, true);
            emit q->quickSortRequested(colName, true);
        });
        menu.addAction(QStringLiteral("降序排列"), q, [this, col, colName]() {
            hasSortIndicator = true;
            sortIndicatorCol = colName;
            sortIndicatorAsc = false;
            mainHeader->setSortColumnState(col, false);
            frozenHeader->setSortColumnState(col, false);
            emit q->quickSortRequested(colName, false);
        });
        menu.addAction(QStringLiteral("列详细画像"), q, [this, col]() { openColumnProfile(col); });

        menu.addSeparator();

        auto* cleanMenu = menu.addMenu(QStringLiteral("清洗与转换"));
        cleanMenu->addAction(QStringLiteral("重命名列…"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("rename"));
        });
        cleanMenu->addAction(QStringLiteral("转换数据类型…"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("cast"));
        });
        cleanMenu->addAction(QStringLiteral("填充空值…"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("fill_null"));
        });
        cleanMenu->addAction(QStringLiteral("拆分列…"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("split"));
        });
        if (schema.category == LogicalCategory::Text) {
            cleanMenu->addSeparator();
            cleanMenu->addAction(QStringLiteral("去除首尾空白"), q, [this, colName]() {
                emit q->columnActionRequested(colName, QStringLiteral("trim"));
            });
            cleanMenu->addAction(QStringLiteral("转为大写"), q, [this, colName]() {
                emit q->columnActionRequested(colName, QStringLiteral("upper"));
            });
            cleanMenu->addAction(QStringLiteral("转为小写"), q, [this, colName]() {
                emit q->columnActionRequested(colName, QStringLiteral("lower"));
            });
        }

        auto* analyzeMenu = menu.addMenu(QStringLiteral("快速分析"));
        analyzeMenu->addAction(QStringLiteral("按此列分组计数"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("group_by"));
        });
        analyzeMenu->addAction(QStringLiteral("按此列去重"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("dedupe"));
        });
        analyzeMenu->addAction(QStringLiteral("按此列查重"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("find_dups"));
        });

        auto* nullMenu = menu.addMenu(QStringLiteral("空值筛选"));
        nullMenu->addAction(QStringLiteral("仅看空值 (IS NULL)"), q, [this, colName]() {
            emit q->quickFilterRequested(colName, FilterOp::IsNull, {});
        });
        nullMenu->addAction(QStringLiteral("排除空值 (IS NOT NULL)"), q, [this, colName]() {
            emit q->quickFilterRequested(colName, FilterOp::IsNotNull, {});
        });

        menu.addSeparator();
        menu.addAction(QStringLiteral("冻结至此列"), q,
                       [this, col]() { q->setFrozenColumnCount(col + 1); });
        if (frozenCols > 0) {
            menu.addAction(QStringLiteral("取消冻结列"), q,
                           [this]() { q->setFrozenColumnCount(0); });
        }
        menu.addAction(QStringLiteral("隐藏此列"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("hide"));
        });
        menu.addAction(QStringLiteral("复制列名"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("copy_name"));
        });

        menu.exec(globalPos);
    }

    void showContextMenu(QTableView* view, const QPoint& viewportPos) {
        const QModelIndex idx = view->indexAt(viewportPos);
        if (!idx.isValid()) return;
        const int row = idx.row();
        const int col = idx.column();
        if (col < 0 || col >= static_cast<int>(model->columns().size())) return;

        const auto& schema = model->columns()[static_cast<size_t>(col)];
        const QString colName = QString::fromStdString(schema.name);
        const CellValue* cell = model->cellAt(row, col);
        const bool isNull = !cell || cell->is_null;
        const QString rawVal = isNull ? QString()
                                      : QString::fromUtf8(cell->text.data(),
                                                          static_cast<qsizetype>(cell->text.size()));
        const QString previewVal = isNull ? QStringLiteral("NULL") : truncateForMenu(rawVal);

        QMenu menu(q);
        menu.setObjectName(QStringLiteral("cellContextMenu"));

        menu.addAction(
            isNull ? QStringLiteral("按此值筛选 (IS NULL)")
                   : QStringLiteral("按此值筛选 (= %1)").arg(previewVal),
            q, [this, colName, isNull, rawVal]() {
                if (isNull) {
                    emit q->quickFilterRequested(colName, FilterOp::IsNull, {});
                } else {
                    emit q->quickFilterRequested(colName, FilterOp::Eq, {rawVal});
                }
            });

        menu.addAction(
            isNull ? QStringLiteral("排除此值 (IS NOT NULL)")
                   : QStringLiteral("排除此值 (≠ %1)").arg(previewVal),
            q, [this, colName, isNull, rawVal]() {
                if (isNull) {
                    emit q->quickFilterRequested(colName, FilterOp::IsNotNull, {});
                } else {
                    emit q->quickFilterRequested(colName, FilterOp::Neq, {rawVal});
                }
            });

        if (!isNull &&
            (is_numeric_category(schema.category) || schema.category == LogicalCategory::Date ||
             schema.category == LogicalCategory::Timestamp)) {
            menu.addAction(QStringLiteral("大于此值 (> %1)").arg(previewVal), q,
                           [this, colName, rawVal]() {
                               emit q->quickFilterRequested(colName, FilterOp::Gt, {rawVal});
                           });
            menu.addAction(QStringLiteral("小于此值 (< %1)").arg(previewVal), q,
                           [this, colName, rawVal]() {
                               emit q->quickFilterRequested(colName, FilterOp::Lt, {rawVal});
                           });
        }

        if (!isNull) {
            menu.addAction(QStringLiteral("仅看空值 (IS NULL)"), q, [this, colName]() {
                emit q->quickFilterRequested(colName, FilterOp::IsNull, {});
            });
            menu.addAction(QStringLiteral("排除空值 (IS NOT NULL)"), q, [this, colName]() {
                emit q->quickFilterRequested(colName, FilterOp::IsNotNull, {});
            });
        }

        menu.addAction(QStringLiteral("从剪贴板粘贴列表批量 IN 筛选"), q, [this, colName]() {
            const QString clipText =
                QApplication::clipboard() ? QApplication::clipboard()->text() : QString();
            const QStringList items = parseClipboardList(clipText);
            if (!items.isEmpty()) {
                emit q->quickFilterRequested(colName, FilterOp::InList, items);
            }
        });

        menu.addSeparator();
        menu.addAction(QStringLiteral("复制单元格"), q, [isNull, rawVal]() {
            if (auto* cb = QApplication::clipboard()) {
                cb->setText(isNull ? QString() : rawVal);
            }
        });
        menu.addAction(QStringLiteral("复制选区 (TSV)"), q,
                       [this]() { q->copySelectionToClipboard(); });
        menu.addAction(QStringLiteral("复制整列值"), q, [this, col]() {
            QStringList lines;
            const int limit = std::min(model->rowCount(), 50000);
            lines.reserve(limit);
            for (int r = 0; r < limit; ++r) {
                if (!model->isRowCached(r)) continue;
                const CellValue* c = model->cellAt(r, col);
                lines.push_back((!c || c->is_null) ? QString()
                                                   : QString::fromStdString(c->text));
            }
            if (auto* cb = QApplication::clipboard()) {
                cb->setText(lines.join(QLatin1Char('\n')));
            }
        });

        const bool looksLongOrJson =
            !isNull && (rawVal.size() >= 24 || rawVal.contains(QLatin1Char('\n')) ||
                        rawVal.startsWith(QLatin1Char('{')) || rawVal.startsWith(QLatin1Char('[')));
        if (looksLongOrJson) {
            menu.addSeparator();
            menu.addAction(QStringLiteral("查看长文本 / JSON"), q,
                           [this, row, col]() { openLongText(row, col); });
        }

        if (drillEnabled) {
            menu.addSeparator();
            if (isHierarchyMode) {
                menu.addAction(QStringLiteral("层级下钻 (%1)").arg(previewVal), q,
                               [this, rawVal, isNull]() {
                                   emit q->hierarchyDrillDownRequested(rawVal, isNull);
                               });
            }
            menu.addAction(QStringLiteral("穿透明细 (Drill-Through)"), q, [this, row, col]() {
                emit q->drillThroughRequested(row, col, model->rowValues(row));
            });
        }

        menu.exec(view->viewport()->mapToGlobal(viewportPos));
    }

    [[nodiscard]] bool isPartiallyCached() const {
        if (model->isStaticMode()) return false;
        const int64_t cachedRows =
            static_cast<int64_t>(model->cachedPageCount()) * VirtualTableModel::kPageSize;
        return model->totalRowCount() > cachedRows;
    }

    void updateFindFilterAllVisibility() {
        if (!findFilterAllBtn || !findEdit) return;
        const bool canFilterAll = !diffHighlightMode && !findEdit->text().trimmed().isEmpty();
        findFilterAllBtn->setVisible(canFilterAll);
    }

    void updateFindMatches() {
        const QString needle = findEdit->text();
        const bool cs = findCaseCheck->isChecked();
        updateFindFilterAllVisibility();
        if (needle.isEmpty()) {
            findMatches.clear();
            findCurrentIndex = -1;
            findCountLabel->setText(QStringLiteral("0 / 0"));
            model->clearSearchState();
            return;
        }
        findMatches = model->findMatches(needle, cs, 2000);
        if (findMatches.empty()) {
            findCurrentIndex = -1;
            if (isPartiallyCached()) {
                findCountLabel->setText(
                    diffHighlightMode
                        ? QStringLiteral("已缓冲页无匹配")
                        : QStringLiteral("已缓冲页 0 处 · 点击「筛选全表」搜全量"));
            } else {
                findCountLabel->setText(QStringLiteral("无匹配"));
            }
            model->setSearchState(needle, cs, -1, -1);
            return;
        }
        findCurrentIndex = 0;
        jumpToFindMatch(0);
    }

    void jumpToFindMatch(int delta) {
        if (findMatches.empty()) return;
        const int n = static_cast<int>(findMatches.size());
        findCurrentIndex = ((findCurrentIndex + delta) % n + n) % n;
        const auto [r, c] = findMatches[static_cast<size_t>(findCurrentIndex)];
        model->setSearchState(findEdit->text(), findCaseCheck->isChecked(), r, c);
        if (isPartiallyCached()) {
            findCountLabel->setText(
                diffHighlightMode
                    ? QStringLiteral("已缓冲页 %1 / %2").arg(findCurrentIndex + 1).arg(n)
                    : QStringLiteral("已缓冲页 %1 / %2 · 点击「筛选全表」搜全量")
                          .arg(findCurrentIndex + 1)
                          .arg(n));
        } else {
            findCountLabel->setText(QStringLiteral("%1 / %2").arg(findCurrentIndex + 1).arg(n));
        }

        const QModelIndex idx = model->index(r, c);
        mainView->setCurrentIndex(idx);
        mainView->scrollTo(idx, QAbstractItemView::PositionAtCenter);
        updateFrozenGeometry();
    }

    void closeFindBar() {
        findBar->hide();
        findMatches.clear();
        findCurrentIndex = -1;
        model->clearSearchState();
        mainView->setFocus();
    }
};

// ============================================================================
// DataGridView
// ============================================================================

DataGridView::DataGridView(IQueryEngine* engine, QWidget* parent)
    : QWidget(parent), d_(std::make_unique<Impl>()) {
    d_->q = this;
    d_->engine = engine;

    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    // 1. 顶部可折叠查找条 (Cmd/Ctrl+F)
    d_->findBar = new QFrame(this);
    d_->findBar->setObjectName(QStringLiteral("gridFindBar"));
    auto* findLay = new QHBoxLayout(d_->findBar);
    findLay->setContentsMargins(10, 5, 10, 5);
    findLay->setSpacing(6);

    auto* findLabel = new QLabel(QStringLiteral("查找"), d_->findBar);
    findLabel->setProperty("secondary", true);
    findLay->addWidget(findLabel);

    d_->findEdit = new QLineEdit(d_->findBar);
    d_->findEdit->setPlaceholderText(QStringLiteral("在当前结果中查找… (回车下一个)"));
    d_->findEdit->setClearButtonEnabled(true);
    d_->findEdit->setMaximumWidth(280);
    findLay->addWidget(d_->findEdit, 1);

    d_->findCountLabel = new QLabel(QStringLiteral("0 / 0"), d_->findBar);
    d_->findCountLabel->setFont(ThemeManager::instance().monoFont(12.0));
    d_->findCountLabel->setProperty("muted", true);
    d_->findCountLabel->setMinimumWidth(56);
    d_->findCountLabel->setAlignment(Qt::AlignCenter);
    findLay->addWidget(d_->findCountLabel);

    auto* prevBtn = new QPushButton(QStringLiteral("上一个"), d_->findBar);
    prevBtn->setProperty("variant", QStringLiteral("ghost"));
    findLay->addWidget(prevBtn);

    auto* nextBtn = new QPushButton(QStringLiteral("下一个"), d_->findBar);
    nextBtn->setProperty("variant", QStringLiteral("ghost"));
    findLay->addWidget(nextBtn);

    d_->findCaseCheck = new QCheckBox(QStringLiteral("区分大小写"), d_->findBar);
    findLay->addWidget(d_->findCaseCheck);

    d_->findFilterAllBtn = new QPushButton(QStringLiteral("筛选全表"), d_->findBar);
    d_->findFilterAllBtn->setObjectName(QStringLiteral("findFilterAllBtn"));
    d_->findFilterAllBtn->setProperty("variant", QStringLiteral("outline"));
    d_->findFilterAllBtn->setToolTip(QStringLiteral("在全量数据所有列中筛选包含此关键词的行"));
    d_->findFilterAllBtn->hide();
    connect(d_->findFilterAllBtn, &QPushButton::clicked, this, [this]() {
        const QString kw = d_->findEdit->text().trimmed();
        if (!kw.isEmpty()) {
            emit globalQuickFilterRequested(kw, d_->findCaseCheck->isChecked());
        }
    });
    findLay->addWidget(d_->findFilterAllBtn);

    findLay->addStretch(1);

    auto* closeFindBtn = new QPushButton(d_->findBar);
    closeFindBtn->setProperty("variant", QStringLiteral("ghost"));
    closeFindBtn->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_secondary, 13));
    closeFindBtn->setIconSize(QSize(13, 13));
    closeFindBtn->setFixedSize(24, 24);
    closeFindBtn->setToolTip(QStringLiteral("关闭查找 (Esc)"));
    findLay->addWidget(closeFindBtn);

    d_->findBar->hide();
    outerLayout->addWidget(d_->findBar);

    // 2. 主体区域：左侧 Swiss 纯纸数据表（含冻结列、柔光阴影条、浮动玻璃 HUD）+ 右侧可选抽屉栈
    auto* bodyLayout = new QHBoxLayout();
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    d_->model = new VirtualTableModel(engine, this);
    d_->delegate = new GridCellDelegate(this);

    d_->mainView = new MainGridTableView(this);
    d_->mainView->setModel(d_->model);
    d_->mainView->setItemDelegate(d_->delegate);

    d_->mainHeader = new ProfileHeaderView(d_->mainView);
    d_->mainView->setHorizontalHeader(d_->mainHeader);

    d_->frozenView = new FrozenOverlayTableView(d_->mainView, d_->mainView);
    d_->frozenView->setModel(d_->model);
    d_->frozenView->setSelectionModel(d_->mainView->selectionModel());
    d_->frozenView->setItemDelegate(d_->delegate);

    d_->frozenHeader = new ProfileHeaderView(d_->frozenView);
    d_->frozenView->setHorizontalHeader(d_->frozenHeader);
    d_->frozenView->hide();

    d_->frozenShadow = new FrozenShadowStrip(d_->mainView);
    d_->hudPill = new SelectionHudPill(d_->mainView);
    d_->hudPill->onSizeChanged = [this]() { d_->positionHudPill(); };

    d_->mainView->onGeometryChanged = [this]() {
        d_->updateFrozenGeometry();
        d_->updateOverflowIndicator();
    };
    d_->mainView->onViewportResized = [this]() {
        if (d_->mainView->viewport()->width() != d_->lastViewportWidth) {
            d_->applyAutoStretchColumns();
        }
    };
    d_->mainView->onHoverRowChanged = [this](int row) { d_->setHoveredRow(row); };
    d_->frozenView->onHoverRowChanged = [this](int row) { d_->setHoveredRow(row); };

    bodyLayout->addWidget(d_->mainView, 1);

    d_->drawerStack = new QStackedWidget(this);
    d_->profileDrawer = new ColumnProfileDrawer(d_->drawerStack);
    d_->longTextDrawer = new LongTextDrawer(d_->drawerStack);
    d_->drawerStack->addWidget(d_->profileDrawer);
    d_->drawerStack->addWidget(d_->longTextDrawer);
    d_->drawerStack->setFixedWidth(304);
    d_->drawerStack->hide();
    bodyLayout->addWidget(d_->drawerStack);

    outerLayout->addLayout(bodyLayout, 1);

    // --- 信号绑定 ---
    connect(d_->mainView->verticalScrollBar(), &QScrollBar::valueChanged,
            d_->frozenView->verticalScrollBar(), &QScrollBar::setValue);
    connect(d_->frozenView->verticalScrollBar(), &QScrollBar::valueChanged,
            d_->mainView->verticalScrollBar(), &QScrollBar::setValue);
    connect(d_->mainView->horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this]() { d_->updateOverflowIndicator(); });
    connect(d_->mainView->horizontalScrollBar(), &QScrollBar::rangeChanged, this,
            [this]() { d_->updateOverflowIndicator(); });

    connect(d_->mainHeader, &QHeaderView::sectionResized, this,
            [this](int logicalIndex, int, int newSize) {
                if (!d_->programmaticResize) {
                    d_->userManuallyResized = true;
                }
                if (logicalIndex < d_->frozenCols && newSize > 0 &&
                    !d_->mainView->isColumnHidden(logicalIndex)) {
                    if (d_->frozenView->columnWidth(logicalIndex) != newSize) {
                        d_->frozenView->setColumnWidth(logicalIndex, newSize);
                    }
                    d_->updateFrozenGeometry();
                }
                if (!d_->programmaticResize) {
                    d_->updateOverflowIndicator();
                }
            });
    connect(d_->frozenHeader, &QHeaderView::sectionResized, this,
            [this](int logicalIndex, int, int newSize) {
                if (!d_->programmaticResize) {
                    d_->userManuallyResized = true;
                }
                if (logicalIndex < d_->frozenCols && newSize > 0 &&
                    !d_->mainView->isColumnHidden(logicalIndex)) {
                    if (d_->mainView->columnWidth(logicalIndex) != newSize) {
                        d_->mainView->setColumnWidth(logicalIndex, newSize);
                    }
                    d_->updateFrozenGeometry();
                }
                if (!d_->programmaticResize) {
                    d_->updateOverflowIndicator();
                }
            });

    connect(d_->mainView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current, const QModelIndex&) {
                if (!current.isValid() || d_->frozenCols <= 0 || current.column() < d_->frozenCols) {
                    return;
                }
                const QRect rect = d_->mainView->visualRect(current);
                const int frozenW = d_->frozenView->isVisible() ? d_->frozenView->width() : 0;
                if (rect.left() < frozenW) {
                    auto* hbar = d_->mainView->horizontalScrollBar();
                    hbar->setValue(hbar->value() - (frozenW - rect.left()));
                }
            });

    connect(d_->mainView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { d_->computeSelectionStats(); });

    auto bindHeaderSignals = [this](ProfileHeaderView* hdr, ProfileHeaderView* peer) {
        connect(hdr, &ProfileHeaderView::sectionSortClicked, this,
                [this, peer](int logicalIndex, bool ascending) {
                    peer->setSortColumnState(logicalIndex, ascending);
                    if (logicalIndex >= 0 &&
                        logicalIndex < static_cast<int>(d_->model->columns().size())) {
                        const QString colName = QString::fromStdString(
                            d_->model->columns()[static_cast<size_t>(logicalIndex)].name);
                        d_->hasSortIndicator = true;
                        d_->sortIndicatorCol = colName;
                        d_->sortIndicatorAsc = ascending;
                        emit quickSortRequested(colName, ascending);
                    }
                });
        connect(hdr, &ProfileHeaderView::sectionProfileClicked, this,
                [this](int logicalIndex) { d_->openColumnProfile(logicalIndex); });
        connect(hdr, &ProfileHeaderView::sectionBinFilterClicked, this,
                [this](int logicalIndex, int binIndex) {
                    d_->handleHeaderBinClick(logicalIndex, binIndex);
                });
        connect(hdr, &ProfileHeaderView::sectionContextMenuRequested, this,
                [this](int logicalIndex, const QPoint& globalPos) {
                    d_->showHeaderContextMenu(logicalIndex, globalPos);
                });
    };
    bindHeaderSignals(d_->mainHeader, d_->frozenHeader);
    bindHeaderSignals(d_->frozenHeader, d_->mainHeader);

    connect(d_->profileDrawer, &ColumnProfileDrawer::closeRequested, d_->drawerStack,
            &QWidget::hide);
    connect(d_->profileDrawer, &ColumnProfileDrawer::quickFilterRequested, this,
            &DataGridView::quickFilterRequested);
    connect(d_->longTextDrawer, &LongTextDrawer::closeRequested, d_->drawerStack, &QWidget::hide);

    connect(d_->mainView, &QTableView::customContextMenuRequested, this,
            [this](const QPoint& pos) { d_->showContextMenu(d_->mainView, pos); });
    connect(d_->frozenView, &QTableView::customContextMenuRequested, this,
            [this](const QPoint& pos) { d_->showContextMenu(d_->frozenView, pos); });
    connect(d_->mainView, &QTableView::doubleClicked, this,
            [this](const QModelIndex& idx) { d_->handleDoubleClick(idx); });
    connect(d_->frozenView, &QTableView::doubleClicked, this,
            [this](const QModelIndex& idx) { d_->handleDoubleClick(idx); });

    connect(d_->model, &VirtualTableModel::queryStarted, this, &DataGridView::queryStarted);
    connect(d_->model, &VirtualTableModel::queryFailed, this, &DataGridView::queryFailed);
    connect(d_->model, &VirtualTableModel::queryFinished, this,
            [this](int64_t totalRows, int colCount, double elapsedMs) {
                // Sleek dynamic row-number gutter width (42px <10k / 52px <1M / 64px >=1M)
                const int vHeaderW = (totalRows >= 1000000LL) ? 64 : (totalRows >= 10000LL ? 52 : 42);
                d_->mainView->verticalHeader()->setFixedWidth(vHeaderW);
                d_->mainHeader->setColumns(d_->model->columns());
                d_->frozenHeader->setColumns(d_->model->columns());
                d_->applySortIndicatorToHeaders();
                d_->applyDiffColumnLayout();
                d_->launchAsyncBriefProfiles();
                emit queryFinished(totalRows, colCount, elapsedMs);
            });

    connect(d_->findEdit, &QLineEdit::textChanged, this, [this]() { d_->updateFindMatches(); });
    connect(d_->findEdit, &QLineEdit::returnPressed, this, [this]() {
        const bool shift = (QApplication::keyboardModifiers() & Qt::ShiftModifier) != 0;
        d_->jumpToFindMatch(shift ? -1 : 1);
    });
    connect(d_->findCaseCheck, &QCheckBox::toggled, this, [this]() { d_->updateFindMatches(); });
    connect(prevBtn, &QPushButton::clicked, this, [this]() { d_->jumpToFindMatch(-1); });
    connect(nextBtn, &QPushButton::clicked, this, [this]() { d_->jumpToFindMatch(1); });
    connect(closeFindBtn, &QPushButton::clicked, this, [this]() { d_->closeFindBar(); });

    auto* findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, &DataGridView::showFindBar);

    auto* copyShortcut = new QShortcut(QKeySequence::Copy, this);
    copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(copyShortcut, &QShortcut::activated, this, [this]() {
        if (!d_->findEdit->hasFocus()) {
            copySelectionToClipboard();
        }
    });

    auto* escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), d_->findBar);
    escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escShortcut, &QShortcut::activated, this, [this]() { d_->closeFindBar(); });

    d_->applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this]() { d_->applyTheme(); });
}

DataGridView::~DataGridView() = default;

void DataGridView::setQuery(const QString& sql, const QString& groupKey) {
    ++d_->queryGeneration;
    d_->externalProfilesSet = false;
    d_->userManuallyResized = false;
    d_->baseColWidths.clear();
    d_->hasSortIndicator = false;
    d_->sortIndicatorCol.clear();
    d_->sortIndicatorAsc = true;
    d_->joinBriefThread();
    d_->joinFullThread();
    d_->mainHeader->clearSortState();
    d_->frozenHeader->clearSortState();
    d_->mainHeader->setRightOverflowState(false, 0);
    d_->storeBriefProfiles({});
    if (d_->hudPill) d_->hudPill->hide();
    d_->model->setQuery(sql, groupKey);
}

void DataGridView::setStaticResult(const QueryResultTable& result) {
    ++d_->queryGeneration;
    d_->externalProfilesSet = false;
    d_->userManuallyResized = false;
    d_->baseColWidths.clear();
    d_->hasSortIndicator = false;
    d_->sortIndicatorCol.clear();
    d_->sortIndicatorAsc = true;
    d_->joinBriefThread();
    d_->joinFullThread();
    d_->mainHeader->clearSortState();
    d_->frozenHeader->clearSortState();
    d_->mainHeader->setRightOverflowState(false, 0);
    if (d_->hudPill) d_->hudPill->hide();
    d_->model->setStaticResult(result);
    d_->triggerLocalStaticProfiles(result);
}

void DataGridView::clear() {
    ++d_->queryGeneration;
    d_->externalProfilesSet = false;
    d_->userManuallyResized = false;
    d_->baseColWidths.clear();
    d_->hasSortIndicator = false;
    d_->sortIndicatorCol.clear();
    d_->sortIndicatorAsc = true;
    d_->joinBriefThread();
    d_->joinFullThread();
    d_->model->clear();
    d_->mainHeader->clearSortState();
    d_->frozenHeader->clearSortState();
    d_->mainHeader->setColumns({});
    d_->frozenHeader->setColumns({});
    d_->mainHeader->setRightOverflowState(false, 0);
    d_->storeBriefProfiles({});
    d_->drawerStack->hide();
    if (d_->hudPill) d_->hudPill->hide();
    d_->updateFrozenColumnsVisibility();
}

void DataGridView::setFrozenColumnCount(int count) {
    const int clamped = std::max(0, count);
    if (d_->frozenCols == clamped) return;
    d_->frozenCols = clamped;
    d_->updateFrozenColumnsVisibility();
    emit frozenColumnCountChanged(d_->frozenCols);
}

int DataGridView::frozenColumnCount() const {
    return d_->frozenCols;
}

void DataGridView::setThousandSeparatorEnabled(bool enabled) {
    if (d_->thousandSep == enabled) return;
    d_->thousandSep = enabled;
    d_->model->setThousandSeparatorEnabled(enabled);
}

bool DataGridView::thousandSeparatorEnabled() const {
    return d_->thousandSep;
}

void DataGridView::setDiffHighlightMode(bool enabled) {
    d_->diffHighlightMode = enabled;
    d_->updateFindFilterAllVisibility();
    d_->applyDiffColumnLayout();
}

void DataGridView::setDiffMergedMode(bool merged) {
    if (d_->diffMergedMode == merged) return;
    d_->diffMergedMode = merged;
    if (d_->diffHighlightMode) {
        d_->applyDiffColumnLayout();
    } else {
        d_->model->setDiffMergedMode(merged);
        d_->delegate->setDiffMergedMode(merged);
    }
}

bool DataGridView::isDiffMergedMode() const {
    return d_->diffMergedMode;
}

void DataGridView::setDiffOnlyChangedColumns(bool onlyChanged) {
    if (d_->diffOnlyChangedColumns == onlyChanged) return;
    d_->diffOnlyChangedColumns = onlyChanged;
    if (d_->diffHighlightMode) {
        d_->applyDiffColumnLayout();
    }
}

void DataGridView::setExternalProfileHost(bool external) {
    d_->externalProfileHost = external;
    if (external && d_->drawerStack && d_->drawerStack->currentWidget() == d_->profileDrawer) {
        d_->drawerStack->hide();
    }
}

bool DataGridView::isExternalProfileHost() const {
    return d_->externalProfileHost;
}

void DataGridView::setExternalLongTextHost(bool external) {
    d_->externalLongTextHost = external;
    if (external && d_->drawerStack && d_->drawerStack->currentWidget() == d_->longTextDrawer) {
        d_->drawerStack->hide();
    }
}

bool DataGridView::isExternalLongTextHost() const {
    return d_->externalLongTextHost;
}

void DataGridView::setSortIndicator(const QString& colName, bool ascending) {
    if (colName.trimmed().isEmpty()) {
        clearSortIndicator();
        return;
    }
    d_->hasSortIndicator = true;
    d_->sortIndicatorCol = colName;
    d_->sortIndicatorAsc = ascending;
    d_->applySortIndicatorToHeaders();
}

void DataGridView::clearSortIndicator() {
    d_->hasSortIndicator = false;
    d_->sortIndicatorCol.clear();
    d_->sortIndicatorAsc = true;
    d_->applySortIndicatorToHeaders();
}

void DataGridView::inspectColumnProfile(const QString& columnName) {
    const std::string target = columnName.toStdString();
    const auto& cols = d_->model->columns();
    for (int i = 0; i < static_cast<int>(cols.size()); ++i) {
        if (cols[static_cast<size_t>(i)].name == target) {
            d_->openColumnProfile(i);
            return;
        }
    }
}

void DataGridView::setInlineDataBarsEnabled(bool enabled) {
    if (d_->inlineDataBars == enabled) return;
    d_->inlineDataBars = enabled;
    d_->model->setInlineDataBarsEnabled(enabled);
    d_->mainView->viewport()->update();
    d_->frozenView->viewport()->update();
}

bool DataGridView::isInlineDataBarsEnabled() const {
    return d_->inlineDataBars;
}

void DataGridView::setAutoStretchColumns(bool enabled) {
    if (d_->autoStretchColumns == enabled) return;
    d_->autoStretchColumns = enabled;
    if (enabled) {
        d_->userManuallyResized = false;
        d_->applyAutoStretchColumns();
    } else {
        const int colCount = static_cast<int>(d_->baseColWidths.size());
        d_->programmaticResize = true;
        for (int c = 0; c < colCount && c < d_->model->columnCount(); ++c) {
            if (d_->mainView->isColumnHidden(c)) continue;
            d_->mainView->setColumnWidth(c, d_->baseColWidths[static_cast<size_t>(c)]);
            if (c < d_->frozenCols) {
                d_->frozenView->setColumnWidth(c, d_->baseColWidths[static_cast<size_t>(c)]);
            }
        }
        d_->programmaticResize = false;
        d_->updateFrozenGeometry();
        d_->updateOverflowIndicator();
    }
}

bool DataGridView::isAutoStretchColumns() const {
    return d_->autoStretchColumns;
}

void DataGridView::setHoverHighlight(const QString& column, const QString& value, bool isNull) {
    d_->model->setHoverHighlight(column, value, isNull);
    d_->mainView->viewport()->update();
    if (d_->frozenView->isVisible()) {
        d_->frozenView->viewport()->update();
    }
}

void DataGridView::clearHoverHighlight() {
    d_->model->clearHoverHighlight();
    d_->mainView->viewport()->update();
    if (d_->frozenView->isVisible()) {
        d_->frozenView->viewport()->update();
    }
}

void DataGridView::setDrillEnabled(bool enabled, bool isHierarchyMode) {
    d_->drillEnabled = enabled;
    d_->isHierarchyMode = isHierarchyMode;
}

void DataGridView::showFindBar() {
    d_->findBar->show();
    d_->findEdit->setFocus();
    d_->findEdit->selectAll();
}

void DataGridView::copySelectionToClipboard() {
    auto* selModel = d_->mainView->selectionModel();
    if (!selModel) return;
    const QModelIndexList indexes = selModel->selectedIndexes();
    if (indexes.isEmpty()) return;

    int minRow = std::numeric_limits<int>::max();
    int maxRow = -1;
    int minCol = std::numeric_limits<int>::max();
    int maxCol = -1;

    std::unordered_set<uint64_t> selectedSet;
    selectedSet.reserve(static_cast<size_t>(indexes.size()));
    for (const QModelIndex& idx : indexes) {
        if (d_->mainView->isColumnHidden(idx.column())) continue;
        minRow = std::min(minRow, idx.row());
        maxRow = std::max(maxRow, idx.row());
        minCol = std::min(minCol, idx.column());
        maxCol = std::max(maxCol, idx.column());
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(idx.row())) << 32) |
            static_cast<uint32_t>(idx.column());
        selectedSet.insert(key);
    }
    if (selectedSet.empty()) return;

    QString tsv;
    const int rowSpan = std::min(maxRow - minRow + 1, 20000);
    for (int r = minRow; r < minRow + rowSpan; ++r) {
        if (r > minRow) tsv.append(QLatin1Char('\n'));
        bool firstCol = true;
        for (int c = minCol; c <= maxCol; ++c) {
            if (d_->mainView->isColumnHidden(c)) continue;
            if (!firstCol) tsv.append(QLatin1Char('\t'));
            firstCol = false;
            const uint64_t key =
                (static_cast<uint64_t>(static_cast<uint32_t>(r)) << 32) |
                static_cast<uint32_t>(c);
            if (!selectedSet.contains(key)) continue;
            const CellValue* cell = d_->model->cellAt(r, c);
            if (cell && !cell->is_null) {
                QString val = QString::fromUtf8(cell->text.data(),
                                                static_cast<qsizetype>(cell->text.size()));
                val.replace(QLatin1Char('\t'), QLatin1Char(' '));
                val.replace(QLatin1Char('\n'), QLatin1Char(' '));
                val.replace(QLatin1Char('\r'), QLatin1Char(' '));
                tsv.append(val);
            }
        }
    }

    if (auto* cb = QApplication::clipboard()) {
        cb->setText(tsv);
    }
}

void DataGridView::setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles) {
    d_->externalProfilesSet = true;
    d_->joinBriefThread();
    d_->storeBriefProfiles(profiles);
}

const std::vector<ColumnSchema>& DataGridView::columns() const {
    return d_->model->columns();
}

int64_t DataGridView::totalRowCount() const {
    return d_->model->totalRowCount();
}

} // namespace aurry::ui
