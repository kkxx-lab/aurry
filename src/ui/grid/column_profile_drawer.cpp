#include "ui/grid/column_profile_drawer.hpp"

#include "core/sql_utils.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <sstream>
#include <unordered_map>
#include <xlocale.h>

namespace aurry::ui {

namespace {

std::optional<double> parseDoubleC(std::string_view s) {
    if (s.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    std::string tmp(s);
    char* endPtr = nullptr;
    double v = strtod_l(tmp.c_str(), &endPtr, cLoc);
    if (endPtr == tmp.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString fmtStatNum(double v) {
    if (!std::isfinite(v)) return QStringLiteral("-");
    if (std::abs(v) >= 1e12 || (std::abs(v) > 0 && std::abs(v) < 1e-4)) {
        return QString::number(v, 'g', 6);
    }
    QString s = QString::number(v, 'f', 2);
    if (s.endsWith(QStringLiteral(".00"))) {
        s.chop(3);
    }
    return QString::fromStdString(format_number_grouped(s.toStdString(), true));
}

QString fmtIntGrouped(int64_t n) {
    return QString::fromStdString(format_number_grouped(std::to_string(n), true));
}

double quantileLinear(const std::vector<double>& sorted, double q) {
    if (sorted.empty()) return 0.0;
    const double idx = q * static_cast<double>(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = static_cast<size_t>(std::ceil(idx));
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

bool isBlankText(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return false;
    }
    return true;
}

// 内部 20 柱 QPainter 直方图控件
class HistogramCanvas : public QWidget {
public:
    explicit HistogramCanvas(std::vector<HistogramBin> bins, QWidget* parent = nullptr)
        : QWidget(parent), bins_(std::move(bins)) {
        setMinimumHeight(112);
        setMaximumHeight(124);
        setMouseTracking(true);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.bg_subtle);
        painter.drawRoundedRect(bounds, 8.0, 8.0);

        if (bins_.empty()) {
            painter.setFont(tm.uiFont(11));
            painter.setPen(p.text_muted);
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("暂无分布直方图数据"));
            return;
        }

        const QRectF plot = bounds.adjusted(10, 12, -10, -24);
        int64_t maxCnt = 1;
        for (const auto& b : bins_) maxCnt = std::max(maxCnt, b.count);

        // 水平参考线
        painter.setPen(QPen(p.border_hairline, 1.0, Qt::DashLine));
        painter.drawLine(QPointF(plot.left(), plot.top()), QPointF(plot.right(), plot.top()));
        painter.drawLine(QPointF(plot.left(), plot.center().y()),
                         QPointF(plot.right(), plot.center().y()));

        const int n = static_cast<int>(bins_.size());
        const double gap = (n > 12) ? 2.0 : 3.0;
        const double barW = std::max(2.0, (plot.width() - gap * std::max(0, n - 1)) / n);

        painter.setPen(Qt::NoPen);
        for (int i = 0; i < n; ++i) {
            const int64_t cnt = bins_[static_cast<size_t>(i)].count;
            const double ratio = static_cast<double>(cnt) / static_cast<double>(maxCnt);
            const double h = (cnt > 0) ? std::max(3.0, ratio * plot.height()) : 1.0;
            const double x = plot.left() + i * (barW + gap);
            const double y = plot.bottom() - h;

            painter.setBrush(i == hovered_ ? p.accent : p.sparkline_bar);
            painter.drawRoundedRect(QRectF(x, y, barW, h), 2.0, 2.0);
        }

        // 底轴首尾标签
        painter.setFont(tm.monoFont(10.0));
        painter.setPen(p.text_muted);
        const auto& first = bins_.front();
        const auto& last = bins_.back();
        const QString leftLbl = QString::fromStdString(first.min_val.empty() ? first.label : first.min_val);
        const QString rightLbl = QString::fromStdString(last.max_val.empty() ? last.label : last.max_val);
        const QFontMetrics fm(painter.font());
        const int halfW = static_cast<int>(plot.width() / 2.0) - 4;
        painter.drawText(QRectF(plot.left(), plot.bottom() + 4, halfW, 16),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         fm.elidedText(leftLbl, Qt::ElideRight, halfW));
        painter.drawText(QRectF(plot.center().x() + 4, plot.bottom() + 4, halfW, 16),
                         Qt::AlignRight | Qt::AlignVCenter,
                         fm.elidedText(rightLbl, Qt::ElideRight, halfW));
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (bins_.empty()) return;
        const QRectF plot = QRectF(rect()).adjusted(10, 12, -10, -24);
        int nextHover = -1;
        if (plot.contains(event->position())) {
            const double rel = (event->position().x() - plot.left()) / std::max(1.0, plot.width());
            nextHover = std::clamp(static_cast<int>(rel * static_cast<double>(bins_.size())),
                                   0, static_cast<int>(bins_.size()) - 1);
        }
        if (nextHover != hovered_) {
            hovered_ = nextHover;
            update();
            if (hovered_ >= 0) {
                const auto& b = bins_[static_cast<size_t>(hovered_)];
                const QString range = b.label.empty()
                                          ? QStringLiteral("%1 ~ %2")
                                                .arg(QString::fromStdString(b.min_val),
                                                     QString::fromStdString(b.max_val))
                                          : QString::fromStdString(b.label);
                QToolTip::showText(event->globalPosition().toPoint(),
                                   QStringLiteral("%1\n数量: %2").arg(range).arg(b.count), this);
            } else {
                QToolTip::hideText();
            }
        }
    }

    void leaveEvent(QEvent*) override {
        if (hovered_ != -1) {
            hovered_ = -1;
            update();
        }
        QToolTip::hideText();
    }

private:
    std::vector<HistogramBin> bins_;
    int hovered_ = -1;
};

// 可点击 Top-N 高频值条行控件
class TopValueBarRow : public QWidget {
public:
    TopValueBarRow(const TopValueEntry& entry,
                   std::function<void()> onInclude,
                   std::function<void()> onExclude,
                   QWidget* parent = nullptr)
        : QWidget(parent),
          entry_(entry),
          on_include_(std::move(onInclude)),
          on_exclude_(std::move(onExclude)) {
        setFixedHeight(26);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("左键点击: 按此值筛选 (=)\n点击右侧 ✕: 排除此值 (≠)"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF r = QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5);
        painter.setPen(hovered_ ? QPen(p.accent, 1.0) : Qt::NoPen);
        painter.setBrush(hovered_ ? p.bg_hover : p.bg_subtle);
        painter.drawRoundedRect(r, 5.0, 5.0);

        // 比例进度背景条
        const double ratio = std::clamp(entry_.ratio, 0.0, 1.0);
        const double barW = std::max(2.0, (r.width() - 26.0) * ratio);
        QColor fill = p.accent_subtle;
        fill.setAlpha(tm.mode() == ThemeMode::Dark ? 190 : 220);
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(r.left() + 1, r.top() + 1, barW, r.height() - 2), 3.0, 3.0);

        // 右侧排除按钮区域
        exclude_rect_ = QRectF(r.right() - 22.0, r.top() + 3.0, 18.0, r.height() - 6.0);
        if (hover_exclude_) {
            painter.setBrush(p.semantic_removed_bg);
            painter.drawRoundedRect(exclude_rect_, 3.0, 3.0);
        }
        painter.setPen(hover_exclude_ ? p.semantic_removed : p.text_muted);
        painter.setFont(tm.uiFont(11, true));
        painter.drawText(exclude_rect_, Qt::AlignCenter, QStringLiteral("≠"));

        // 数量与占比
        const QString statText =
            QStringLiteral("%1 (%2%)")
                .arg(entry_.count)
                .arg(QString::number(entry_.ratio * 100.0, 'f', 1));
        const QFont monoF = tm.monoFont(11.0);
        painter.setFont(monoF);
        const QFontMetrics monoFm(monoF);
        const int statW = monoFm.horizontalAdvance(statText) + 6;
        const QRectF statRect(exclude_rect_.left() - statW - 4.0, r.top(), statW, r.height());
        painter.setPen(p.text_secondary);
        painter.drawText(statRect, Qt::AlignRight | Qt::AlignVCenter, statText);

        // 值标签（NULL 或普通文本）
        const QRectF labelRect(r.left() + 7.0, r.top(),
                               std::max(10.0, statRect.left() - r.left() - 12.0), r.height());
        if (entry_.is_null) {
            painter.setFont(tm.monoFont(10.0));
            painter.setPen(p.text_muted);
            painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("NULL"));
        } else {
            const QFont uiF = tm.uiFont(12);
            painter.setFont(uiF);
            painter.setPen(p.text_primary);
            const QFontMetrics uiFm(uiF);
            const QString raw = QString::fromStdString(entry_.value_text);
            painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter,
                             uiFm.elidedText(raw, Qt::ElideRight, static_cast<int>(labelRect.width())));
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const bool nextEx = exclude_rect_.contains(event->position());
        if (!hovered_ || nextEx != hover_exclude_) {
            hovered_ = true;
            hover_exclude_ = nextEx;
            update();
        }
    }

    void leaveEvent(QEvent*) override {
        hovered_ = false;
        hover_exclude_ = false;
        update();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::RightButton) {
            if (on_exclude_) on_exclude_();
            return;
        }
        if (event->button() == Qt::LeftButton) {
            if (exclude_rect_.contains(event->position())) {
                if (on_exclude_) on_exclude_();
            } else {
                if (on_include_) on_include_();
            }
        }
    }

private:
    TopValueEntry entry_;
    std::function<void()> on_include_;
    std::function<void()> on_exclude_;
    QRectF exclude_rect_;
    bool hovered_ = false;
    bool hover_exclude_ = false;
};

} // namespace

// ============================================================================
// ColumnProfileDrawer
// ============================================================================

ColumnProfileDrawer::ColumnProfileDrawer(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(300);
    setMaximumWidth(380);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 顶部标题栏
    auto* headerFrame = new QFrame(this);
    headerFrame->setObjectName(QStringLiteral("drawerHeader"));
    auto* headerLayout = new QHBoxLayout(headerFrame);
    headerLayout->setContentsMargins(12, 10, 8, 10);
    headerLayout->setSpacing(8);

    auto* titleCol = new QVBoxLayout();
    titleCol->setContentsMargins(0, 0, 0, 0);
    titleCol->setSpacing(2);

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);

    title_label_ = new QLabel(QStringLiteral("列详细画像"), headerFrame);
    title_label_->setFont(ThemeManager::instance().uiFont(14, true));
    titleRow->addWidget(title_label_);

    type_badge_ = new QLabel(headerFrame);
    type_badge_->setFont(ThemeManager::instance().monoFont(10.5, true));
    type_badge_->setObjectName(QStringLiteral("drawerTypeBadge"));
    titleRow->addWidget(type_badge_);
    titleRow->addStretch(1);

    titleCol->addLayout(titleRow);

    status_label_ = new QLabel(QStringLiteral("点击表头迷你分布图查看统计详情"), headerFrame);
    status_label_->setProperty("muted", true);
    titleCol->addWidget(status_label_);

    headerLayout->addLayout(titleCol, 1);

    auto* closeBtn = new QPushButton(headerFrame);
    closeBtn->setProperty("variant", QStringLiteral("ghost"));
    closeBtn->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_secondary, 14));
    closeBtn->setIconSize(QSize(14, 14));
    closeBtn->setFixedSize(26, 26);
    closeBtn->setToolTip(QStringLiteral("关闭列画像抽屉"));
    connect(closeBtn, &QPushButton::clicked, this, &ColumnProfileDrawer::closeRequested);
    headerLayout->addWidget(closeBtn, 0, Qt::AlignTop);

    rootLayout->addWidget(headerFrame);

    // 可滚动内容体
    scroll_area_ = new QScrollArea(this);
    scroll_area_->setWidgetResizable(true);
    scroll_area_->setFrameShape(QFrame::NoFrame);
    scroll_area_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    content_widget_ = new QWidget(scroll_area_);
    content_layout_ = new QVBoxLayout(content_widget_);
    content_layout_->setContentsMargins(12, 10, 12, 14);
    content_layout_->setSpacing(12);
    content_layout_->addStretch(1);

    scroll_area_->setWidget(content_widget_);
    rootLayout->addWidget(scroll_area_, 1);

    applyThemeStyles();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyThemeStyles();
        if (has_profile_) {
            rebuildUi();
        }
    });
}

void ColumnProfileDrawer::applyThemeStyles() {
    const auto& p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "ColumnProfileDrawer { background-color: %1; border-left: 1px solid %2; }"
                      "#drawerHeader { background-color: %3; border-bottom: 1px solid %2; }"
                      "#drawerTypeBadge { background-color: %4; color: %5; border-radius: 4px; "
                      "padding: 1px 6px; }")
                      .arg(p.bg_canvas.name(), p.border_hairline.name(), p.bg_surface.name(),
                           p.accent_subtle.name(), p.accent.name()));
}

void ColumnProfileDrawer::clearContentLayout() {
    while (QLayoutItem* item = content_layout_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }
}

void ColumnProfileDrawer::showLoading(const QString& columnName, const QString& typeLabel) {
    current_column_ = columnName;
    current_type_ = typeLabel;
    has_profile_ = false;
    title_label_->setText(columnName);
    type_badge_->setText(typeLabel);
    type_badge_->setVisible(!typeLabel.isEmpty());
    status_label_->setText(QStringLiteral("正在计算完整列画像…"));

    clearContentLayout();
    auto* msg = new QLabel(QStringLiteral("正在聚合统计空值、分位数与高频值分布…"), content_widget_);
    msg->setWordWrap(true);
    msg->setProperty("secondary", true);
    content_layout_->addWidget(msg);
    content_layout_->addStretch(1);
}

void ColumnProfileDrawer::showError(const QString& columnName, const QString& errorMessage) {
    current_column_ = columnName;
    has_profile_ = false;
    title_label_->setText(columnName);
    status_label_->setText(QStringLiteral("画像计算失败"));

    clearContentLayout();
    auto* errLbl = new QLabel(errorMessage, content_widget_);
    errLbl->setWordWrap(true);
    errLbl->setStyleSheet(QStringLiteral("color: %1;")
                              .arg(ThemeManager::instance().palette().semantic_removed.name()));
    content_layout_->addWidget(errLbl);
    content_layout_->addStretch(1);
}

void ColumnProfileDrawer::setProfile(const ColumnFullProfile& profile) {
    profile_ = profile;
    has_profile_ = true;
    current_column_ = QString::fromStdString(profile.column_name);
    const auto catSv = category_label_zh(profile.category);
    current_type_ = profile.duckdb_type.empty()
                        ? QString::fromUtf8(catSv.data(), static_cast<qsizetype>(catSv.size()))
                        : QString::fromStdString(profile.duckdb_type);
    rebuildUi();
}

void ColumnProfileDrawer::rebuildUi() {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();

    title_label_->setText(current_column_);
    type_badge_->setText(current_type_);
    type_badge_->setVisible(!current_type_.isEmpty());

    const double nullPct =
        profile_.total_count > 0
            ? (100.0 * static_cast<double>(profile_.null_count) /
               static_cast<double>(profile_.total_count))
            : 0.0;
    const double distinctPct =
        profile_.non_null_count > 0
            ? (100.0 * static_cast<double>(profile_.distinct_count) /
               static_cast<double>(profile_.non_null_count))
            : 0.0;
    status_label_->setText(QStringLiteral("空值率 %1% · 唯一度 %2%")
                               .arg(QString::number(nullPct, 'f', 1),
                                    QString::number(distinctPct, 'f', 1)));

    clearContentLayout();

    // 1. KPI 概览卡片网格
    auto makeSectionTitle = [&](const QString& text) {
        auto* lbl = new QLabel(text, content_widget_);
        lbl->setFont(tm.uiFont(12, true));
        lbl->setStyleSheet(QStringLiteral("color: %1;").arg(p.text_secondary.name()));
        return lbl;
    };

    content_layout_->addWidget(makeSectionTitle(QStringLiteral("基础质量概览")));

    auto* kpiWrap = new QWidget(content_widget_);
    auto* kpiGrid = new QGridLayout(kpiWrap);
    kpiGrid->setContentsMargins(0, 0, 0, 0);
    kpiGrid->setSpacing(6);

    auto addKpiCard = [&](int row, int col, const QString& label, const QString& val,
                          const QColor& accentColor = QColor()) {
        auto* card = new QFrame(kpiWrap);
        card->setStyleSheet(QStringLiteral(
                                "QFrame { background-color: %1; border: none; border-radius: 8px; }")
                                .arg(p.bg_subtle.name()));
        auto* lay = new QVBoxLayout(card);
        lay->setContentsMargins(10, 8, 10, 8);
        lay->setSpacing(3);

        auto* l = new QLabel(label, card);
        l->setFont(tm.uiFont(11));
        l->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_muted.name()));

        auto* v = new QLabel(val, card);
        v->setFont(tm.monoFont(13.0, true));
        v->setStyleSheet(
            QStringLiteral("color: %1; border: none;")
                .arg((accentColor.isValid() ? accentColor : p.text_primary).name()));

        lay->addWidget(l);
        lay->addWidget(v);
        kpiGrid->addWidget(card, row, col);
    };

    addKpiCard(0, 0, QStringLiteral("总行数"), fmtIntGrouped(profile_.total_count));
    addKpiCard(0, 1, QStringLiteral("非空值"), fmtIntGrouped(profile_.non_null_count));
    addKpiCard(1, 0, QStringLiteral("空值 (NULL)"),
               QStringLiteral("%1 (%2%)")
                   .arg(fmtIntGrouped(profile_.null_count), QString::number(nullPct, 'f', 1)),
               profile_.null_count > 0 ? p.semantic_changed : QColor());
    addKpiCard(1, 1, QStringLiteral("唯一值"), fmtIntGrouped(profile_.distinct_count));
    addKpiCard(2, 0, QStringLiteral("空白串"), fmtIntGrouped(profile_.blank_count));
    addKpiCard(2, 1, QStringLiteral("零值"), fmtIntGrouped(profile_.zero_count));
    addKpiCard(3, 0, QStringLiteral("负值"), fmtIntGrouped(profile_.negative_count),
               profile_.negative_count > 0 ? p.semantic_removed : QColor());
    addKpiCard(3, 1, QStringLiteral("唯一度"),
               QStringLiteral("%1%").arg(QString::number(distinctPct, 'f', 1)));

    content_layout_->addWidget(kpiWrap);

    // 2. 分位数与统计条
    const bool hasStats = !profile_.min_text.empty() || !profile_.max_text.empty() ||
                          profile_.mean.has_value() || profile_.median.has_value();
    if (hasStats) {
        content_layout_->addWidget(makeSectionTitle(QStringLiteral("分位数与极值统计")));
        auto* statsFrame = new QFrame(content_widget_);
        statsFrame->setStyleSheet(QStringLiteral(
                                      "QFrame { background-color: %1; border: none; "
                                      "border-radius: 8px; }")
                                      .arg(p.bg_subtle.name()));
        auto* statsGrid = new QGridLayout(statsFrame);
        statsGrid->setContentsMargins(12, 10, 12, 10);
        statsGrid->setHorizontalSpacing(12);
        statsGrid->setVerticalSpacing(5);

        int sRow = 0;
        auto addStatRow = [&](const QString& k, const QString& v) {
            auto* kl = new QLabel(k, statsFrame);
            kl->setFont(tm.uiFont(11));
            kl->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_secondary.name()));
            auto* vl = new QLabel(v, statsFrame);
            vl->setFont(tm.monoFont(11.5));
            vl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            vl->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_primary.name()));
            vl->setTextInteractionFlags(Qt::TextSelectableByMouse);
            statsGrid->addWidget(kl, sRow, 0);
            statsGrid->addWidget(vl, sRow, 1);
            ++sRow;
        };

        if (!profile_.min_text.empty()) {
            addStatRow(QStringLiteral("最小值"), QString::fromStdString(profile_.min_text));
        }
        if (profile_.p05.has_value()) addStatRow(QStringLiteral("P5"), fmtStatNum(*profile_.p05));
        if (profile_.p25.has_value()) addStatRow(QStringLiteral("P25"), fmtStatNum(*profile_.p25));
        if (profile_.median.has_value()) {
            addStatRow(QStringLiteral("中位数 (P50)"), fmtStatNum(*profile_.median));
        }
        if (profile_.mean.has_value()) addStatRow(QStringLiteral("均值"), fmtStatNum(*profile_.mean));
        if (profile_.p75.has_value()) addStatRow(QStringLiteral("P75"), fmtStatNum(*profile_.p75));
        if (profile_.p95.has_value()) addStatRow(QStringLiteral("P95"), fmtStatNum(*profile_.p95));
        if (!profile_.max_text.empty()) {
            addStatRow(QStringLiteral("最大值"), QString::fromStdString(profile_.max_text));
        }
        if (profile_.stddev.has_value()) {
            addStatRow(QStringLiteral("标准差"), fmtStatNum(*profile_.stddev));
        }

        content_layout_->addWidget(statsFrame);
    }

    // 3. 20 柱分布直方图
    if (!profile_.histogram.empty()) {
        content_layout_->addWidget(makeSectionTitle(QStringLiteral("值分布直方图")));
        content_layout_->addWidget(new HistogramCanvas(profile_.histogram, content_widget_));
    }

    // 4. 可点击 Top-20 高频值列表
    if (!profile_.top_values.empty()) {
        auto* topHeader = new QHBoxLayout();
        topHeader->setContentsMargins(0, 0, 0, 0);
        topHeader->addWidget(
            makeSectionTitle(QStringLiteral("高频值 (Top %1)").arg(profile_.top_values.size())));
        auto* hint = new QLabel(QStringLiteral("点击筛选 · ≠排除"), content_widget_);
        hint->setProperty("muted", true);
        hint->setFont(tm.uiFont(10));
        topHeader->addStretch(1);
        topHeader->addWidget(hint);
        content_layout_->addLayout(topHeader);

        const QString colName = current_column_;
        for (const auto& entry : profile_.top_values) {
            auto* rowWidget = new TopValueBarRow(
                entry,
                [this, colName, entry]() {
                    if (entry.is_null) {
                        emit quickFilterRequested(colName, FilterOp::IsNull, {});
                    } else {
                        emit quickFilterRequested(colName, FilterOp::Eq,
                                                  {QString::fromStdString(entry.value_text)});
                    }
                },
                [this, colName, entry]() {
                    if (entry.is_null) {
                        emit quickFilterRequested(colName, FilterOp::IsNotNull, {});
                    } else {
                        emit quickFilterRequested(colName, FilterOp::Neq,
                                                  {QString::fromStdString(entry.value_text)});
                    }
                },
                content_widget_);
            content_layout_->addWidget(rowWidget);
        }
    }

    content_layout_->addStretch(1);
}

// ============================================================================
// 本地轻量列画像计算（供静态结果集离线预览）
// ============================================================================

ColumnBriefProfile ColumnProfileDrawer::computeLocalBriefProfile(
    const ColumnSchema& schema,
    const std::vector<std::vector<CellValue>>& rows,
    int colIdx) {
    ColumnFullProfile full = computeLocalFullProfile(schema, rows, colIdx, 6);
    ColumnBriefProfile brief;
    brief.column_name = full.column_name;
    brief.category = full.category;
    brief.total_count = full.total_count;
    brief.null_count = full.null_count;
    brief.distinct_count = full.distinct_count;

    if (!full.histogram.empty()) {
        const size_t n = std::min<size_t>(full.histogram.size(), 16);
        brief.bins.assign(full.histogram.begin(), full.histogram.begin() + static_cast<ptrdiff_t>(n));
    } else {
        for (const auto& tv : full.top_values) {
            if (tv.is_null) continue;
            HistogramBin b;
            b.label = tv.value_text;
            b.count = tv.count;
            brief.bins.push_back(std::move(b));
            if (brief.bins.size() >= 6) break;
        }
    }
    return brief;
}

ColumnFullProfile ColumnProfileDrawer::computeLocalFullProfile(
    const ColumnSchema& schema,
    const std::vector<std::vector<CellValue>>& rows,
    int colIdx,
    int topN) {
    ColumnFullProfile prof;
    prof.column_name = schema.name;
    prof.duckdb_type = schema.duckdb_type;
    prof.category = schema.category;
    prof.total_count = static_cast<int64_t>(rows.size());

    std::unordered_map<std::string, int64_t> freq;
    std::vector<double> nums;
    const bool treatNumeric = is_numeric_category(schema.category) && !schema.is_code_like;
    if (treatNumeric) nums.reserve(rows.size());

    bool hasMinMaxStr = false;
    std::string minStr, maxStr;

    for (const auto& row : rows) {
        if (colIdx < 0 || static_cast<size_t>(colIdx) >= row.size()) {
            ++prof.null_count;
            continue;
        }
        const auto& cell = row[static_cast<size_t>(colIdx)];
        if (cell.is_null) {
            ++prof.null_count;
            continue;
        }
        ++prof.non_null_count;
        ++freq[cell.text];

        if (isBlankText(cell.text)) {
            ++prof.blank_count;
        }

        if (treatNumeric) {
            std::optional<double> v = cell.numeric_hint;
            if (!v.has_value()) v = parseDoubleC(cell.text);
            if (v.has_value()) {
                nums.push_back(*v);
                if (*v == 0.0) ++prof.zero_count;
                if (*v < 0.0) ++prof.negative_count;
            }
        } else {
            if (!hasMinMaxStr) {
                minStr = maxStr = cell.text;
                hasMinMaxStr = true;
            } else {
                if (cell.text < minStr) minStr = cell.text;
                if (cell.text > maxStr) maxStr = cell.text;
            }
        }
    }

    prof.distinct_count = static_cast<int64_t>(freq.size());

    if (treatNumeric && !nums.empty()) {
        std::sort(nums.begin(), nums.end());
        double sum = 0.0;
        for (double v : nums) sum += v;
        const double mean = sum / static_cast<double>(nums.size());
        double varSum = 0.0;
        for (double v : nums) {
            const double d = v - mean;
            varSum += d * d;
        }
        const double stddev = std::sqrt(varSum / static_cast<double>(nums.size()));

        prof.min_text = fmtStatNum(nums.front()).toStdString();
        prof.max_text = fmtStatNum(nums.back()).toStdString();
        prof.mean = mean;
        prof.stddev = stddev;
        prof.p05 = quantileLinear(nums, 0.05);
        prof.p25 = quantileLinear(nums, 0.25);
        prof.median = quantileLinear(nums, 0.50);
        prof.p75 = quantileLinear(nums, 0.75);
        prof.p95 = quantileLinear(nums, 0.95);

        // 16~20 柱等宽直方图
        constexpr int kBins = 16;
        const double lo = nums.front();
        const double hi = nums.back();
        if (hi > lo) {
            prof.histogram.resize(kBins);
            const double step = (hi - lo) / static_cast<double>(kBins);
            for (int i = 0; i < kBins; ++i) {
                const double bMin = lo + i * step;
                const double bMax = (i == kBins - 1) ? hi : (lo + (i + 1) * step);
                prof.histogram[static_cast<size_t>(i)].min_val = fmtStatNum(bMin).toStdString();
                prof.histogram[static_cast<size_t>(i)].max_val = fmtStatNum(bMax).toStdString();
            }
            for (double v : nums) {
                int idx = static_cast<int>((v - lo) / step);
                idx = std::clamp(idx, 0, kBins - 1);
                ++prof.histogram[static_cast<size_t>(idx)].count;
            }
        } else {
            HistogramBin single;
            single.label = prof.min_text;
            single.min_val = prof.min_text;
            single.max_val = prof.max_text;
            single.count = static_cast<int64_t>(nums.size());
            prof.histogram.push_back(std::move(single));
        }
    } else if (hasMinMaxStr) {
        prof.min_text = minStr;
        prof.max_text = maxStr;
    }

    // Top-N 高频值
    std::vector<std::pair<std::string, int64_t>> sortedFreq(freq.begin(), freq.end());
    std::sort(sortedFreq.begin(), sortedFreq.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });

    const double denom = static_cast<double>(std::max<int64_t>(1, prof.total_count));
    const int limit = std::min<int>(topN, static_cast<int>(sortedFreq.size()));
    for (int i = 0; i < limit; ++i) {
        TopValueEntry tv;
        tv.value_text = sortedFreq[static_cast<size_t>(i)].first;
        tv.is_null = false;
        tv.count = sortedFreq[static_cast<size_t>(i)].second;
        tv.ratio = static_cast<double>(tv.count) / denom;
        prof.top_values.push_back(std::move(tv));
    }
    if (prof.null_count > 0 && static_cast<int>(prof.top_values.size()) < topN) {
        TopValueEntry nullEntry;
        nullEntry.is_null = true;
        nullEntry.count = prof.null_count;
        nullEntry.ratio = static_cast<double>(prof.null_count) / denom;
        prof.top_values.push_back(std::move(nullEntry));
        std::sort(prof.top_values.begin(), prof.top_values.end(),
                  [](const auto& a, const auto& b) { return a.count > b.count; });
    }

    if (prof.histogram.empty() && !prof.top_values.empty()) {
        for (const auto& tv : prof.top_values) {
            if (tv.is_null) continue;
            HistogramBin b;
            b.label = tv.value_text;
            b.count = tv.count;
            prof.histogram.push_back(std::move(b));
            if (prof.histogram.size() >= 12) break;
        }
    }

    return prof;
}

} // namespace aurry::ui
