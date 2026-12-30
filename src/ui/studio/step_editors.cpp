#include "ui/studio/step_editors.hpp"

#include "core/sql_utils.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/common/ui_channel_scope.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <set>
#include <utility>

namespace aurry::ui {

namespace {

QString buildStepEditorQss() {
    const auto& p = ThemeManager::instance().palette();
    QString qss = QStringLiteral(R"(
QWidget#aurryStepEditor { background: transparent; }
QWidget#stepBody { background: transparent; }
QWidget#stepModeStrip { background: transparent; border-bottom: 1px solid %BORDER_HAIRLINE%; }
QWidget#stepInlineNameBar { background: transparent; border-bottom: 1px solid %BORDER_HAIRLINE%; }
QWidget#stepSubPageBar { background: %BG_SUBTLE%; border-bottom: 1px solid %BORDER_HAIRLINE%; }
QFrame[stepPane="true"] {
    background: %BG_SUBTLE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
}
QFrame[stepPane="flush"] {
    background: transparent; border: none; border-radius: 0px;
}
QFrame[stepHairline="true"] {
    background: %BORDER_HAIRLINE%; border: none;
}
QListWidget[stepList="true"] {
    background: %BG_SURFACE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
    padding: 3px; outline: none;
}
QTableWidget[stepTable="true"] {
    background: %BG_SURFACE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
    gridline-color: %GRID_LINE%;
}
QTableWidget[stepTable="true"] QHeaderView::section {
    background: %BG_SUBTLE%; color: %TEXT_SECONDARY%;
    border: none; border-bottom: 1px solid %BORDER_HAIRLINE%; border-right: 1px solid %GRID_LINE%;
    padding: 4px 8px; font-size: 12px; font-weight: 600;
}
QFrame#filterCondRow {
    background: %BG_SURFACE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
}
QFrame#filterCondRow[drawerMode="true"] {
    background: transparent; border: none; border-bottom: 1px solid %BORDER_HAIRLINE%; border-radius: 0px;
}
QFrame#filterSummaryStrip, QFrame#winClausePreview {
    background: %BG_RECESSED%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
}
QPushButton[chip="true"] {
    background: transparent; color: %TEXT_MUTED%;
    border: 1px solid transparent; border-radius: 6px;
    min-height: 0px; padding: 2px 8px; font-size: 12px; font-weight: 500;
}
QPushButton[chip="true"]:hover {
    background: %BG_HOVER%; color: %TEXT_PRIMARY%;
}
QPushButton[chip="true"]:checked {
    background: %BG_ELEVATED%; color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_CONTROL%; font-weight: 600;
}
QPushButton[dangerChip="true"]:checked {
    background: %SEMANTIC_REMOVED_BG%; color: %SEMANTIC_REMOVED%;
    border: 1px solid transparent; font-weight: 600;
}
QLineEdit#stepHeaderNameEdit {
    background: %BG_SUBTLE%; color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_HAIRLINE%; border-radius: 7px;
    padding: 2px 8px; font-size: 12px; font-weight: 500; min-height: 20px;
}
QLineEdit#stepHeaderNameEdit:hover {
    border-color: %BORDER_CONTROL%;
}
QLineEdit#stepHeaderNameEdit:focus {
    background: %BG_SURFACE%; border-color: %ACCENT%;
}
QScrollArea[stepScroll="true"] {
    background: transparent; border: none;
}
QScrollArea[stepScroll="true"] > QWidget > QWidget {
    background: transparent;
}
)");
    qss.replace(QStringLiteral("%BG_SUBTLE%"), p.bg_subtle.name());
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BG_RECESSED%"), p.bg_recessed.name());
    qss.replace(QStringLiteral("%BG_ELEVATED%"), p.bg_elevated.name());
    qss.replace(QStringLiteral("%BG_HOVER%"), p.bg_hover.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%BORDER_CONTROL%"), p.border_control.name());
    qss.replace(QStringLiteral("%GRID_LINE%"), p.grid_line.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%TEXT_SECONDARY%"), p.text_secondary.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    qss.replace(QStringLiteral("%SEMANTIC_REMOVED%"), p.semantic_removed.name());
    qss.replace(QStringLiteral("%SEMANTIC_REMOVED_BG%"), p.semantic_removed_bg.name());
    qss.replace(QStringLiteral("%ACCENT%"), p.accent.name());
    return qss;
}

QLabel* makeSectionCaption(const QString& text, QWidget* parent) {
    auto* lbl = new QLabel(text, parent);
    lbl->setFont(ThemeManager::instance().captionFont(12, true));
    lbl->setProperty("secondary", true);
    return lbl;
}

QFrame* makeHairlineDivider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setProperty("stepHairline", true);
    line->setFixedHeight(1);
    return line;
}

QLineEdit* makeCompactStepNameEdit(const QString& initial, QWidget* parent) {
    auto* edit = new QLineEdit(initial, parent);
    edit->setObjectName(QStringLiteral("stepHeaderNameEdit"));
    edit->setPlaceholderText(QStringLiteral("步骤名称"));
    edit->setFixedHeight(26);
    edit->setFocusPolicy(Qt::ClickFocus);
    return edit;
}

// Quiet hairline-separated inline step name bar (used in SideDrawer mode; ClickFocus only!)
QWidget* makeInlineNameBar(QLineEdit*& outEdit, const QString& initial, QWidget* parent) {
    auto* bar = new QWidget(parent);
    bar->setObjectName(QStringLiteral("stepInlineNameBar"));
    bar->setFixedHeight(36);
    auto* lay = new QHBoxLayout(bar);
    lay->setContentsMargins(16, 4, 16, 4);
    lay->setSpacing(8);

    auto* lbl = new QLabel(QStringLiteral("步骤名称"), bar);
    lbl->setProperty("muted", true);
    lbl->setFont(ThemeManager::instance().captionFont(12));

    outEdit = makeCompactStepNameEdit(initial, bar);
    outEdit->setMinimumWidth(140);

    lay->addWidget(lbl, 0, Qt::AlignVCenter);
    lay->addWidget(outEdit, 1, Qt::AlignVCenter);
    return bar;
}

// Responsive mode tab strip:
// - FloatingSheet: [AurryTabBar] --- [步骤名] [QLineEdit 164px] on one 36px strip
// - SideDrawer: full-width 36px [AurryTabBar] stacked over compact 36px [步骤名称 QLineEdit]
struct ResponsiveModeHeader {
    QWidget* container = nullptr;
    AurryTabBar* tabBar = nullptr;
    QWidget* inlineNameBar = nullptr;
    QLineEdit* sheetNameEdit = nullptr;
    QLineEdit* drawerNameEdit = nullptr;
    QLabel* sheetNameLabel = nullptr;
    std::vector<AurryTabBar::TabItem> fullTabs;
    std::vector<AurryTabBar::TabItem> compactTabs;

    void applyMode(EditorLayoutMode mode) {
        const bool isDrawer = (mode == EditorLayoutMode::SideDrawer);
        const int cur = tabBar ? tabBar->currentIndex() : 0;
        if (tabBar) {
            tabBar->setTabs(isDrawer ? compactTabs : fullTabs);
            tabBar->setCurrentIndex(cur, false);
        }
        if (sheetNameLabel) sheetNameLabel->setVisible(!isDrawer);
        if (sheetNameEdit) sheetNameEdit->setVisible(!isDrawer);
        if (inlineNameBar) inlineNameBar->setVisible(isDrawer);
    }

    QString labelText() const {
        if (drawerNameEdit && inlineNameBar && inlineNameBar->isVisible()) {
            return drawerNameEdit->text();
        }
        return sheetNameEdit ? sheetNameEdit->text() : QString();
    }

    void setLabelText(const QString& text) {
        if (sheetNameEdit) {
            const QSignalBlocker b(sheetNameEdit);
            sheetNameEdit->setText(text);
        }
        if (drawerNameEdit) {
            const QSignalBlocker b(drawerNameEdit);
            drawerNameEdit->setText(text);
        }
    }
};

ResponsiveModeHeader makeResponsiveModeHeader(const std::vector<AurryTabBar::TabItem>& fullTabs,
                                              const std::vector<AurryTabBar::TabItem>& compactTabs,
                                              const QString& initialName,
                                              EditorLayoutMode initialMode,
                                              std::function<void(const QString&)> onLabelEdited,
                                              QWidget* parent) {
    ResponsiveModeHeader h;
    h.fullTabs = fullTabs;
    h.compactTabs = compactTabs;

    h.container = new QWidget(parent);
    auto* outer = new QVBoxLayout(h.container);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* strip = new QWidget(h.container);
    strip->setObjectName(QStringLiteral("stepModeStrip"));
    strip->setFixedHeight(36);
    auto* lay = new QHBoxLayout(strip);
    lay->setContentsMargins(10, 0, 14, 0);
    lay->setSpacing(8);

    h.tabBar = new AurryTabBar(AurryTabBar::Variant::Underline, strip);
    h.tabBar->setFixedHeight(36);

    h.sheetNameLabel = new QLabel(QStringLiteral("步骤名"), strip);
    h.sheetNameLabel->setProperty("muted", true);
    h.sheetNameLabel->setFont(ThemeManager::instance().captionFont(12));

    h.sheetNameEdit = makeCompactStepNameEdit(initialName, strip);
    h.sheetNameEdit->setFixedWidth(164);

    lay->addWidget(h.tabBar, 1);
    lay->addWidget(h.sheetNameLabel, 0, Qt::AlignVCenter);
    lay->addWidget(h.sheetNameEdit, 0, Qt::AlignVCenter);
    outer->addWidget(strip);

    h.inlineNameBar = makeInlineNameBar(h.drawerNameEdit, initialName, h.container);
    outer->addWidget(h.inlineNameBar);

    QObject::connect(h.sheetNameEdit, &QLineEdit::textChanged, h.container,
                     [drawer = h.drawerNameEdit, onLabelEdited](const QString& txt) {
                         if (drawer && drawer->text() != txt) {
                             const QSignalBlocker b(drawer);
                             drawer->setText(txt);
                         }
                         if (onLabelEdited) onLabelEdited(txt);
                     });
    QObject::connect(h.drawerNameEdit, &QLineEdit::textChanged, h.container,
                     [sheet = h.sheetNameEdit, onLabelEdited](const QString& txt) {
                         if (sheet && sheet->text() != txt) {
                             const QSignalBlocker b(sheet);
                             sheet->setText(txt);
                         }
                         if (onLabelEdited) onLabelEdited(txt);
                     });

    h.applyMode(initialMode);
    return h;
}

QScrollArea* makeStepScrollArea(QWidget* parent) {
    auto* scroll = new QScrollArea(parent);
    scroll->setProperty("stepScroll", true);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    return scroll;
}

void styleStepList(QListWidget* list) {
    list->setProperty("stepList", true);
    list->setAlternatingRowColors(false);
}

void styleStepTable(QTableWidget* table) {
    table->setProperty("stepTable", true);
    table->setAlternatingRowColors(false);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultSectionSize(32);
    table->horizontalHeader()->setHighlightSections(false);
}

std::vector<std::string> checkedItemsFromList(const QListWidget* list) {
    std::vector<std::string> out;
    if (!list) return out;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->checkState() == Qt::Checked) {
            out.push_back(studio::toStd(list->item(i)->text()));
        }
    }
    return out;
}

void populateCheckableColumnList(QListWidget* list,
                                 const std::vector<ColumnSchema>& cols,
                                 const std::vector<std::string>& checked) {
    const QSignalBlocker block(list);
    list->clear();
    std::set<std::string> set(checked.begin(), checked.end());
    for (const auto& c : cols) {
        auto* it = new QListWidgetItem(studio::toQ(c.name), list);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(set.contains(c.name) ? Qt::Checked : Qt::Unchecked);
    }
}

QComboBox* makeColumnCombo(const std::vector<ColumnSchema>& cols, const QString& selected,
                           QWidget* parent) {
    auto* cb = new QComboBox(parent);
    cb->setEditable(true);
    cb->setFixedHeight(28);
    for (const auto& c : cols) {
        cb->addItem(studio::toQ(c.name));
    }
    if (!selected.isEmpty()) {
        cb->setCurrentText(selected);
    }
    return cb;
}

QStringList parsePastedListValues(const QString& raw) {
    QStringList result;
    const QStringList lines = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        if (line.contains(QLatin1Char('\t'))) {
            for (const QString& part : line.split(QLatin1Char('\t'), Qt::SkipEmptyParts)) {
                QString t = part.trimmed();
                if (!t.isEmpty()) result.append(t);
            }
        } else if (lines.size() == 1 && line.contains(QLatin1Char(','))) {
            for (const QString& part : line.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                QString t = part.trimmed();
                if (!t.isEmpty()) result.append(t);
            }
        } else {
            QString t = line.trimmed();
            if (!t.isEmpty()) result.append(t);
        }
    }
    return result;
}

void addSortRowToTable(QTableWidget* table, const std::vector<ColumnSchema>& cols,
                       const SortSpec& s, std::function<void()> onChanged = {}) {
    int r = table->rowCount();
    table->insertRow(r);
    auto* colCb = makeColumnCombo(cols, studio::toQ(s.column), table);
    table->setCellWidget(r, 0, colCb);

    auto* dirCb = new QComboBox(table);
    dirCb->setFixedHeight(28);
    dirCb->addItem(QStringLiteral("升序 ASC"), true);
    dirCb->addItem(QStringLiteral("降序 DESC"), false);
    dirCb->setCurrentIndex(s.ascending ? 0 : 1);
    table->setCellWidget(r, 1, dirCb);

    auto* nullCb = new QComboBox(table);
    nullCb->setFixedHeight(28);
    nullCb->addItem(QStringLiteral("NULL 排后"), false);
    nullCb->addItem(QStringLiteral("NULL 排前"), true);
    nullCb->setCurrentIndex(s.nulls_first ? 1 : 0);
    table->setCellWidget(r, 2, nullCb);

    if (onChanged) {
        QObject::connect(colCb, &QComboBox::currentTextChanged, table,
                         [onChanged](const QString&) { onChanged(); });
        QObject::connect(dirCb, &QComboBox::currentIndexChanged, table,
                         [onChanged](int) { onChanged(); });
        QObject::connect(nullCb, &QComboBox::currentIndexChanged, table,
                         [onChanged](int) { onChanged(); });
    }
}

std::vector<SortSpec> readSortRowsFromTable(const QTableWidget* table) {
    std::vector<SortSpec> out;
    for (int r = 0; r < table->rowCount(); ++r) {
        auto* colCb = qobject_cast<QComboBox*>(table->cellWidget(r, 0));
        auto* dirCb = qobject_cast<QComboBox*>(table->cellWidget(r, 1));
        auto* nullCb = qobject_cast<QComboBox*>(table->cellWidget(r, 2));
        if (!colCb) continue;
        QString col = colCb->currentText().trimmed();
        if (col.isEmpty()) continue;
        SortSpec sp;
        sp.column = studio::toStd(col);
        sp.ascending = dirCb ? dirCb->currentData().toBool() : true;
        sp.nulls_first = nullCb ? nullCb->currentData().toBool() : false;
        out.push_back(std::move(sp));
    }
    return out;
}

// 动态拼装全部 15 种窗口函数的实时 DuckDB SQL 预览子句
QString buildWindowClausePreviewSql(const ComputeItem& it) {
    const QString colExpr =
        it.target_column.empty() ? QStringLiteral("\"column\"")
                                 : studio::toQ(quote_ident(it.target_column));

    QStringList overParts;
    if (!it.partition_by.empty()) {
        QStringList pCols;
        for (const auto& c : it.partition_by) {
            pCols << studio::toQ(quote_ident(c));
        }
        overParts << QStringLiteral("PARTITION BY %1").arg(pCols.join(QStringLiteral(", ")));
    }
    if (!it.order_by.empty()) {
        QStringList oCols;
        for (const auto& s : it.order_by) {
            QString term = QStringLiteral("%1 %2")
                               .arg(studio::toQ(quote_ident(s.column)),
                                    s.ascending ? QStringLiteral("ASC") : QStringLiteral("DESC"));
            if (s.nulls_first) term += QStringLiteral(" NULLS FIRST");
            oCols << term;
        }
        overParts << QStringLiteral("ORDER BY %1").arg(oCols.join(QStringLiteral(", ")));
    }

    if (it.frame == WindowFrameMode::SlidingRows) {
        const QString precStr =
            (it.frame_preceding < 0)
                ? QStringLiteral("UNBOUNDED PRECEDING")
                : (it.frame_preceding == 0
                       ? QStringLiteral("CURRENT ROW")
                       : QStringLiteral("%1 PRECEDING").arg(it.frame_preceding));
        const QString follStr =
            (it.frame_following < 0)
                ? QStringLiteral("UNBOUNDED FOLLOWING")
                : (it.frame_following == 0
                       ? QStringLiteral("CURRENT ROW")
                       : QStringLiteral("%1 FOLLOWING").arg(it.frame_following));
        overParts << QStringLiteral("ROWS BETWEEN %1 AND %2").arg(precStr, follStr);
    } else if (it.frame == WindowFrameMode::RangeInterval) {
        const QString unit =
            it.range_unit.empty() ? QStringLiteral("DAY") : studio::toQ(it.range_unit).toUpper();
        const QString precStr =
            (it.range_preceding_value < 0)
                ? QStringLiteral("UNBOUNDED PRECEDING")
                : (it.range_preceding_value == 0
                       ? QStringLiteral("CURRENT ROW")
                       : QStringLiteral("INTERVAL %1 %2 PRECEDING").arg(it.range_preceding_value).arg(unit));
        const QString follStr =
            (it.range_following_value < 0)
                ? QStringLiteral("UNBOUNDED FOLLOWING")
                : (it.range_following_value == 0
                       ? QStringLiteral("CURRENT ROW")
                       : QStringLiteral("INTERVAL %1 %2 FOLLOWING").arg(it.range_following_value).arg(unit));
        overParts << QStringLiteral("RANGE BETWEEN %1 AND %2").arg(precStr, follStr);
    } else if (it.frame == WindowFrameMode::UnboundedPrecedingToCurrent ||
               (it.window_func == WindowFunc::RunningSum && it.frame == WindowFrameMode::Auto)) {
        overParts << QStringLiteral("ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW");
    } else if (it.frame == WindowFrameMode::UnboundedPrecedingToUnboundedFollowing) {
        overParts << QStringLiteral("ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING");
    }

    const QString overClause = QStringLiteral("OVER (%1)").arg(overParts.join(QLatin1Char(' ')));

    switch (it.window_func) {
        case WindowFunc::RowNumber:
            return QStringLiteral("ROW_NUMBER() %1").arg(overClause);
        case WindowFunc::Rank:
            return QStringLiteral("RANK() %1").arg(overClause);
        case WindowFunc::DenseRank:
            return QStringLiteral("DENSE_RANK() %1").arg(overClause);
        case WindowFunc::Ntile:
            return QStringLiteral("NTILE(%1) %2").arg(std::max(2, it.ntile_n)).arg(overClause);
        case WindowFunc::Sum:
            return QStringLiteral("SUM(%1) %2").arg(colExpr, overClause);
        case WindowFunc::Avg:
            return QStringLiteral("AVG(%1) %2").arg(colExpr, overClause);
        case WindowFunc::Count:
            return QStringLiteral("COUNT(%1) %2")
                .arg(it.target_column.empty() ? QStringLiteral("*") : colExpr, overClause);
        case WindowFunc::Min:
            return QStringLiteral("MIN(%1) %2").arg(colExpr, overClause);
        case WindowFunc::Max:
            return QStringLiteral("MAX(%1) %2").arg(colExpr, overClause);
        case WindowFunc::PctOfGroup: {
            QString partOnly;
            if (!it.partition_by.empty()) {
                QStringList pCols;
                for (const auto& c : it.partition_by) pCols << studio::toQ(quote_ident(c));
                partOnly = QStringLiteral("PARTITION BY %1").arg(pCols.join(QStringLiteral(", ")));
            }
            return QStringLiteral("CAST(%1 AS DOUBLE) / NULLIF(CAST(SUM(%1) OVER (%2) AS DOUBLE), 0)")
                .arg(colExpr, partOnly);
        }
        case WindowFunc::RunningSum:
            return QStringLiteral("SUM(%1) %2").arg(colExpr, overClause);
        case WindowFunc::Lag: {
            const QString defPart =
                it.default_expr.empty() ? QString() : QStringLiteral(", %1").arg(studio::toQ(it.default_expr));
            return QStringLiteral("LAG(%1, %2%3) %4")
                .arg(colExpr)
                .arg(std::max(1, it.offset))
                .arg(defPart, overClause);
        }
        case WindowFunc::Lead: {
            const QString defPart =
                it.default_expr.empty() ? QString() : QStringLiteral(", %1").arg(studio::toQ(it.default_expr));
            return QStringLiteral("LEAD(%1, %2%3) %4")
                .arg(colExpr)
                .arg(std::max(1, it.offset))
                .arg(defPart, overClause);
        }
        case WindowFunc::FirstValue:
            return QStringLiteral("FIRST_VALUE(%1) %2").arg(colExpr, overClause);
        case WindowFunc::LastValue:
            return QStringLiteral("LAST_VALUE(%1) %2").arg(colExpr, overClause);
        case WindowFunc::CumulativePct: {
            QString partOnly;
            if (!it.partition_by.empty()) {
                QStringList pCols;
                for (const auto& c : it.partition_by) pCols << studio::toQ(quote_ident(c));
                partOnly = QStringLiteral("PARTITION BY %1").arg(pCols.join(QStringLiteral(", ")));
            }
            QStringList runParts;
            if (!partOnly.isEmpty()) runParts << partOnly;
            if (!it.order_by.empty()) {
                QStringList oCols;
                for (const auto& s : it.order_by) {
                    oCols << QStringLiteral("%1 %2")
                                 .arg(studio::toQ(quote_ident(s.column)),
                                      s.ascending ? QStringLiteral("ASC") : QStringLiteral("DESC"));
                }
                runParts << QStringLiteral("ORDER BY %1").arg(oCols.join(QStringLiteral(", ")));
            }
            runParts << QStringLiteral("ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW");
            return QStringLiteral("SUM(%1) OVER (%2) / NULLIF(SUM(%1) OVER (%3), 0)")
                .arg(colExpr, runParts.join(QLatin1Char(' ')), partOnly);
        }
        case WindowFunc::PctChange: {
            QStringList po;
            if (!it.partition_by.empty()) {
                QStringList pCols;
                for (const auto& c : it.partition_by) pCols << studio::toQ(quote_ident(c));
                po << QStringLiteral("PARTITION BY %1").arg(pCols.join(QStringLiteral(", ")));
            }
            if (!it.order_by.empty()) {
                QStringList oCols;
                for (const auto& s : it.order_by) {
                    oCols << QStringLiteral("%1 %2")
                                 .arg(studio::toQ(quote_ident(s.column)),
                                      s.ascending ? QStringLiteral("ASC") : QStringLiteral("DESC"));
                }
                po << QStringLiteral("ORDER BY %1").arg(oCols.join(QStringLiteral(", ")));
            }
            const QString lag = QStringLiteral("LAG(%1, %2) OVER (%3)")
                                    .arg(colExpr)
                                    .arg(std::max(1, it.offset))
                                    .arg(po.join(QLatin1Char(' ')));
            return QStringLiteral("(%1 - %2) / NULLIF(%2, 0)").arg(colExpr, lag);
        }
    }
    return QStringLiteral("ROW_NUMBER() %1").arg(overClause);
}

// 运算符下拉项编码：0 = "=", 1 = "= (NULL安全)", 2 = "≠", 3 = ">", 4 = "≥", 5 = "<", 6 = "≤"
QComboBox* makeJoinOpCombo(JoinOp op, bool nullSafe, QWidget* parent) {
    auto* cb = new QComboBox(parent);
    cb->setFixedHeight(28);
    cb->addItem(QStringLiteral("="), 0);
    cb->addItem(QStringLiteral("= (NULL安全)"), 1);
    cb->addItem(QStringLiteral("≠"), 2);
    cb->addItem(QStringLiteral(">"), 3);
    cb->addItem(QStringLiteral("≥"), 4);
    cb->addItem(QStringLiteral("<"), 5);
    cb->addItem(QStringLiteral("≤"), 6);

    int idx = 0;
    if (op == JoinOp::Eq) {
        idx = nullSafe ? 1 : 0;
    } else if (op == JoinOp::Neq) {
        idx = 2;
    } else if (op == JoinOp::Gt) {
        idx = 3;
    } else if (op == JoinOp::Gte) {
        idx = 4;
    } else if (op == JoinOp::Lt) {
        idx = 5;
    } else if (op == JoinOp::Lte) {
        idx = 6;
    }
    cb->setCurrentIndex(idx);
    return cb;
}

std::pair<JoinOp, bool> decodeJoinOpCombo(const QComboBox* cb) {
    const int code = cb ? cb->currentData().toInt() : 0;
    switch (code) {
        case 1: return {JoinOp::Eq, true};
        case 2: return {JoinOp::Neq, false};
        case 3: return {JoinOp::Gt, false};
        case 4: return {JoinOp::Gte, false};
        case 5: return {JoinOp::Lt, false};
        case 6: return {JoinOp::Lte, false};
        default: return {JoinOp::Eq, false};
    }
}

// ============================================================================
// Tier 2 Anchored Popover for Bulk IN / NOT IN Value List Paste
// (Tier 2 anchored popover — matte paintFloatingSheet + Esc/outside dismiss)
// ============================================================================

class BulkInShortcutFilter final : public QObject {
public:
    BulkInShortcutFilter(std::function<void()> onCommit, QObject* parent)
        : QObject(parent), onCommit_(std::move(onCommit)) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride) {
            const auto* ke = static_cast<const QKeyEvent*>(event);
            const int key = ke->key();
            const auto mods = ke->modifiers();
            if ((key == Qt::Key_Return || key == Qt::Key_Enter) &&
                ((mods & Qt::ControlModifier) || (mods & Qt::MetaModifier)) &&
                !(mods & Qt::AltModifier)) {
                if (event->type() == QEvent::ShortcutOverride) {
                    event->accept();
                    return true;
                }
                if (onCommit_) onCommit_();
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> onCommit_;
};

void showBulkInValuePopover(QWidget* anchor,
                            const std::vector<std::string>& initialValues,
                            std::function<void(std::vector<std::string>)> onCommit) {
    auto* pop = new AurryPopover(anchor ? anchor->window() : nullptr);
    pop->setObjectName(QStringLiteral("bulkInPopover"));
    pop->setPreferredWidth(356);

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();

    auto* content = new QWidget(pop);
    content->setObjectName(QStringLiteral("bulkInPopoverContent"));
    auto* lay = new QVBoxLayout(content);
    lay->setContentsMargins(14, 12, 14, 12);
    lay->setSpacing(8);

    auto* titleLbl = new QLabel(QStringLiteral("批量 IN / NOT IN 值列表"), content);
    titleLbl->setFont(tm.uiFont(14, QFont::DemiBold));
    titleLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 14px; font-weight: 600;")
            .arg(pal.text_primary.name()));
    lay->addWidget(titleLbl);

    auto* hintLbl = new QLabel(QStringLiteral("每行一个值，或直接粘贴多行数据（完整保留前导零）"), content);
    hintLbl->setFont(tm.captionFont(12));
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
            .arg(pal.text_muted.name()));
    lay->addWidget(hintLbl);

    auto* edit = new QPlainTextEdit(content);
    edit->setObjectName(QStringLiteral("bulkInTextEdit"));
    edit->setFont(tm.codeFont(13));
    edit->setPlaceholderText(QStringLiteral("例如：\n000123456789012345\n000987654321098765"));
    edit->setFixedHeight(144);
    QStringList existing;
    for (const auto& v : initialValues) existing << studio::toQ(v);
    edit->setPlainText(existing.join(QLatin1Char('\n')));
    lay->addWidget(edit);

    auto* sep = makeHairlineDivider(content);
    sep->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.border_hairline.name()));
    lay->addWidget(sep);

    auto* footRow = new QHBoxLayout();
    footRow->setContentsMargins(0, 2, 0, 0);
    footRow->setSpacing(6);

    auto* countLbl = new QLabel(content);
    countLbl->setObjectName(QStringLiteral("bulkInCountLabel"));
    countLbl->setFont(tm.captionFont(12));
    countLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
            .arg(pal.text_secondary.name()));

    auto* pasteBtn = new QPushButton(QStringLiteral("粘贴剪贴板"), content);
    studio::applyButtonVariant(pasteBtn, "ghost");
    pasteBtn->setFixedHeight(26);
    pasteBtn->setCursor(Qt::PointingHandCursor);

    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), content);
    studio::applyButtonVariant(cancelBtn, "outline");
    cancelBtn->setFixedHeight(28);
    cancelBtn->setCursor(Qt::PointingHandCursor);

    auto* okBtn = new QPushButton(QStringLiteral("确认填入"), content);
    okBtn->setObjectName(QStringLiteral("bulkInConfirmBtn"));
    studio::applyButtonVariant(okBtn, "primary");
    okBtn->setFixedHeight(28);
    okBtn->setCursor(Qt::PointingHandCursor);

    footRow->addWidget(countLbl);
    footRow->addWidget(pasteBtn);
    footRow->addStretch(1);
    footRow->addWidget(cancelBtn);
    footRow->addWidget(okBtn);
    lay->addLayout(footRow);

    auto refreshCount = [edit, countLbl]() {
        const auto parsed = parsePastedListValues(edit->toPlainText());
        countLbl->setText(QStringLiteral("共 %1 项").arg(parsed.size()));
    };
    refreshCount();

    auto commitAndClose = [pop, edit, cb = std::move(onCommit)]() mutable {
        std::vector<std::string> vals;
        for (const QString& item : parsePastedListValues(edit->toPlainText())) {
            vals.push_back(studio::toStd(item));
        }
        auto callback = std::move(cb);
        pop->dismiss();
        if (callback) callback(std::move(vals));
    };

    auto* shortcutFilter = new BulkInShortcutFilter(
        [okBtn]() {
            if (okBtn) okBtn->click();
        },
        pop);
    edit->installEventFilter(shortcutFilter);

    QObject::connect(edit, &QPlainTextEdit::textChanged, pop, refreshCount);
    QObject::connect(pasteBtn, &QPushButton::clicked, pop, [edit]() {
        if (auto* cb = QApplication::clipboard()) {
            const QString t = cb->text();
            if (!t.isEmpty()) {
                if (!edit->toPlainText().isEmpty()) edit->appendPlainText(t);
                else edit->setPlainText(t);
            }
        }
    });
    QObject::connect(cancelBtn, &QPushButton::clicked, pop, &AurryPopover::dismiss);
    QObject::connect(okBtn, &QPushButton::clicked, pop, std::move(commitAndClose));
    QObject::connect(pop, &AurryPopover::dismissed, pop, &QObject::deleteLater);

    pop->setContentWidget(content);
    pop->showAnchoredTo(anchor, Qt::BottomEdge, 4);
    edit->setFocus(Qt::PopupFocusReason);
}

// ============================================================================
// 内部架构级条件行与 2px 逻辑轨条件组控件
// - FloatingSheet: 38px 紧凑 1 行条件条
// - SideDrawer (#134): 极简 1px 细线分隔 2 行布局（零厚重嵌套卡片盒！）
// ============================================================================

class FilterConditionRow final : public QFrame {
public:
    FilterConditionRow(const std::vector<ColumnSchema>& cols,
                       const FilterNode& init,
                       EditorLayoutMode mode,
                       std::function<void(QWidget*)> onRemove,
                       std::function<void()> onChanged,
                       QWidget* parent)
        : QFrame(parent),
          columns_(cols),
          listValues_(init.values),
          onChanged_(std::move(onChanged)) {
        setObjectName(QStringLiteral("filterCondRow"));
        const bool isDrawer = (mode == EditorLayoutMode::SideDrawer);
        setProperty("drawerMode", isDrawer);

        colCombo_ = makeColumnCombo(cols, studio::toQ(init.column), this);
        opCombo_ = new QComboBox(this);
        opCombo_->setFixedHeight(28);
        for (int i = 0; i <= static_cast<int>(FilterOp::NotInList); ++i) {
            auto op = static_cast<FilterOp>(i);
            opCombo_->addItem(studio::filterOpLabelZh(op), i);
        }
        opCombo_->setCurrentIndex(static_cast<int>(init.op));

        typeCombo_ = new QComboBox(this);
        typeCombo_->setFixedHeight(28);
        typeCombo_->addItem(QStringLiteral("文本"), QStringLiteral("text"));
        typeCombo_->addItem(QStringLiteral("数值"), QStringLiteral("number"));
        typeCombo_->addItem(QStringLiteral("日期"), QStringLiteral("date"));
        typeCombo_->addItem(QStringLiteral("时间"), QStringLiteral("timestamp"));
        typeCombo_->addItem(QStringLiteral("布尔"), QStringLiteral("bool"));
        int tidx = typeCombo_->findData(studio::toQ(init.value_type));
        if (tidx >= 0) typeCombo_->setCurrentIndex(tidx);
        typeCombo_->setFixedWidth(isDrawer ? 68 : 74);

        val1Edit_ = new QLineEdit(studio::toQ(init.value), this);
        val1Edit_->setFixedHeight(28);
        val1Edit_->setPlaceholderText(QStringLiteral("筛选值"));

        rhsColCombo_ = makeColumnCombo(cols, studio::toQ(init.value), this);

        val2Edit_ = new QLineEdit(studio::toQ(init.value2), this);
        val2Edit_->setFixedHeight(28);
        val2Edit_->setPlaceholderText(QStringLiteral("上限值"));

        pasteListBtn_ = new QPushButton(this);
        pasteListBtn_->setObjectName(QStringLiteral("filterBulkInBtn"));
        studio::applyButtonVariant(pasteListBtn_, "outline");
        pasteListBtn_->setFixedHeight(28);
        pasteListBtn_->setCursor(Qt::PointingHandCursor);
        updateListButtonText();

        const QFont chipFont = ThemeManager::instance().monoFont(11.0, false);
        const QFontMetrics chipFm(chipFont);

        colChipBtn_ = new QPushButton(QStringLiteral("Col"), this);
        colChipBtn_->setCheckable(true);
        colChipBtn_->setChecked(init.compare_to_column);
        colChipBtn_->setProperty("chip", true);
        colChipBtn_->setFont(chipFont);
        // QPushButton[chip="true"] 左右各 9px 内边距 + 2px 边框，动态留足宽度防裁成 "Co"
        colChipBtn_->setFixedSize(std::max(44, chipFm.horizontalAdvance(QStringLiteral("Col")) + 22), 26);
        colChipBtn_->setToolTip(QStringLiteral("按列对比：将右侧值切换为目标列"));
        colChipBtn_->setCursor(Qt::PointingHandCursor);

        caseChipBtn_ = new QPushButton(QStringLiteral("Aa"), this);
        caseChipBtn_->setCheckable(true);
        caseChipBtn_->setChecked(init.case_sensitive);
        caseChipBtn_->setProperty("chip", true);
        caseChipBtn_->setFont(chipFont);
        caseChipBtn_->setFixedSize(std::max(38, chipFm.horizontalAdvance(QStringLiteral("Aa")) + 22), 26);
        caseChipBtn_->setToolTip(QStringLiteral("区分大小写"));
        caseChipBtn_->setCursor(Qt::PointingHandCursor);

        rmBtn_ = new QPushButton(this);
        rmBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
        rmBtn_->setFixedSize(26, 26);
        rmBtn_->setIconSize(QSize(12, 12));
        rmBtn_->setToolTip(QStringLiteral("删除此条件"));
        rmBtn_->setCursor(Qt::PointingHandCursor);
        rmBtn_->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_muted, 12, 1.6));

        if (isDrawer) {
            // SideDrawer 极简细线 2 行布局（零外框叠盒）：
            // 行 1：列 + 运算符 + Col/Aa 芯片 + 删除
            // 行 2：值类型 + 值 / 右列 / 批量 IN 浮层触发按钮（一元空值判断自动隐藏行 2）
            auto* vLay = new QVBoxLayout(this);
            vLay->setContentsMargins(0, 6, 0, 8);
            vLay->setSpacing(6);

            auto* line1 = new QHBoxLayout();
            line1->setContentsMargins(0, 0, 0, 0);
            line1->setSpacing(5);
            colCombo_->setMinimumWidth(92);
            opCombo_->setMinimumWidth(96);
            line1->addWidget(colCombo_, 3);
            line1->addWidget(opCombo_, 3);
            line1->addWidget(colChipBtn_);
            line1->addWidget(caseChipBtn_);
            line1->addWidget(rmBtn_);
            vLay->addLayout(line1);

            line2Host_ = new QWidget(this);
            auto* line2 = new QHBoxLayout(line2Host_);
            line2->setContentsMargins(0, 0, 0, 0);
            line2->setSpacing(6);
            val1Edit_->setMinimumWidth(64);
            val2Edit_->setMinimumWidth(64);
            rhsColCombo_->setMinimumWidth(80);
            line2->addWidget(typeCombo_);
            line2->addWidget(val1Edit_, 1);
            line2->addWidget(rhsColCombo_, 1);
            line2->addWidget(val2Edit_, 1);
            line2->addWidget(pasteListBtn_, 1);
            vLay->addWidget(line2Host_);
        } else {
            setFixedHeight(38);
            auto* lay = new QHBoxLayout(this);
            lay->setContentsMargins(8, 4, 6, 4);
            lay->setSpacing(6);

            colCombo_->setMinimumWidth(122);
            opCombo_->setMinimumWidth(134);
            val1Edit_->setMinimumWidth(96);
            rhsColCombo_->setMinimumWidth(96);
            val2Edit_->setMaximumWidth(96);

            lay->addWidget(colCombo_);
            lay->addWidget(opCombo_);
            lay->addWidget(typeCombo_);
            lay->addWidget(val1Edit_, 1);
            lay->addWidget(rhsColCombo_, 1);
            lay->addWidget(val2Edit_);
            lay->addWidget(pasteListBtn_, 1);
            lay->addWidget(colChipBtn_);
            lay->addWidget(caseChipBtn_);
            lay->addWidget(rmBtn_);
        }

        auto notify = [this]() {
            if (onChanged_) onChanged_();
        };

        QObject::connect(colCombo_, &QComboBox::currentTextChanged, this, [this, notify](const QString& col) {
            for (const auto& c : columns_) {
                if (studio::toQ(c.name) == col) {
                    int idx = typeCombo_->findData(studio::valueTypeFromCategory(c.category));
                    if (idx >= 0) typeCombo_->setCurrentIndex(idx);
                    break;
                }
            }
            notify();
        });
        QObject::connect(opCombo_, &QComboBox::currentIndexChanged, this, [this, notify](int) {
            refreshFieldVisibility();
            notify();
        });
        QObject::connect(colChipBtn_, &QPushButton::toggled, this, [this, notify](bool) {
            refreshFieldVisibility();
            notify();
        });
        QObject::connect(caseChipBtn_, &QPushButton::toggled, this, [notify](bool) { notify(); });
        QObject::connect(typeCombo_, &QComboBox::currentIndexChanged, this, [notify](int) { notify(); });
        QObject::connect(val1Edit_, &QLineEdit::textChanged, this, [notify](const QString&) { notify(); });
        QObject::connect(rhsColCombo_, &QComboBox::currentTextChanged, this,
                         [notify](const QString&) { notify(); });
        QObject::connect(val2Edit_, &QLineEdit::textChanged, this, [notify](const QString&) { notify(); });
        QObject::connect(pasteListBtn_, &QPushButton::clicked, this, [this]() { openListEditor(); });
        QObject::connect(rmBtn_, &QPushButton::clicked, this, [this, onRemove]() {
            if (onRemove) onRemove(this);
        });

        refreshFieldVisibility();
    }

    void focusPrimaryInput() {
        if (val1Edit_ && val1Edit_->isVisible()) {
            val1Edit_->setFocus(Qt::OtherFocusReason);
        } else if (rhsColCombo_ && rhsColCombo_->isVisible()) {
            rhsColCombo_->setFocus(Qt::OtherFocusReason);
        } else if (pasteListBtn_ && pasteListBtn_->isVisible()) {
            pasteListBtn_->setFocus(Qt::OtherFocusReason);
        } else if (colCombo_) {
            colCombo_->setFocus(Qt::OtherFocusReason);
        }
    }

    [[nodiscard]] FilterNode toNode() const {
        FilterNode n;
        n.is_group = false;
        n.column = studio::toStd(colCombo_->currentText().trimmed());
        n.op = static_cast<FilterOp>(opCombo_->currentData().toInt());
        n.compare_to_column = colChipBtn_->isChecked() && !studio::filterOpIsList(n.op) &&
                              !studio::filterOpNeedsNoValue(n.op) &&
                              !studio::filterOpNeedsTwoValues(n.op);
        n.value_type = studio::toStd(typeCombo_->currentData().toString());
        n.value = n.compare_to_column ? studio::toStd(rhsColCombo_->currentText().trimmed())
                                      : studio::toStd(val1Edit_->text());
        n.value2 = studio::toStd(val2Edit_->text());
        n.values = listValues_;
        n.case_sensitive = caseChipBtn_->isChecked();
        return n;
    }

private:
    void updateListButtonText() {
        pasteListBtn_->setText(
            QStringLiteral("编辑批量列表 (%1 项)…").arg(listValues_.size()));
    }

    void refreshFieldVisibility() {
        const auto op = static_cast<FilterOp>(opCombo_->currentData().toInt());
        const bool noVal = studio::filterOpNeedsNoValue(op);
        const bool twoVals = studio::filterOpNeedsTwoValues(op);
        const bool isList = studio::filterOpIsList(op);
        const bool colCmp = colChipBtn_->isChecked() && !noVal && !twoVals && !isList;

        colChipBtn_->setVisible(!noVal && !twoVals && !isList);
        typeCombo_->setVisible(!noVal && !colCmp);
        val1Edit_->setVisible(!noVal && !isList && !colCmp);
        rhsColCombo_->setVisible(colCmp);
        val2Edit_->setVisible(twoVals);
        pasteListBtn_->setVisible(isList);
        if (line2Host_) {
            line2Host_->setVisible(!noVal);
        }

        const bool isTextOp = (op == FilterOp::Contains || op == FilterOp::NotContains ||
                               op == FilterOp::StartsWith || op == FilterOp::EndsWith ||
                               op == FilterOp::Regex || op == FilterOp::NotRegex);
        caseChipBtn_->setVisible(isTextOp);
    }

    void openListEditor() {
        QPointer<FilterConditionRow> self(this);
        showBulkInValuePopover(pasteListBtn_, listValues_,
                               [self](std::vector<std::string> vals) {
                                   if (!self) return;
                                   self->listValues_ = std::move(vals);
                                   self->updateListButtonText();
                                   if (self->onChanged_) self->onChanged_();
                               });
    }

    std::vector<ColumnSchema> columns_;
    std::vector<std::string> listValues_;
    std::function<void()> onChanged_;
    QWidget* line2Host_ = nullptr;
    QComboBox* colCombo_ = nullptr;
    QComboBox* opCombo_ = nullptr;
    QPushButton* colChipBtn_ = nullptr;
    QComboBox* typeCombo_ = nullptr;
    QLineEdit* val1Edit_ = nullptr;
    QComboBox* rhsColCombo_ = nullptr;
    QLineEdit* val2Edit_ = nullptr;
    QPushButton* pasteListBtn_ = nullptr;
    QPushButton* caseChipBtn_ = nullptr;
    QPushButton* rmBtn_ = nullptr;
};

class FilterGroupWidget final : public QWidget {
public:
    FilterGroupWidget(const std::vector<ColumnSchema>& cols,
                      const FilterNode& init,
                      bool isRoot,
                      EditorLayoutMode mode,
                      std::function<void(QWidget*)> onRemoveSelf,
                      std::function<void()> onChanged,
                      QWidget* parent)
        : QWidget(parent),
          columns_(cols),
          isRoot_(isRoot),
          layoutMode_(mode),
          onChanged_(std::move(onChanged)) {
        const bool isDrawer = (mode == EditorLayoutMode::SideDrawer);
        auto* mainLay = new QVBoxLayout(this);
        if (isDrawer) {
            mainLay->setContentsMargins(isRoot ? 0 : 10, isRoot ? 2 : 8, isRoot ? 0 : 10, isRoot ? 2 : 8);
            mainLay->setSpacing(6);
        } else {
            mainLay->setContentsMargins(isRoot ? 2 : 12, isRoot ? 2 : 10, isRoot ? 2 : 12, isRoot ? 2 : 10);
            mainLay->setSpacing(6);
        }

        auto* hdr = new QHBoxLayout();
        hdr->setContentsMargins(0, 0, 0, 0);
        hdr->setSpacing(isDrawer ? 4 : 6);

        logicCombo_ = new QComboBox(this);
        logicCombo_->setFixedHeight(28);
        logicCombo_->addItem(isDrawer ? QStringLiteral("全部满足 (AND)") : QStringLiteral("满足全部条件 (AND)"),
                             static_cast<int>(LogicOp::And));
        logicCombo_->addItem(isDrawer ? QStringLiteral("任一满足 (OR)") : QStringLiteral("满足任一条件 (OR)"),
                             static_cast<int>(LogicOp::Or));
        logicCombo_->setCurrentIndex(init.logic == LogicOp::Or ? 1 : 0);

        negateBtn_ = new QPushButton(isDrawer ? QStringLiteral("NOT") : QStringLiteral("NOT 取反"), this);
        negateBtn_->setCheckable(true);
        negateBtn_->setChecked(init.negate);
        negateBtn_->setProperty("chip", true);
        negateBtn_->setProperty("dangerChip", true);
        negateBtn_->setFixedHeight(26);
        negateBtn_->setToolTip(QStringLiteral("对整个逻辑组取反 (NOT)"));
        negateBtn_->setCursor(Qt::PointingHandCursor);

        auto* addCondBtn =
            new QPushButton(isDrawer ? QStringLiteral("+ 条件") : QStringLiteral("+ 添加条件"), this);
        studio::applyButtonVariant(addCondBtn, "ghost");
        addCondBtn->setFixedHeight(26);

        auto* addGrpBtn =
            new QPushButton(isDrawer ? QStringLiteral("+ 组") : QStringLiteral("+ 嵌套组"), this);
        studio::applyButtonVariant(addGrpBtn, "ghost");
        addGrpBtn->setFixedHeight(26);

        hdr->addWidget(logicCombo_);
        hdr->addWidget(negateBtn_);
        hdr->addStretch(1);
        hdr->addWidget(addCondBtn);
        hdr->addWidget(addGrpBtn);
        if (!isRoot) {
            auto* delGrpBtn = new QPushButton(isDrawer ? QStringLiteral("删组") : QStringLiteral("删除组"), this);
            studio::applyButtonVariant(delGrpBtn, "ghost");
            delGrpBtn->setFixedHeight(26);
            QObject::connect(delGrpBtn, &QPushButton::clicked, this, [this, onRemoveSelf]() {
                if (onRemoveSelf) onRemoveSelf(this);
            });
            hdr->addWidget(delGrpBtn);
        }
        mainLay->addLayout(hdr);

        childrenLay_ = new QVBoxLayout();
        childrenLay_->setContentsMargins(0, 2, 0, 2);
        childrenLay_->setSpacing(isDrawer ? 2 : 6);
        mainLay->addLayout(childrenLay_);

        QObject::connect(logicCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
            update();
            if (onChanged_) onChanged_();
        });
        QObject::connect(negateBtn_, &QPushButton::toggled, this, [this](bool) {
            update();
            if (onChanged_) onChanged_();
        });
        QObject::connect(addCondBtn, &QPushButton::clicked, this, [this]() {
            FilterNode cond;
            cond.is_group = false;
            if (!columns_.empty()) {
                cond.column = columns_.front().name;
                cond.value_type =
                    studio::toStd(studio::valueTypeFromCategory(columns_.front().category));
            }
            addChildNode(cond);
            if (onChanged_) onChanged_();
        });
        QObject::connect(addGrpBtn, &QPushButton::clicked, this, [this]() {
            FilterNode sub = FilterNode::make_group(LogicOp::Or, false);
            FilterNode cond;
            if (!columns_.empty()) cond.column = columns_.front().name;
            sub.children.push_back(std::move(cond));
            addChildNode(sub);
            if (onChanged_) onChanged_();
        });

        for (const auto& ch : init.children) {
            addChildNode(ch);
        }
    }

    void addChildNode(const FilterNode& node) {
        auto removeCb = [this](QWidget* child) {
            childrenLay_->removeWidget(child);
            std::erase(childWidgets_, child);
            child->deleteLater();
            update();
            if (onChanged_) onChanged_();
        };
        if (node.is_group) {
            auto* grp = new FilterGroupWidget(columns_, node, false, layoutMode_, removeCb, onChanged_, this);
            childrenLay_->addWidget(grp);
            childWidgets_.push_back(grp);
        } else {
            auto* row = new FilterConditionRow(columns_, node, layoutMode_, removeCb, onChanged_, this);
            childrenLay_->addWidget(row);
            childWidgets_.push_back(row);
        }
        update();
    }

    bool focusFirstConditionInput() {
        for (QWidget* w : childWidgets_) {
            if (auto* row = dynamic_cast<FilterConditionRow*>(w)) {
                row->focusPrimaryInput();
                return true;
            }
            if (auto* sub = dynamic_cast<FilterGroupWidget*>(w)) {
                if (sub->focusFirstConditionInput()) return true;
            }
        }
        if (logicCombo_) {
            logicCombo_->setFocus(Qt::OtherFocusReason);
            return true;
        }
        return false;
    }

    [[nodiscard]] FilterNode toNode() const {
        FilterNode g = FilterNode::make_group(
            static_cast<LogicOp>(logicCombo_->currentData().toInt()), negateBtn_->isChecked());
        for (QWidget* w : childWidgets_) {
            if (auto* subGrp = dynamic_cast<FilterGroupWidget*>(w)) {
                g.children.push_back(subGrp->toNode());
            } else if (auto* row = dynamic_cast<FilterConditionRow*>(w)) {
                FilterNode cond = row->toNode();
                if (!cond.column.empty()) {
                    g.children.push_back(std::move(cond));
                }
            }
        }
        return g;
    }

protected:
    void paintEvent(QPaintEvent*) override {
        // v5 Zero-Colored-Stripe Craft Law:
        // Root group sits cleanly flush on the canvas (zero vertical colored rail!).
        // Nested sub-groups render as serene bg_subtle rounded-8 inset cards with 1px neutral hairline.
        if (isRoot_) return;

        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF r = snapStrokeRect(QRectF(rect()), painterDpr(painter), 1.0);
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.setBrush(p.bg_subtle);
        painter.drawRoundedRect(r, 8.0, 8.0);
    }

private:
    std::vector<ColumnSchema> columns_;
    bool isRoot_ = true;
    EditorLayoutMode layoutMode_ = EditorLayoutMode::FloatingSheet;
    std::function<void()> onChanged_;
    QComboBox* logicCombo_ = nullptr;
    QPushButton* negateBtn_ = nullptr;
    QVBoxLayout* childrenLay_ = nullptr;
    std::vector<QWidget*> childWidgets_;
};

} // namespace

// ============================================================================
// StepEditorWidget Base Implementation
// ============================================================================

StepEditorWidget::StepEditorWidget(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("aurryStepEditor"));
    installEventFilter(this);
}

void StepEditorWidget::setDirty(bool dirty) {
    if (dirty_ != dirty) {
        dirty_ = dirty;
        emit dirtyChanged(dirty_);
    }
    if (dirty_) {
        emit draftChanged();
    }
}

void StepEditorWidget::notifyDraftChanged() {
    emit draftChanged();
}

void StepEditorWidget::installSubmitShortcutOnSubtree(QWidget* root) {
    QWidget* base = root ? root : this;
    if (!base) return;
    base->installEventFilter(this);
    for (QWidget* child : base->findChildren<QWidget*>()) {
        if (child && !child->isWindow()) {
            child->installEventFilter(this);
        }
    }
}

bool StepEditorWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::ChildAdded) {
        auto* ce = static_cast<QChildEvent*>(event);
        if (auto* cw = qobject_cast<QWidget*>(ce->child()); cw && !cw->isWindow()) {
            installSubmitShortcutOnSubtree(cw);
        }
    } else if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        const int key = ke->key();
        const auto mods = ke->modifiers();
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) &&
            ((mods & Qt::ControlModifier) || (mods & Qt::MetaModifier)) &&
            !(mods & Qt::AltModifier)) {
            if (event->type() == QEvent::ShortcutOverride) {
                event->accept();
                return true;
            }
            emit submitRequested();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void StepEditorWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!initialFocusApplied_) {
        initialFocusApplied_ = true;
        QTimer::singleShot(0, this, [this]() {
            if (!isVisible()) return;
            QWidget* fw = QApplication::focusWidget();
            if (!fw || !isAncestorOf(fw) ||
                fw->objectName() == QStringLiteral("stepHeaderNameEdit")) {
                focusPrimaryField();
            }
        });
    }
}

// ============================================================================
// FilterTreeWidget
// ============================================================================

FilterTreeWidget::FilterTreeWidget(const std::vector<ColumnSchema>& columns,
                                   QWidget* parent,
                                   EditorLayoutMode layoutMode)
    : QWidget(parent), columns_(columns), layoutMode_(layoutMode) {
    outerLayout_ = new QVBoxLayout(this);
    outerLayout_->setContentsMargins(0, 0, 0, 0);
    setFilterNode(FilterNode::make_group(LogicOp::And, false));
}

void FilterTreeWidget::setLayoutMode(EditorLayoutMode mode) {
    if (layoutMode_ == mode) return;
    const FilterNode current = filterNode();
    layoutMode_ = mode;
    setFilterNode(current);
}

void FilterTreeWidget::setFilterNode(const FilterNode& node) {
    if (rootGroupWidget_) {
        outerLayout_->removeWidget(rootGroupWidget_);
        rootGroupWidget_->hide();
        rootGroupWidget_->setParent(nullptr);
        rootGroupWidget_->deleteLater();
        rootGroupWidget_ = nullptr;
    }
    FilterNode root = node;
    if (!root.is_group) {
        FilterNode wrapped = FilterNode::make_group(LogicOp::And, false);
        if (!root.column.empty()) wrapped.children.push_back(root);
        root = std::move(wrapped);
    }
    rootGroupWidget_ = new FilterGroupWidget(
        columns_, root, true, layoutMode_, nullptr, [this]() { emit filterChanged(); }, this);
    outerLayout_->addWidget(rootGroupWidget_);
    emit filterChanged();
}

FilterNode FilterTreeWidget::filterNode() const {
    if (auto* grp = dynamic_cast<FilterGroupWidget*>(rootGroupWidget_)) {
        return grp->toNode();
    }
    return FilterNode::make_group(LogicOp::And, false);
}

void FilterTreeWidget::addConditionRow(const FilterNode& cond) {
    if (auto* grp = dynamic_cast<FilterGroupWidget*>(rootGroupWidget_)) {
        grp->addChildNode(cond);
        emit filterChanged();
    }
}

void FilterTreeWidget::focusFirstInput() {
    if (auto* grp = dynamic_cast<FilterGroupWidget*>(rootGroupWidget_)) {
        grp->focusFirstConditionInput();
    }
}

// ============================================================================
// JoinPreflightGauge — 自绘双横向匹配率仪表 + 社论级扇出膨胀读数（自适应 440–900px）
// ============================================================================

JoinPreflightGauge::JoinPreflightGauge(QWidget* parent)
    : QWidget(parent),
      statusMessage_(QStringLiteral("选择右表并配置至少一对关联键后，将自动分析匹配率与扇出风险。")) {
    setFixedHeight(106);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    refreshBtn_ = new QPushButton(QStringLiteral("立即预检"), this);
    studio::applyButtonVariant(refreshBtn_, "ghost");
    refreshBtn_->setFixedSize(76, 24);
    refreshBtn_->setCursor(Qt::PointingHandCursor);
    refreshBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    connect(refreshBtn_, &QPushButton::clicked, this, &JoinPreflightGauge::refreshRequested);
}

void JoinPreflightGauge::setIdleMessage(const QString& message) {
    state_ = State::Idle;
    statusMessage_ = message;
    update();
}

void JoinPreflightGauge::setLoading(const QString& message) {
    state_ = State::Loading;
    statusMessage_ = message;
    update();
}

void JoinPreflightGauge::setReport(const JoinPreflightReport& report) {
    state_ = State::Ready;
    report_ = report;
    statusMessage_.clear();
    update();
}

void JoinPreflightGauge::setError(const QString& error) {
    state_ = State::Error;
    statusMessage_ = error;
    update();
}

QString JoinPreflightGauge::summaryText() const {
    if (state_ != State::Ready) {
        return statusMessage_;
    }
    const QString base =
        QStringLiteral("左表 %1 行 · 右表 %2 行 ｜ 左匹配率 %3%（%4 行） · 右匹配率 %5%（%6 行） ｜ 预计输出 %7 行（扇出 %8×）")
            .arg(studio::formatGroupedInt(report_.left_rows))
            .arg(studio::formatGroupedInt(report_.right_rows))
            .arg(report_.left_match_rate * 100.0, 0, 'f', 1)
            .arg(studio::formatGroupedInt(report_.left_matched_rows))
            .arg(report_.right_match_rate * 100.0, 0, 'f', 1)
            .arg(studio::formatGroupedInt(report_.right_matched_rows))
            .arg(studio::formatGroupedInt(report_.estimated_output_rows))
            .arg(report_.fanout_ratio, 0, 'f', 2);

    if (report_.has_fanout_warning) {
        const QString warn = report_.warning_text.empty()
                                 ? QStringLiteral("检测到关联键存在重复，结果集将产生 1:N / M:N 扇出膨胀")
                                 : studio::toQ(report_.warning_text);
        return base + QStringLiteral(" ⚠ 扇出膨胀警示：%1").arg(warn);
    }
    return base + QStringLiteral(" ✓ 精准关联（1:1 / N:1 无扇出膨胀）");
}

void JoinPreflightGauge::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (refreshBtn_) {
        refreshBtn_->move(std::max(8, width() - refreshBtn_->width() - 10), 9);
    }
}

void JoinPreflightGauge::paintEvent(QPaintEvent*) {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    const QRectF cardRect = snapStrokeRect(QRectF(rect()), painterDpr(painter), 1.0);
    const bool compact = (width() < 520);

    QColor bg = p.bg_subtle;
    QColor statusFg = p.text_secondary;
    QColor statusPillBg = p.bg_recessed;
    if (state_ == State::Ready) {
        if (report_.has_fanout_warning) {
            const bool severe = report_.fanout_ratio >= 1.5;
            bg = severe ? p.semantic_removed_bg : p.semantic_changed_bg;
            statusFg = severe ? p.semantic_removed : p.semantic_changed;
            statusPillBg = severe ? p.semantic_removed_bg : p.semantic_changed_bg;
        } else {
            bg = p.bg_subtle;
            statusFg = p.semantic_added;
            statusPillBg = p.semantic_added_bg;
        }
    } else if (state_ == State::Loading) {
        statusFg = p.accent;
        statusPillBg = p.accent_subtle;
    } else if (state_ == State::Error) {
        bg = p.semantic_removed_bg;
        statusFg = p.semantic_removed;
        statusPillBg = p.semantic_removed_bg;
    }

    // v5 Zero-Colored-Stripe Craft Law: serene 8px card with uniform 1px border (ZERO 2.5px left rail!)
    painter.setPen(QPen(p.border_hairline, 1.0));
    painter.setBrush(bg);
    painter.drawRoundedRect(cardRect, 8.0, 8.0);

    const qreal leftX = cardRect.left() + 14.0;
    const qreal btnLeft = refreshBtn_ ? static_cast<qreal>(refreshBtn_->x()) - 8.0
                                      : cardRect.right() - 14.0;
    const qreal rightEdge = cardRect.right() - 14.0;

    const QFont titleF = tm.captionFont(12, true);
    const QFontMetrics titleFm(titleF);
    const QString titleStr = compact ? QStringLiteral("关联预检") : QStringLiteral("实时关联预检");
    const int titleW = titleFm.horizontalAdvance(titleStr) + 4;
    painter.setFont(titleF);
    painter.setPen(p.text_secondary);
    painter.drawText(QRectF(leftX, 10.0, titleW, 20.0), Qt::AlignLeft | Qt::AlignVCenter, titleStr);

    if (state_ != State::Ready) {
        painter.setFont(tm.captionFont(12));
        painter.setPen(state_ == State::Error ? p.semantic_removed : p.text_muted);
        painter.drawText(QRectF(leftX, 38.0, rightEdge - leftX, 56.0),
                         Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, statusMessage_);
        return;
    }

    const QString fanoutText =
        report_.has_fanout_warning
            ? (compact ? QStringLiteral("⚠ %1× 扇出膨胀").arg(report_.fanout_ratio, 0, 'f', 2)
                       : QStringLiteral("⚠ %1× 扇出膨胀警示").arg(report_.fanout_ratio, 0, 'f', 2))
            : QStringLiteral("✓ %1× 精准关联").arg(report_.fanout_ratio, 0, 'f', 2);
    const QFont fanF = tm.captionFont(12, true);
    const QFontMetrics fanFm(fanF);
    const qreal pillW = std::min(static_cast<qreal>(fanFm.horizontalAdvance(fanoutText) + 14),
                                 std::max(60.0, btnLeft - (leftX + titleW + 8.0)));
    const qreal fanX = btnLeft - pillW;
    const QRectF pillRect(fanX, 9.0, pillW, 21.0);

    painter.setPen(Qt::NoPen);
    painter.setBrush(statusPillBg);
    painter.drawRoundedRect(pillRect, 6.0, 6.0);
    painter.setFont(fanF);
    painter.setPen(statusFg);
    painter.drawText(pillRect, Qt::AlignCenter,
                     fanFm.elidedText(fanoutText, Qt::ElideRight, static_cast<int>(pillW - 8.0)));

    const qreal metaX = leftX + titleW + 10.0;
    const qreal metaW = fanX - metaX - 8.0;
    if (metaW > 76.0) {
        const QString metaStr =
            compact
                ? QStringLiteral("预计 %1 行").arg(studio::formatGroupedInt(report_.estimated_output_rows))
                : QStringLiteral("左表 %1 行 · 右表 %2 行 → 预计输出 %3 行")
                      .arg(studio::formatGroupedInt(report_.left_rows))
                      .arg(studio::formatGroupedInt(report_.right_rows))
                      .arg(studio::formatGroupedInt(report_.estimated_output_rows));
        const QFont mf = tm.captionFont(12);
        const QFontMetrics mfm(mf);
        painter.setFont(mf);
        painter.setPen(p.text_muted);
        painter.drawText(QRectF(metaX, 10.0, metaW, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                         mfm.elidedText(metaStr, Qt::ElideRight, static_cast<int>(metaW)));
    }

    const qreal kGap = compact ? 14.0 : 22.0;
    const qreal halfW = std::max(80.0, (rightEdge - leftX - kGap) * 0.5);

    auto drawMatchBar = [&](qreal x, qreal w, const QString& label, double rate,
                            int64_t matched, int64_t total, const QColor& fillCol) {
        const double clamped = std::clamp(rate, 0.0, 1.0);
        const QString pctStr = QStringLiteral("%1%").arg(clamped * 100.0, 0, 'f', 1);
        const QString subStr = QStringLiteral("(%1/%2)")
                                   .arg(studio::formatGroupedInt(matched))
                                   .arg(studio::formatGroupedInt(total));
        const QString fullSubStr = QStringLiteral("(%1 / %2 行)")
                                       .arg(studio::formatGroupedInt(matched))
                                       .arg(studio::formatGroupedInt(total));

        const QFont lblF = tm.captionFont(12, true);
        const QFontMetrics lblFm(lblF);
        const int lblW = lblFm.horizontalAdvance(label) + 4;
        painter.setFont(lblF);
        painter.setPen(p.text_secondary);
        painter.drawText(QRectF(x, 38.0, lblW, 18.0), Qt::AlignLeft | Qt::AlignVCenter, label);

        const QFont pctF = tm.monoFont(13.0, true);
        const QFontMetrics pctFm(pctF);
        const QFont subF = tm.captionFont(12);
        const QFontMetrics subFm(subF);
        const int pctW = pctFm.horizontalAdvance(pctStr);
        const QString chosenSub = compact ? subStr : fullSubStr;
        const int subW = subFm.horizontalAdvance(chosenSub);

        const bool showSub = (lblW + pctW + subW + 14.0 <= w);
        if (showSub) {
            painter.setFont(subF);
            painter.setPen(p.text_muted);
            painter.drawText(QRectF(x + w - subW, 38.0, subW + 2.0, 18.0),
                             Qt::AlignRight | Qt::AlignVCenter, chosenSub);

            painter.setFont(pctF);
            painter.setPen(p.text_primary);
            painter.drawText(QRectF(x + w - subW - pctW - 6.0, 38.0, pctW + 2.0, 18.0),
                             Qt::AlignRight | Qt::AlignVCenter, pctStr);
        } else {
            painter.setFont(pctF);
            painter.setPen(p.text_primary);
            painter.drawText(QRectF(x + w - pctW, 38.0, pctW + 2.0, 18.0),
                             Qt::AlignRight | Qt::AlignVCenter, pctStr);
        }

        const QRectF trackRect(x, 61.0, w, 6.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.bg_recessed);
        painter.drawRoundedRect(trackRect, 3.0, 3.0);

        const qreal fillW = (clamped > 0.0) ? std::max(4.0, w * clamped) : 0.0;
        if (fillW > 0.0) {
            painter.setBrush(fillCol);
            painter.drawRoundedRect(QRectF(x, 61.0, fillW, 6.0), 3.0, 3.0);
        }
    };

    drawMatchBar(leftX, halfW, QStringLiteral("左匹配率"), report_.left_match_rate,
                 report_.left_matched_rows, report_.left_rows, p.accent);
    drawMatchBar(leftX + halfW + kGap, halfW, QStringLiteral("右匹配率"), report_.right_match_rate,
                 report_.right_matched_rows, report_.right_rows, p.semantic_added);

    const QString footerNote =
        report_.has_fanout_warning
            ? (report_.warning_text.empty()
                   ? QStringLiteral("检测到关联键存在重复，结果集可能产生 1:N / M:N 扇出膨胀，建议核查键列唯一性。")
                   : studio::toQ(report_.warning_text))
            : QStringLiteral("关联键基数健康，未检测到扇出膨胀风险（1:1 / N:1 精准关联）。");
    const QFont noteF = tm.captionFont(12);
    const QFontMetrics noteFm(noteF);
    painter.setFont(noteF);
    painter.setPen(report_.has_fanout_warning ? statusFg : p.text_muted);
    painter.drawText(QRectF(leftX, 78.0, rightEdge - leftX, 20.0),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     noteFm.elidedText(footerNote, Qt::ElideRight, static_cast<int>(rightEdge - leftX)));
}

// ============================================================================
// (1) ColumnOpsStepEditor — Dual-Host (FloatingSheet Splitter / SideDrawer 2-Tab)
// ============================================================================

class ColumnOpsStepEditor final : public StepEditorWidget {
public:
    ColumnOpsStepEditor(const StepEditorContext& ctx,
                        const PipelineStep* existing,
                        EditorLayoutMode mode,
                        QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        inlineNameBar_ = makeInlineNameBar(
            labelEdit_,
            existing ? studio::toQ(existing->label) : QStringLiteral("列管理与清洗"),
            this);
        rootLay->addWidget(inlineNameBar_);

        drawerTabStrip_ = new QWidget(this);
        drawerTabStrip_->setObjectName(QStringLiteral("stepModeStrip"));
        drawerTabStrip_->setFixedHeight(36);
        auto* dtLay = new QHBoxLayout(drawerTabStrip_);
        dtLay->setContentsMargins(10, 0, 10, 0);
        dtLay->setSpacing(0);
        drawerTabBar_ = new AurryTabBar(AurryTabBar::Variant::Underline, drawerTabStrip_);
        drawerTabBar_->setFixedHeight(36);
        drawerTabBar_->setTabs({
            {QStringLiteral("清洗与转换动作"), QString(), false},
            {QStringLiteral("列显示与排序"), QString(), false},
        });
        dtLay->addWidget(drawerTabBar_, 1);
        rootLay->addWidget(drawerTabStrip_);

        body_ = new QWidget(this);
        body_->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body_);
        bodyLay_->setContentsMargins(20, 14, 20, 12);
        bodyLay_->setSpacing(10);
        rootLay->addWidget(body_, 1);

        // 左侧面板：列勾选与重排
        leftBox_ = new QFrame(body_);
        leftBox_->setProperty("stepPane", true);
        leftLay_ = new QVBoxLayout(leftBox_);
        leftLay_->setContentsMargins(12, 10, 12, 10);
        leftLay_->setSpacing(8);
        leftLay_->addWidget(makeSectionCaption(QStringLiteral("列选择与显示顺序"), leftBox_));

        colList_ = new QListWidget(leftBox_);
        styleStepList(colList_);
        leftLay_->addWidget(colList_, 1);

        keepOnlySelectedCheck_ =
            new QCheckBox(QStringLiteral("按此顺序仅保留勾选列（不勾选则仅隐藏未选列）"), leftBox_);
        leftLay_->addWidget(keepOnlySelectedCheck_);

        auto* lBtns = new QHBoxLayout();
        lBtns->setSpacing(6);
        auto* upBtn = new QPushButton(QStringLiteral("上移"), leftBox_);
        auto* dnBtn = new QPushButton(QStringLiteral("下移"), leftBox_);
        auto* allBtn = new QPushButton(QStringLiteral("全选"), leftBox_);
        auto* noneBtn = new QPushButton(QStringLiteral("全不选"), leftBox_);
        for (auto* b : {upBtn, dnBtn, allBtn, noneBtn}) {
            studio::applyButtonVariant(b, "outline");
            b->setFixedHeight(26);
            lBtns->addWidget(b);
        }
        leftLay_->addLayout(lBtns);

        // 右侧面板：清洗与列变换操作队列
        rightBox_ = new QFrame(body_);
        rightBox_->setProperty("stepPane", true);
        rightLay_ = new QVBoxLayout(rightBox_);
        rightLay_->setContentsMargins(12, 10, 12, 10);
        rightLay_->setSpacing(8);

        auto* actHdr = new QHBoxLayout();
        actHdr->addWidget(makeSectionCaption(QStringLiteral("列清洗与变换操作"), rightBox_));
        actHdr->addStretch(1);
        auto* addActBtn = new QPushButton(QStringLiteral("+ 添加变换"), rightBox_);
        studio::applyButtonVariant(addActBtn, "outline");
        addActBtn->setFixedHeight(26);
        auto* delActBtn = new QPushButton(QStringLiteral("删除选中"), rightBox_);
        studio::applyButtonVariant(delActBtn, "ghost");
        delActBtn->setFixedHeight(26);
        actHdr->addWidget(addActBtn);
        actHdr->addWidget(delActBtn);
        rightLay_->addLayout(actHdr);

        actionList_ = new QListWidget(rightBox_);
        styleStepList(actionList_);
        actionList_->setMaximumHeight(116);
        rightLay_->addWidget(actionList_);

        auto* form = new QFormLayout();
        form->setHorizontalSpacing(10);
        form->setVerticalSpacing(8);
        actKindCombo_ = new QComboBox(rightBox_);
        actKindCombo_->setFixedHeight(28);
        for (int i = 0; i <= static_cast<int>(ColumnActionKind::FillFromColumn); ++i) {
            actKindCombo_->addItem(studio::columnActionLabelZh(static_cast<ColumnActionKind>(i)), i);
        }
        actColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, rightBox_);
        form->addRow(makeSectionCaption(QStringLiteral("变换类型"), rightBox_), actKindCombo_);
        form->addRow(makeSectionCaption(QStringLiteral("目标列"), rightBox_), actColCombo_);
        rightLay_->addLayout(form);

        // Rename
        renameBox_ = new QWidget(rightBox_);
        auto* rnForm = new QFormLayout(renameBox_);
        rnForm->setContentsMargins(0, 0, 0, 0);
        renameEdit_ = new QLineEdit(renameBox_);
        renameEdit_->setFixedHeight(28);
        rnForm->addRow(makeSectionCaption(QStringLiteral("新列名"), renameBox_), renameEdit_);
        rightLay_->addWidget(renameBox_);

        // Cast
        castBox_ = new QWidget(rightBox_);
        auto* caForm = new QFormLayout(castBox_);
        caForm->setContentsMargins(0, 0, 0, 0);
        caForm->setVerticalSpacing(6);
        castTypeCombo_ = new QComboBox(castBox_);
        castTypeCombo_->setEditable(true);
        castTypeCombo_->setFixedHeight(28);
        castTypeCombo_->addItems({QStringLiteral("VARCHAR"), QStringLiteral("BIGINT"),
                                  QStringLiteral("INTEGER"), QStringLiteral("DECIMAL(18,2)"),
                                  QStringLiteral("DOUBLE"), QStringLiteral("DATE"),
                                  QStringLiteral("TIMESTAMP"), QStringLiteral("BOOLEAN")});
        safeTryCastCheck_ =
            new QCheckBox(QStringLiteral("使用 TRY_CAST 安全转换（解析失败置 NULL）"), castBox_);
        safeTryCastCheck_->setChecked(true);
        cleanNumericCheck_ = new QCheckBox(
            QStringLiteral("智能清洗数值符号与括号负数 (€ / £ / % / ¥ / $ / , / (1,234))"), castBox_);
        cleanNumericCheck_->setChecked(false);

        parseFormatLabel_ = makeSectionCaption(QStringLiteral("日期格式"), castBox_);
        parseFormatCombo_ = new QComboBox(castBox_);
        parseFormatCombo_->setEditable(true);
        parseFormatCombo_->setFixedHeight(28);
        parseFormatCombo_->addItem(QStringLiteral("自动解析"), QString());
        parseFormatCombo_->addItem(QStringLiteral("%Y%m%d (20250305)"), QStringLiteral("%Y%m%d"));
        parseFormatCombo_->addItem(QStringLiteral("%Y/%m/%d"), QStringLiteral("%Y/%m/%d"));
        parseFormatCombo_->addItem(QStringLiteral("%Y.%m.%d"), QStringLiteral("%Y.%m.%d"));
        parseFormatCombo_->addItem(QStringLiteral("%Y年%m月%d日"), QStringLiteral("%Y年%m月%d日"));
        parseFormatCombo_->addItem(QStringLiteral("%Y-%m-%d %H:%M:%S"),
                                   QStringLiteral("%Y-%m-%d %H:%M:%S"));

        caForm->addRow(makeSectionCaption(QStringLiteral("目标类型"), castBox_), castTypeCombo_);
        caForm->addRow(QString(), safeTryCastCheck_);
        caForm->addRow(QString(), cleanNumericCheck_);
        caForm->addRow(parseFormatLabel_, parseFormatCombo_);
        rightLay_->addWidget(castBox_);

        // FillNull
        fillBox_ = new QWidget(rightBox_);
        auto* fiForm = new QFormLayout(fillBox_);
        fiForm->setContentsMargins(0, 0, 0, 0);
        fillValEdit_ = new QLineEdit(fillBox_);
        fillValEdit_->setFixedHeight(28);
        fillTypeCombo_ = new QComboBox(fillBox_);
        fillTypeCombo_->setFixedHeight(28);
        fillTypeCombo_->addItem(QStringLiteral("文本"), QStringLiteral("text"));
        fillTypeCombo_->addItem(QStringLiteral("数值"), QStringLiteral("number"));
        fillTypeCombo_->addItem(QStringLiteral("日期"), QStringLiteral("date"));
        fillTypeCombo_->addItem(QStringLiteral("布尔"), QStringLiteral("bool"));
        fiForm->addRow(makeSectionCaption(QStringLiteral("填充值"), fillBox_), fillValEdit_);
        fiForm->addRow(makeSectionCaption(QStringLiteral("值类型"), fillBox_), fillTypeCombo_);
        rightLay_->addWidget(fillBox_);

        // Trim
        trimBox_ = new QWidget(rightBox_);
        auto* trForm = new QFormLayout(trimBox_);
        trForm->setContentsMargins(0, 0, 0, 0);
        trimModeCombo_ = new QComboBox(trimBox_);
        trimModeCombo_->setFixedHeight(28);
        trimModeCombo_->addItem(QStringLiteral("去除两端空白 (both)"), QStringLiteral("both"));
        trimModeCombo_->addItem(QStringLiteral("仅去左侧空白 (left)"), QStringLiteral("left"));
        trimModeCombo_->addItem(QStringLiteral("仅去右侧空白 (right)"), QStringLiteral("right"));
        trForm->addRow(makeSectionCaption(QStringLiteral("修剪模式"), trimBox_), trimModeCombo_);
        rightLay_->addWidget(trimBox_);

        // RegexReplace
        regexBox_ = new QWidget(rightBox_);
        auto* rxForm = new QFormLayout(regexBox_);
        rxForm->setContentsMargins(0, 0, 0, 0);
        regexPatEdit_ = new QLineEdit(regexBox_);
        regexPatEdit_->setFixedHeight(28);
        regexRepEdit_ = new QLineEdit(regexBox_);
        regexRepEdit_->setFixedHeight(28);
        regexGlobalCheck_ = new QCheckBox(QStringLiteral("全局替换所有匹配项 (g)"), regexBox_);
        regexGlobalCheck_->setChecked(true);
        rxForm->addRow(makeSectionCaption(QStringLiteral("正则模式"), regexBox_), regexPatEdit_);
        rxForm->addRow(makeSectionCaption(QStringLiteral("替换文本"), regexBox_), regexRepEdit_);
        rxForm->addRow(QString(), regexGlobalCheck_);
        rightLay_->addWidget(regexBox_);

        // Split
        splitBox_ = new QWidget(rightBox_);
        auto* spLay = new QVBoxLayout(splitBox_);
        spLay->setContentsMargins(0, 0, 0, 0);
        spLay->setSpacing(6);
        auto* spRow = new QHBoxLayout();
        spRow->addWidget(makeSectionCaption(QStringLiteral("分隔符"), splitBox_));
        splitDelimEdit_ = new QLineEdit(QStringLiteral("-"), splitBox_);
        splitDelimEdit_->setFixedHeight(28);
        auto* addPartBtn = new QPushButton(QStringLiteral("+ 添加拆分段"), splitBox_);
        studio::applyButtonVariant(addPartBtn, "outline");
        addPartBtn->setFixedHeight(28);
        spRow->addWidget(splitDelimEdit_);
        spRow->addWidget(addPartBtn);
        spLay->addLayout(spRow);
        splitPartsTable_ = new QTableWidget(0, 2, splitBox_);
        styleStepTable(splitPartsTable_);
        splitPartsTable_->setHorizontalHeaderLabels(
            {QStringLiteral("段序号 (1 起始)"), QStringLiteral("输出列名")});
        splitPartsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        splitPartsTable_->horizontalHeader()->setStretchLastSection(true);
        splitPartsTable_->setMaximumHeight(110);
        spLay->addWidget(splitPartsTable_);
        rightLay_->addWidget(splitBox_);

        // JsonExtract
        jsonExtractBox_ = new QWidget(rightBox_);
        auto* jxForm = new QFormLayout(jsonExtractBox_);
        jxForm->setContentsMargins(0, 0, 0, 0);
        jxForm->setVerticalSpacing(6);
        jsonPathEdit_ = new QLineEdit(jsonExtractBox_);
        jsonPathEdit_->setFixedHeight(28);
        jsonPathEdit_->setPlaceholderText(QStringLiteral("$.user.name 或 items[1].price"));
        jsonOutColEdit_ = new QLineEdit(jsonExtractBox_);
        jsonOutColEdit_->setFixedHeight(28);
        jsonOutColEdit_->setPlaceholderText(QStringLiteral("可选新列名（留空则原地替换）"));
        jsonAsStringCheck_ = new QCheckBox(
            QStringLiteral("按文本提取 (json_extract_string；不勾选则返回 JSON)"), jsonExtractBox_);
        jsonAsStringCheck_->setChecked(true);
        jxForm->addRow(makeSectionCaption(QStringLiteral("提取路径"), jsonExtractBox_), jsonPathEdit_);
        jxForm->addRow(makeSectionCaption(QStringLiteral("输出列名"), jsonExtractBox_), jsonOutColEdit_);
        jxForm->addRow(QString(), jsonAsStringCheck_);
        rightLay_->addWidget(jsonExtractBox_);

        // DateTrunc
        dateTruncBox_ = new QWidget(rightBox_);
        auto* dtForm = new QFormLayout(dateTruncBox_);
        dtForm->setContentsMargins(0, 0, 0, 0);
        dtForm->setVerticalSpacing(6);
        dateTruncUnitCombo_ = new QComboBox(dateTruncBox_);
        dateTruncUnitCombo_->setFixedHeight(28);
        dateTruncUnitCombo_->addItem(QStringLiteral("年 (year)"), QStringLiteral("year"));
        dateTruncUnitCombo_->addItem(QStringLiteral("季度 (quarter)"), QStringLiteral("quarter"));
        dateTruncUnitCombo_->addItem(QStringLiteral("月 (month)"), QStringLiteral("month"));
        dateTruncUnitCombo_->addItem(QStringLiteral("周 (week)"), QStringLiteral("week"));
        dateTruncUnitCombo_->addItem(QStringLiteral("日 (day)"), QStringLiteral("day"));
        dateTruncUnitCombo_->addItem(QStringLiteral("小时 (hour)"), QStringLiteral("hour"));
        dateTruncUnitCombo_->addItem(QStringLiteral("分钟 (minute)"), QStringLiteral("minute"));
        dateTruncUnitCombo_->addItem(QStringLiteral("秒 (second)"), QStringLiteral("second"));
        dateTruncUnitCombo_->setCurrentIndex(4);
        dateTruncOutColEdit_ = new QLineEdit(dateTruncBox_);
        dateTruncOutColEdit_->setFixedHeight(28);
        dateTruncOutColEdit_->setPlaceholderText(QStringLiteral("可选新列名（留空则原地替换）"));
        dtForm->addRow(makeSectionCaption(QStringLiteral("截断粒度"), dateTruncBox_), dateTruncUnitCombo_);
        dtForm->addRow(makeSectionCaption(QStringLiteral("输出列名"), dateTruncBox_), dateTruncOutColEdit_);
        rightLay_->addWidget(dateTruncBox_);

        // FillFromColumn
        fillFromColBox_ = new QWidget(rightBox_);
        auto* ffcForm = new QFormLayout(fillFromColBox_);
        ffcForm->setContentsMargins(0, 0, 0, 0);
        fallbackColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, fillFromColBox_);
        ffcForm->addRow(makeSectionCaption(QStringLiteral("后备列"), fillFromColBox_), fallbackColCombo_);
        rightLay_->addWidget(fillFromColBox_);

        rightLay_->addStretch(1);

        // Dual layout containers
        splitter_ = new QSplitter(Qt::Horizontal, body_);
        drawerStack_ = new QStackedWidget(body_);
        drawerRightScroll_ = makeStepScrollArea(drawerStack_);
        drawerLeftScroll_ = makeStepScrollArea(drawerStack_);
        drawerStack_->addWidget(drawerRightScroll_);
        drawerStack_->addWidget(drawerLeftScroll_);
        bodyLay_->addWidget(splitter_, 1);
        bodyLay_->addWidget(drawerStack_, 1);

        connect(drawerTabBar_, &AurryTabBar::currentChanged, drawerStack_,
                &QStackedWidget::setCurrentIndex);

        auto markChanged = [this]() {
            if (!initializing_) setDirty(true);
        };

        connect(labelEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(colList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });
        connect(keepOnlySelectedCheck_, &QCheckBox::toggled, this, [markChanged](bool) { markChanged(); });

        connect(upBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = colList_->currentRow();
            if (r > 0) {
                auto* it = colList_->takeItem(r);
                colList_->insertItem(r - 1, it);
                colList_->setCurrentRow(r - 1);
                keepOnlySelectedCheck_->setChecked(true);
                markChanged();
            }
        });
        connect(dnBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = colList_->currentRow();
            if (r >= 0 && r + 1 < colList_->count()) {
                auto* it = colList_->takeItem(r);
                colList_->insertItem(r + 1, it);
                colList_->setCurrentRow(r + 1);
                keepOnlySelectedCheck_->setChecked(true);
                markChanged();
            }
        });
        connect(allBtn, &QPushButton::clicked, this, [this, markChanged]() {
            for (int i = 0; i < colList_->count(); ++i) colList_->item(i)->setCheckState(Qt::Checked);
            markChanged();
        });
        connect(noneBtn, &QPushButton::clicked, this, [this, markChanged]() {
            for (int i = 0; i < colList_->count(); ++i) colList_->item(i)->setCheckState(Qt::Unchecked);
            markChanged();
        });

        connect(addActBtn, &QPushButton::clicked, this, [this, markChanged]() {
            saveActionEditorToSelection();
            ColumnAction a;
            a.op = ColumnActionKind::Cast;
            if (!ctx_.inputColumns.empty()) a.column = ctx_.inputColumns.front().name;
            a.target_type = "VARCHAR";
            a.safe_try_cast = true;
            actions_.push_back(std::move(a));
            actionList_->addItem(QStringLiteral("%1 · %2")
                                     .arg(studio::columnActionLabelZh(actions_.back().op),
                                          studio::toQ(actions_.back().column)));
            actionList_->setCurrentRow(static_cast<int>(actions_.size()) - 1);
            markChanged();
        });
        connect(delActBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = actionList_->currentRow();
            if (r < 0 || static_cast<size_t>(r) >= actions_.size()) return;
            actions_.erase(actions_.begin() + r);
            delete actionList_->takeItem(r);
            currentActionIdx_ = -1;
            if (!actions_.empty()) {
                actionList_->setCurrentRow(std::min(r, static_cast<int>(actions_.size()) - 1));
            } else {
                syncActionEditorFromSelection(-1);
            }
            markChanged();
        });
        connect(addPartBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = splitPartsTable_->rowCount();
            splitPartsTable_->insertRow(r);
            splitPartsTable_->setItem(r, 0, new QTableWidgetItem(QString::number(r + 1)));
            splitPartsTable_->setItem(r, 1, new QTableWidgetItem(QStringLiteral("part_%1").arg(r + 1)));
            saveActionEditorToSelection();
            markChanged();
        });
        connect(splitPartsTable_, &QTableWidget::itemChanged, this, [this, markChanged](QTableWidgetItem*) {
            if (!loadingAction_) {
                saveActionEditorToSelection();
                markChanged();
            }
        });
        connect(actionList_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (!loadingAction_) {
                saveActionEditorToSelection();
                syncActionEditorFromSelection(row);
            }
        });

        auto onFieldChanged = [this, markChanged]() {
            if (!loadingAction_) {
                updateActionFieldVisibility();
                saveActionEditorToSelection();
                markChanged();
            }
        };
        connect(actKindCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
        connect(actColCombo_, &QComboBox::currentTextChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(renameEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(castTypeCombo_, &QComboBox::currentTextChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(safeTryCastCheck_, &QCheckBox::toggled, this, [onFieldChanged](bool) { onFieldChanged(); });
        connect(cleanNumericCheck_, &QCheckBox::toggled, this, [onFieldChanged](bool) { onFieldChanged(); });
        connect(parseFormatCombo_, &QComboBox::currentTextChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(parseFormatCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
        connect(fillValEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(fillTypeCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
        connect(trimModeCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
        connect(regexPatEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(regexRepEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(regexGlobalCheck_, &QCheckBox::toggled, this, [onFieldChanged](bool) { onFieldChanged(); });
        connect(splitDelimEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(jsonPathEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(jsonOutColEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(jsonAsStringCheck_, &QCheckBox::toggled, this, [onFieldChanged](bool) { onFieldChanged(); });
        connect(dateTruncUnitCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
        connect(dateTruncOutColEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
        connect(fallbackColCombo_, &QComboBox::currentTextChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });

        applyLayoutMode();
        if (existing && std::holds_alternative<ColumnOpsSpec>(existing->spec)) {
            setSpec(std::get<ColumnOpsSpec>(existing->spec));
        } else {
            setSpec(ColumnOpsSpec{});
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::ColumnOps; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("列管理与清洗"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("勾选显示列、调整列序，或串联重命名、类型转换与正则清洗动作");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override {
        return labelEdit_ ? labelEdit_->text() : QString();
    }
    void setStepLabelText(const QString& label) override {
        if (!labelEdit_) return;
        const QSignalBlocker b(labelEdit_);
        labelEdit_->setText(label);
    }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("共 %1 个输入列 · 非破坏性列管理与清洗").arg(ctx_.inputColumns.size());
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 460; }

    void setInlineNameVisible(bool visible) {
        externalNameManaged_ = !visible;
        if (inlineNameBar_) {
            inlineNameBar_->setVisible(visible && layoutMode_ == EditorLayoutMode::SideDrawer);
        }
    }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (layoutMode_ == EditorLayoutMode::SideDrawer && drawerStack_->currentIndex() == 1) {
            if (colList_) colList_->setFocus(Qt::OtherFocusReason);
            return;
        }
        if (currentActionIdx_ >= 0 && static_cast<size_t>(currentActionIdx_) < actions_.size()) {
            switch (actions_[static_cast<size_t>(currentActionIdx_)].op) {
                case ColumnActionKind::Rename:
                    if (renameEdit_) { renameEdit_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::Cast:
                    if (castTypeCombo_) { castTypeCombo_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::FillNull:
                    if (fillValEdit_) { fillValEdit_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::RegexReplace:
                    if (regexPatEdit_) { regexPatEdit_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::Split:
                    if (splitDelimEdit_) { splitDelimEdit_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::JsonExtract:
                    if (jsonPathEdit_) { jsonPathEdit_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::DateTrunc:
                    if (dateTruncUnitCombo_) { dateTruncUnitCombo_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                case ColumnActionKind::FillFromColumn:
                    if (fallbackColCombo_) { fallbackColCombo_->setFocus(Qt::OtherFocusReason); return; }
                    break;
                default:
                    break;
            }
        }
        if (actKindCombo_ && actKindCombo_->isEnabled()) {
            actKindCombo_->setFocus(Qt::OtherFocusReason);
        } else if (colList_) {
            colList_->setFocus(Qt::OtherFocusReason);
        }
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<ColumnOpsSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const ColumnOpsSpec& spec) {
        initializing_ = true;
        {
            const QSignalBlocker b(colList_);
            colList_->clear();
            const bool hasSelected = !spec.selected_columns.empty();
            keepOnlySelectedCheck_->setChecked(hasSelected);
            std::set<std::string> hiddenSet(spec.hidden_columns.begin(), spec.hidden_columns.end());
            std::set<std::string> added;

            if (hasSelected) {
                for (const auto& c : spec.selected_columns) {
                    auto* it = new QListWidgetItem(studio::toQ(c), colList_);
                    it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                    it->setCheckState(Qt::Checked);
                    added.insert(c);
                }
            }
            for (const auto& c : ctx_.inputColumns) {
                if (added.contains(c.name)) continue;
                auto* it = new QListWidgetItem(studio::toQ(c.name), colList_);
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                bool checked = hasSelected ? false : !hiddenSet.contains(c.name);
                it->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            }
        }

        actions_ = spec.actions;
        loadingAction_ = true;
        actionList_->clear();
        for (const auto& a : actions_) {
            actionList_->addItem(
                QStringLiteral("%1 · %2").arg(studio::columnActionLabelZh(a.op), studio::toQ(a.column)));
        }
        loadingAction_ = false;
        if (!actions_.empty()) {
            actionList_->setCurrentRow(0);
            syncActionEditorFromSelection(0);
        } else {
            syncActionEditorFromSelection(-1);
        }

        if (layoutMode_ == EditorLayoutMode::SideDrawer) {
            const bool hasOnlySelection = actions_.empty() &&
                                          (!spec.selected_columns.empty() || !spec.hidden_columns.empty());
            const int tabIdx = hasOnlySelection ? 1 : 0;
            drawerTabBar_->setCurrentIndex(tabIdx, false);
            drawerStack_->setCurrentIndex(tabIdx);
        }

        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        const_cast<ColumnOpsStepEditor*>(this)->saveActionEditorToSelection();
        ColumnOpsSpec spec;
        if (keepOnlySelectedCheck_->isChecked()) {
            spec.selected_columns = checkedItemsFromList(colList_);
        } else {
            for (int i = 0; i < colList_->count(); ++i) {
                if (colList_->item(i)->checkState() == Qt::Unchecked) {
                    spec.hidden_columns.push_back(studio::toStd(colList_->item(i)->text()));
                }
            }
        }
        spec.actions = actions_;

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::ColumnOps;
        step.label = studio::toStd(labelEdit_->text().trimmed());
        if (step.label.empty()) step.label = "列管理与清洗";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

private:
    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        inlineNameBar_->setVisible(isDrawer && !externalNameManaged_);
        drawerTabStrip_->setVisible(isDrawer);

        // Detach panes safely from previous container
        if (drawerRightScroll_->widget() == rightBox_) drawerRightScroll_->takeWidget();
        if (drawerLeftScroll_->widget() == leftBox_) drawerLeftScroll_->takeWidget();

        if (isDrawer) {
            bodyLay_->setContentsMargins(0, 0, 0, 0);
            leftBox_->setProperty("stepPane", QStringLiteral("flush"));
            rightBox_->setProperty("stepPane", QStringLiteral("flush"));
            leftLay_->setContentsMargins(16, 12, 16, 12);
            rightLay_->setContentsMargins(16, 12, 16, 12);
            drawerRightScroll_->setWidget(rightBox_);
            drawerLeftScroll_->setWidget(leftBox_);
            splitter_->setVisible(false);
            drawerStack_->setVisible(true);
            const int tabIdx = (actions_.empty() && keepOnlySelectedCheck_->isChecked()) ? 1 : 0;
            drawerTabBar_->setCurrentIndex(tabIdx, false);
            drawerStack_->setCurrentIndex(tabIdx);
        } else {
            bodyLay_->setContentsMargins(20, 14, 20, 12);
            leftBox_->setProperty("stepPane", true);
            rightBox_->setProperty("stepPane", true);
            leftLay_->setContentsMargins(12, 10, 12, 10);
            rightLay_->setContentsMargins(12, 10, 12, 10);
            leftBox_->setParent(splitter_);
            rightBox_->setParent(splitter_);
            splitter_->addWidget(leftBox_);
            splitter_->addWidget(rightBox_);
            splitter_->setStretchFactor(0, 2);
            splitter_->setStretchFactor(1, 3);
            drawerStack_->setVisible(false);
            splitter_->setVisible(true);
            leftBox_->show();
            rightBox_->show();
        }
        studio::polishWidget(leftBox_);
        studio::polishWidget(rightBox_);
    }

    void applyTheme() {
        setStyleSheet(buildStepEditorQss());
        update();
    }

    void syncActionEditorFromSelection(int row) {
        loadingAction_ = true;
        currentActionIdx_ = row;
        const bool valid = (row >= 0 && static_cast<size_t>(row) < actions_.size());
        actKindCombo_->setEnabled(valid);
        actColCombo_->setEnabled(valid);
        renameBox_->setEnabled(valid);
        castBox_->setEnabled(valid);
        fillBox_->setEnabled(valid);
        trimBox_->setEnabled(valid);
        regexBox_->setEnabled(valid);
        splitBox_->setEnabled(valid);
        jsonExtractBox_->setEnabled(valid);
        dateTruncBox_->setEnabled(valid);
        fillFromColBox_->setEnabled(valid);

        if (valid) {
            const auto& a = actions_[static_cast<size_t>(row)];
            actKindCombo_->setCurrentIndex(static_cast<int>(a.op));
            actColCombo_->setCurrentText(studio::toQ(a.column));
            renameEdit_->setText(studio::toQ(a.new_name));
            castTypeCombo_->setCurrentText(studio::toQ(a.target_type));
            safeTryCastCheck_->setChecked(a.safe_try_cast);
            cleanNumericCheck_->setChecked(a.clean_numeric);
            const QString pfQ = studio::toQ(a.parse_format);
            if (pfQ.isEmpty()) {
                parseFormatCombo_->setCurrentIndex(0);
            } else {
                int pfIdx = parseFormatCombo_->findData(pfQ);
                if (pfIdx >= 0) {
                    parseFormatCombo_->setCurrentIndex(pfIdx);
                } else {
                    parseFormatCombo_->setCurrentText(pfQ);
                }
            }
            fillValEdit_->setText(studio::toQ(a.fill_value));
            int fIdx = fillTypeCombo_->findData(studio::toQ(a.value_type));
            if (fIdx >= 0) fillTypeCombo_->setCurrentIndex(fIdx);
            int tIdx = trimModeCombo_->findData(studio::toQ(a.trim_mode));
            if (tIdx >= 0) trimModeCombo_->setCurrentIndex(tIdx);
            regexPatEdit_->setText(studio::toQ(a.pattern));
            regexRepEdit_->setText(studio::toQ(a.replacement));
            regexGlobalCheck_->setChecked(a.regex_global);
            splitDelimEdit_->setText(studio::toQ(a.delimiter));
            splitPartsTable_->setRowCount(0);
            for (const auto& pt : a.parts) {
                int r = splitPartsTable_->rowCount();
                splitPartsTable_->insertRow(r);
                splitPartsTable_->setItem(r, 0, new QTableWidgetItem(QString::number(pt.index)));
                splitPartsTable_->setItem(r, 1, new QTableWidgetItem(studio::toQ(pt.output_column)));
            }
            jsonPathEdit_->setText(studio::toQ(a.json_path));
            jsonAsStringCheck_->setChecked(a.json_extract_as_string);
            jsonOutColEdit_->setText(a.op == ColumnActionKind::JsonExtract ? studio::toQ(a.output_column) : QString());
            int dtIdx = dateTruncUnitCombo_->findData(studio::toQ(a.date_trunc_unit).toLower());
            if (dtIdx >= 0) dateTruncUnitCombo_->setCurrentIndex(dtIdx);
            dateTruncOutColEdit_->setText(a.op == ColumnActionKind::DateTrunc ? studio::toQ(a.output_column) : QString());
            if (!a.fallback_column.empty()) {
                fallbackColCombo_->setCurrentText(studio::toQ(a.fallback_column));
            }
        }
        updateActionFieldVisibility();
        loadingAction_ = false;
    }

    void saveActionEditorToSelection() {
        if (currentActionIdx_ < 0 || static_cast<size_t>(currentActionIdx_) >= actions_.size()) return;
        auto& a = actions_[static_cast<size_t>(currentActionIdx_)];
        a.op = static_cast<ColumnActionKind>(actKindCombo_->currentData().toInt());
        a.column = studio::toStd(actColCombo_->currentText().trimmed());
        a.new_name = studio::toStd(renameEdit_->text().trimmed());
        a.target_type = studio::toStd(castTypeCombo_->currentText().trimmed());
        a.safe_try_cast = safeTryCastCheck_->isChecked();
        a.clean_numeric = cleanNumericCheck_->isChecked();
        {
            const QString curText = parseFormatCombo_->currentText().trimmed();
            const int curIdx = parseFormatCombo_->currentIndex();
            if (curIdx >= 0 && curText == parseFormatCombo_->itemText(curIdx)) {
                a.parse_format = studio::toStd(parseFormatCombo_->itemData(curIdx).toString().trimmed());
            } else if (curText == QStringLiteral("自动解析")) {
                a.parse_format.clear();
            } else {
                a.parse_format = studio::toStd(curText);
            }
        }
        a.fill_value = studio::toStd(fillValEdit_->text());
        a.value_type = studio::toStd(fillTypeCombo_->currentData().toString());
        a.trim_mode = studio::toStd(trimModeCombo_->currentData().toString());
        a.pattern = studio::toStd(regexPatEdit_->text());
        a.replacement = studio::toStd(regexRepEdit_->text());
        a.regex_global = regexGlobalCheck_->isChecked();
        a.delimiter = studio::toStd(splitDelimEdit_->text());
        a.parts.clear();
        for (int r = 0; r < splitPartsTable_->rowCount(); ++r) {
            auto* idxIt = splitPartsTable_->item(r, 0);
            auto* colIt = splitPartsTable_->item(r, 1);
            if (!colIt || colIt->text().trimmed().isEmpty()) continue;
            int32_t idx = idxIt ? std::max(1, idxIt->text().toInt()) : (r + 1);
            a.parts.push_back(SplitPartSpec{idx, studio::toStd(colIt->text().trimmed())});
        }
        a.json_path = studio::toStd(jsonPathEdit_->text().trimmed());
        a.json_extract_as_string = jsonAsStringCheck_->isChecked();
        a.date_trunc_unit = studio::toStd(dateTruncUnitCombo_->currentData().toString());
        if (a.op == ColumnActionKind::JsonExtract) {
            a.output_column = studio::toStd(jsonOutColEdit_->text().trimmed());
        } else if (a.op == ColumnActionKind::DateTrunc) {
            a.output_column = studio::toStd(dateTruncOutColEdit_->text().trimmed());
        } else {
            a.output_column.clear();
        }
        a.fallback_column = studio::toStd(fallbackColCombo_->currentText().trimmed());
        if (auto* it = actionList_->item(currentActionIdx_)) {
            it->setText(
                QStringLiteral("%1 · %2").arg(studio::columnActionLabelZh(a.op), studio::toQ(a.column)));
        }
    }

    void updateActionFieldVisibility() {
        const auto k = static_cast<ColumnActionKind>(actKindCombo_->currentData().toInt());
        renameBox_->setVisible(k == ColumnActionKind::Rename);
        castBox_->setVisible(k == ColumnActionKind::Cast);
        fillBox_->setVisible(k == ColumnActionKind::FillNull);
        trimBox_->setVisible(k == ColumnActionKind::Trim);
        regexBox_->setVisible(k == ColumnActionKind::RegexReplace);
        splitBox_->setVisible(k == ColumnActionKind::Split);
        jsonExtractBox_->setVisible(k == ColumnActionKind::JsonExtract);
        dateTruncBox_->setVisible(k == ColumnActionKind::DateTrunc);
        fillFromColBox_->setVisible(k == ColumnActionKind::FillFromColumn);

        if (k == ColumnActionKind::Cast) {
            const QString dt = castTypeCombo_->currentText().trimmed().toUpper();
            const bool isNum = dt.startsWith(QStringLiteral("DECIMAL")) ||
                               dt.startsWith(QStringLiteral("NUMERIC")) ||
                               dt.startsWith(QStringLiteral("DOUBLE")) ||
                               dt.startsWith(QStringLiteral("FLOAT")) ||
                               dt.startsWith(QStringLiteral("BIGINT")) ||
                               dt.startsWith(QStringLiteral("INT")) ||
                               dt.startsWith(QStringLiteral("HUGEINT"));
            const bool isDate = dt.startsWith(QStringLiteral("DATE")) ||
                                dt.startsWith(QStringLiteral("TIMESTAMP"));
            cleanNumericCheck_->setVisible(isNum);
            parseFormatLabel_->setVisible(isDate);
            parseFormatCombo_->setVisible(isDate);
        }
    }

    StepEditorContext ctx_;
    std::string stepId_;
    std::vector<ColumnAction> actions_;
    int currentActionIdx_ = -1;
    bool loadingAction_ = false;
    bool initializing_ = true;
    bool externalNameManaged_ = false;

    QWidget* inlineNameBar_ = nullptr;
    QLineEdit* labelEdit_ = nullptr;
    QWidget* drawerTabStrip_ = nullptr;
    AurryTabBar* drawerTabBar_ = nullptr;
    QWidget* body_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QSplitter* splitter_ = nullptr;
    QStackedWidget* drawerStack_ = nullptr;
    QScrollArea* drawerRightScroll_ = nullptr;
    QScrollArea* drawerLeftScroll_ = nullptr;

    QFrame* leftBox_ = nullptr;
    QVBoxLayout* leftLay_ = nullptr;
    QFrame* rightBox_ = nullptr;
    QVBoxLayout* rightLay_ = nullptr;

    QListWidget* colList_ = nullptr;
    QCheckBox* keepOnlySelectedCheck_ = nullptr;
    QListWidget* actionList_ = nullptr;

    QComboBox* actKindCombo_ = nullptr;
    QComboBox* actColCombo_ = nullptr;
    QWidget* renameBox_ = nullptr;
    QLineEdit* renameEdit_ = nullptr;
    QWidget* castBox_ = nullptr;
    QComboBox* castTypeCombo_ = nullptr;
    QCheckBox* safeTryCastCheck_ = nullptr;
    QCheckBox* cleanNumericCheck_ = nullptr;
    QLabel* parseFormatLabel_ = nullptr;
    QComboBox* parseFormatCombo_ = nullptr;
    QWidget* fillBox_ = nullptr;
    QLineEdit* fillValEdit_ = nullptr;
    QComboBox* fillTypeCombo_ = nullptr;
    QWidget* trimBox_ = nullptr;
    QComboBox* trimModeCombo_ = nullptr;
    QWidget* regexBox_ = nullptr;
    QLineEdit* regexPatEdit_ = nullptr;
    QLineEdit* regexRepEdit_ = nullptr;
    QCheckBox* regexGlobalCheck_ = nullptr;
    QWidget* splitBox_ = nullptr;
    QLineEdit* splitDelimEdit_ = nullptr;
    QTableWidget* splitPartsTable_ = nullptr;
    QWidget* jsonExtractBox_ = nullptr;
    QLineEdit* jsonPathEdit_ = nullptr;
    QLineEdit* jsonOutColEdit_ = nullptr;
    QCheckBox* jsonAsStringCheck_ = nullptr;
    QWidget* dateTruncBox_ = nullptr;
    QComboBox* dateTruncUnitCombo_ = nullptr;
    QLineEdit* dateTruncOutColEdit_ = nullptr;
    QWidget* fillFromColBox_ = nullptr;
    QComboBox* fallbackColCombo_ = nullptr;
};

// ============================================================================
// (2) FilterStepEditor — Dual-Host + Hairline 2-Line Rows + Anchored IN Popover
// ============================================================================

class FilterStepEditor final : public StepEditorWidget {
public:
    FilterStepEditor(const StepEditorContext& ctx,
                     const PipelineStep* existing,
                     EditorLayoutMode mode,
                     QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        inlineNameBar_ = makeInlineNameBar(
            labelEdit_,
            existing ? studio::toQ(existing->label) : QStringLiteral("条件筛选"),
            this);
        rootLay->addWidget(inlineNameBar_);

        auto* body = new QWidget(this);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(mode == EditorLayoutMode::SideDrawer ? 16 : 20, 10,
                                     mode == EditorLayoutMode::SideDrawer ? 16 : 20, 12);
        bodyLay_->setSpacing(8);

        auto* topActionRow = new QHBoxLayout();
        topActionRow->setContentsMargins(0, 0, 0, 0);
        topActionRow->setSpacing(6);
        auto* hintLbl = makeSectionCaption(QStringLiteral("筛选条件树"), body);
        pasteInBtn_ = new QPushButton(QStringLiteral("剪贴板新建 IN"), body);
        studio::applyButtonVariant(pasteInBtn_, "ghost");
        pasteInBtn_->setFixedHeight(26);
        pasteInBtn_->setCursor(Qt::PointingHandCursor);
        topActionRow->addWidget(hintLbl);
        topActionRow->addStretch(1);
        topActionRow->addWidget(pasteInBtn_);
        bodyLay_->addLayout(topActionRow);

        // Place summaryStrip_ directly below treeWidget_ inside the scroll flow (eliminates 340px vertical void!)
        auto* scroll = makeStepScrollArea(body);
        auto* scrollHost = new QWidget(scroll);
        scrollHost->setObjectName(QStringLiteral("filterScrollHost"));
        scrollHost->setStyleSheet(
            QStringLiteral("QWidget#filterScrollHost { background: transparent; }"));
        auto* scrollHostLay = new QVBoxLayout(scrollHost);
        scrollHostLay->setContentsMargins(0, 0, 0, 0);
        scrollHostLay->setSpacing(10);

        treeWidget_ = new FilterTreeWidget(ctx_.inputColumns, scrollHost, mode);
        scrollHostLay->addWidget(treeWidget_);

        summaryStrip_ = new QFrame(scrollHost);
        summaryStrip_->setObjectName(QStringLiteral("filterSummaryStrip"));
        summaryStrip_->setMinimumHeight(34);
        auto* sumLay = new QHBoxLayout(summaryStrip_);
        sumLay->setContentsMargins(12, 7, 12, 7);
        sumLay->setSpacing(8);

        summaryIcon_ = new QLabel(summaryStrip_);
        summaryIcon_->setFixedSize(14, 14);
        summaryLabel_ = new QLabel(summaryStrip_);
        summaryLabel_->setFont(ThemeManager::instance().monoFont(12.0, false));
        summaryLabel_->setWordWrap(true);

        sumLay->addWidget(summaryIcon_, 0, Qt::AlignVCenter);
        sumLay->addWidget(summaryLabel_, 1, Qt::AlignVCenter);
        scrollHostLay->addWidget(summaryStrip_);
        scrollHostLay->addStretch(1);

        scroll->setWidget(scrollHost);
        bodyLay_->addWidget(scroll, 1);

        rootLay->addWidget(body, 1);

        connect(labelEdit_, &QLineEdit::textChanged, this, [this](const QString&) {
            if (!initializing_) setDirty(true);
        });
        connect(treeWidget_, &FilterTreeWidget::filterChanged, this, [this]() {
            refreshLiveSummary();
            if (!initializing_) setDirty(true);
        });
        connect(pasteInBtn_, &QPushButton::clicked, this, [this]() {
            FilterNode cond;
            cond.is_group = false;
            if (!ctx_.inputColumns.empty()) cond.column = ctx_.inputColumns.front().name;
            cond.op = FilterOp::InList;
            cond.value_type = "text";
            if (auto* cb = QApplication::clipboard()) {
                for (const QString& v : parsePastedListValues(cb->text())) {
                    cond.values.push_back(studio::toStd(v));
                }
            }
            treeWidget_->addConditionRow(cond);
            if (!initializing_) setDirty(true);
        });

        applyLayoutMode();
        if (existing && std::holds_alternative<FilterSpec>(existing->spec)) {
            setSpec(std::get<FilterSpec>(existing->spec));
        } else {
            FilterSpec def;
            if (!ctx_.inputColumns.empty()) {
                FilterNode cond = FilterNode::make_condition(
                    ctx_.inputColumns.front().name, FilterOp::Eq, "",
                    studio::toStd(studio::valueTypeFromCategory(ctx_.inputColumns.front().category)));
                def.root.children.push_back(std::move(cond));
            }
            setSpec(def);
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::Filter; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("条件筛选"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("构建 AND / OR / NOT 递归逻辑组，支持按列对比与剪贴板批量 IN 粘贴");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override {
        return labelEdit_ ? labelEdit_->text() : QString();
    }
    void setStepLabelText(const QString& label) override {
        if (!labelEdit_) return;
        const QSignalBlocker b(labelEdit_);
        labelEdit_->setText(label);
    }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("支持 20 种比较操作符 · Col 按列对比 · Aa 区分大小写");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 460; }

    void setInlineNameVisible(bool visible) {
        externalNameManaged_ = !visible;
        if (inlineNameBar_) {
            inlineNameBar_->setVisible(visible && layoutMode_ == EditorLayoutMode::SideDrawer);
        }
    }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (treeWidget_) treeWidget_->focusFirstInput();
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<FilterSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const FilterSpec& spec) {
        initializing_ = true;
        treeWidget_->setFilterNode(spec.root);
        refreshLiveSummary();
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] QString liveSummaryText() const override {
        return summaryLabel_ ? summaryLabel_->text() : QString();
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        FilterSpec spec;
        spec.root = treeWidget_->filterNode();

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::Filter;
        step.label = studio::toStd(labelEdit_->text().trimmed());
        if (step.label.empty()) step.label = "条件筛选";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

private:
    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        inlineNameBar_->setVisible(isDrawer && !externalNameManaged_);
        bodyLay_->setContentsMargins(isDrawer ? 16 : 20, 10, isDrawer ? 16 : 20, 12);
        if (treeWidget_) {
            const bool prevInit = initializing_;
            initializing_ = true;
            treeWidget_->setLayoutMode(layoutMode_);
            initializing_ = prevInit;
        }
    }

    void refreshLiveSummary() {
        if (!summaryLabel_ || !treeWidget_) return;
        const FilterNode root = treeWidget_->filterNode();
        const QString summary = studio::summarizeFilterNode(root);
        summaryLabel_->setText(QStringLiteral("筛选摘要：%1").arg(summary));
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        setStyleSheet(buildStepEditorQss());
        if (summaryIcon_) {
            summaryIcon_->setPixmap(renderIconPixmap(IconId::Filter, p.text_muted, 13, 1.55));
        }
        if (summaryLabel_) {
            summaryLabel_->setStyleSheet(
                QStringLiteral("color: %1; font-size: 12px; background: transparent;")
                    .arg(p.text_secondary.name()));
        }
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    bool initializing_ = true;
    bool externalNameManaged_ = false;

    QWidget* inlineNameBar_ = nullptr;
    QLineEdit* labelEdit_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QPushButton* pasteInBtn_ = nullptr;
    FilterTreeWidget* treeWidget_ = nullptr;
    QFrame* summaryStrip_ = nullptr;
    QLabel* summaryIcon_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
};

// ============================================================================
// (3) ComputeWindowStepEditor — Dual-Host + In-Editor Stacked CASE WHEN Sub-Page
// (In-editor stacked sub-page — zero double-nested modal!)
// ============================================================================

class ComputeWindowStepEditor final : public StepEditorWidget {
public:
    ComputeWindowStepEditor(const StepEditorContext& ctx,
                            const PipelineStep* existing,
                            EditorLayoutMode mode,
                            QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        outerStack_ = new QStackedWidget(this);
        rootLay->addWidget(outerStack_, 1);

        // -------------------- Page 0: Main Compute/Window Editor --------------------
        auto* mainPage = new QWidget(outerStack_);
        auto* mainLay = new QVBoxLayout(mainPage);
        mainLay->setContentsMargins(0, 0, 0, 0);
        mainLay->setSpacing(0);

        modeHeader_ = makeResponsiveModeHeader(
            {
                {QStringLiteral("公式表达式"), QString(), false},
                {QStringLiteral("条件分支 CASE WHEN"), QString(), false},
                {QStringLiteral("可视化窗口函数"), QString(), false},
            },
            {
                {QStringLiteral("公式表达式"), QString(), false},
                {QStringLiteral("条件分支 CASE"), QString(), false},
                {QStringLiteral("窗口函数"), QString(), false},
            },
            existing ? studio::toQ(existing->label) : QStringLiteral("派生与窗口计算"),
            mode,
            [this](const QString&) {
                if (!initializing_) setDirty(true);
            },
            mainPage);
        modeTabBar_ = modeHeader_.tabBar;
        mainLay->addWidget(modeHeader_.container);

        // SideDrawer 顶部紧凑水平派生列条（释放完整 448px 宽给公式/窗口）
        drawerItemBar_ = new QWidget(mainPage);
        drawerItemBar_->setObjectName(QStringLiteral("stepModeStrip"));
        drawerItemBar_->setFixedHeight(40);
        auto* dibLay = new QHBoxLayout(drawerItemBar_);
        dibLay->setContentsMargins(14, 4, 14, 4);
        dibLay->setSpacing(6);

        auto* drawerAddBtn = new QPushButton(QStringLiteral("+ 新增列"), drawerItemBar_);
        studio::applyButtonVariant(drawerAddBtn, "outline");
        drawerAddBtn->setFixedHeight(26);
        dibLay->addWidget(drawerAddBtn);

        auto* chipBarScroll = new QScrollArea(drawerItemBar_);
        chipBarScroll->setProperty("stepScroll", true);
        chipBarScroll->setWidgetResizable(true);
        chipBarScroll->setFrameShape(QFrame::NoFrame);
        chipBarScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        chipBarScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        chipBarScroll->setFixedHeight(32);
        drawerChipsHost_ = new QWidget(chipBarScroll);
        drawerChipsLay_ = new QHBoxLayout(drawerChipsHost_);
        drawerChipsLay_->setContentsMargins(0, 2, 0, 2);
        drawerChipsLay_->setSpacing(4);
        drawerChipsLay_->addStretch(1);
        chipBarScroll->setWidget(drawerChipsHost_);
        dibLay->addWidget(chipBarScroll, 1);

        auto* drawerDelBtn = new QPushButton(QStringLiteral("删除"), drawerItemBar_);
        studio::applyButtonVariant(drawerDelBtn, "ghost");
        drawerDelBtn->setFixedHeight(26);
        dibLay->addWidget(drawerDelBtn);
        mainLay->addWidget(drawerItemBar_);

        auto* body = new QWidget(mainPage);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(20, 12, 20, 12);
        bodyLay_->setSpacing(10);

        split_ = new QSplitter(Qt::Horizontal, body);

        // 左侧（FloatingSheet 模式）：派生列队列
        leftWidget_ = new QFrame(split_);
        leftWidget_->setProperty("stepPane", true);
        auto* lLay = new QVBoxLayout(leftWidget_);
        lLay->setContentsMargins(10, 10, 10, 10);
        lLay->setSpacing(8);
        lLay->addWidget(makeSectionCaption(QStringLiteral("派生列队列"), leftWidget_));

        itemList_ = new QListWidget(leftWidget_);
        styleStepList(itemList_);
        lLay->addWidget(itemList_, 1);

        auto* lBtns = new QHBoxLayout();
        lBtns->setSpacing(6);
        auto* addItemBtn = new QPushButton(QStringLiteral("+ 新增列"), leftWidget_);
        studio::applyButtonVariant(addItemBtn, "outline");
        addItemBtn->setFixedHeight(26);
        auto* delItemBtn = new QPushButton(QStringLiteral("删除"), leftWidget_);
        studio::applyButtonVariant(delItemBtn, "ghost");
        delItemBtn->setFixedHeight(26);
        lBtns->addWidget(addItemBtn);
        lBtns->addWidget(delItemBtn);
        lLay->addLayout(lBtns);

        // 右侧：单个派生列详情（包在 QScrollArea 中保证 480px 抽屉无截断）
        rightScroll_ = makeStepScrollArea(split_);
        rightWidget_ = new QWidget(rightScroll_);
        rightLay_ = new QVBoxLayout(rightWidget_);
        rightLay_->setContentsMargins(10, 0, 0, 0);
        rightLay_->setSpacing(10);

        auto* outRow = new QHBoxLayout();
        outRow->setSpacing(8);
        outColEdit_ = new QLineEdit(rightWidget_);
        outColEdit_->setFixedHeight(28);
        outColEdit_->setPlaceholderText(QStringLiteral("例如：净额 / 组内占比 / 累计金额"));
        overwriteCheck_ = new QCheckBox(QStringLiteral("覆盖同名原列"), rightWidget_);
        outRow->addWidget(makeSectionCaption(QStringLiteral("输出列名"), rightWidget_));
        outRow->addWidget(outColEdit_, 1);
        outRow->addWidget(overwriteCheck_);
        rightLay_->addLayout(outRow);

        modeStack_ = new QStackedWidget(rightWidget_);

        // Mode 0: 公式表达式 + 可点击列名芯片
        auto* exprPage = new QWidget(modeStack_);
        auto* eLay = new QVBoxLayout(exprPage);
        eLay->setContentsMargins(0, 0, 0, 0);
        eLay->setSpacing(8);
        eLay->addWidget(makeSectionCaption(QStringLiteral("点击列名芯片快速插入公式表达式"), exprPage));

        auto* chipScroll = new QScrollArea(exprPage);
        chipScroll->setProperty("stepScroll", true);
        chipScroll->setWidgetResizable(true);
        chipScroll->setFixedHeight(38);
        chipScroll->setFrameShape(QFrame::NoFrame);
        chipScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* chipHost = new QWidget(chipScroll);
        auto* chipRow = new QHBoxLayout(chipHost);
        chipRow->setContentsMargins(0, 2, 0, 2);
        chipRow->setSpacing(6);
        for (const auto& col : ctx_.inputColumns) {
            auto* chip = new QPushButton(studio::toQ(col.name), chipHost);
            chip->setProperty("chip", true);
            chip->setFixedHeight(26);
            connect(chip, &QPushButton::clicked, this, [this, colName = col.name]() {
                if (exprEdit_) {
                    exprEdit_->insertPlainText(studio::toQ(quote_ident(colName)));
                    exprEdit_->setFocus(Qt::OtherFocusReason);
                }
            });
            chipRow->addWidget(chip);
        }
        chipRow->addStretch(1);
        chipScroll->setWidget(chipHost);
        eLay->addWidget(chipScroll);

        exprEdit_ = new QPlainTextEdit(exprPage);
        exprEdit_->setFont(ThemeManager::instance().codeFont(13));
        exprEdit_->setMinimumHeight(148);
        exprEdit_->setPlaceholderText(
            QStringLiteral("例如：\"amount\" - \"budget\" 或 ROUND(\"amount\" / NULLIF(\"qty\", 0), 2)"));
        eLay->addWidget(exprEdit_, 1);
        modeStack_->addWidget(exprPage);

        // Mode 1: CASE WHEN 分支
        auto* casePage = new QWidget(modeStack_);
        auto* cLay = new QVBoxLayout(casePage);
        cLay->setContentsMargins(0, 0, 0, 0);
        cLay->setSpacing(8);
        auto* cHdr = new QHBoxLayout();
        cHdr->setSpacing(6);
        auto* addBranchBtn = new QPushButton(QStringLiteral("+ 添加分支"), casePage);
        auto* editBranchBtn = new QPushButton(QStringLiteral("编辑条件…"), casePage);
        auto* delBranchBtn = new QPushButton(QStringLiteral("删除"), casePage);
        studio::applyButtonVariant(addBranchBtn, "outline");
        studio::applyButtonVariant(editBranchBtn, "outline");
        studio::applyButtonVariant(delBranchBtn, "ghost");
        for (auto* b : {addBranchBtn, editBranchBtn, delBranchBtn}) b->setFixedHeight(26);
        cHdr->addWidget(addBranchBtn);
        cHdr->addWidget(editBranchBtn);
        cHdr->addWidget(delBranchBtn);
        cHdr->addStretch(1);
        cLay->addLayout(cHdr);

        caseTable_ = new QTableWidget(0, 2, casePage);
        caseTable_->setObjectName(QStringLiteral("caseBranchesTable"));
        styleStepTable(caseTable_);
        caseTable_->setMinimumHeight(140);
        caseTable_->setHorizontalHeaderLabels(
            {QStringLiteral("WHEN 条件摘要"), QStringLiteral("THEN 返回表达式")});
        caseTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        caseTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        cLay->addWidget(caseTable_, 1);

        auto* elseRow = new QHBoxLayout();
        elseRow->addWidget(makeSectionCaption(QStringLiteral("ELSE 默认值"), casePage));
        elseExprEdit_ = new QLineEdit(QStringLiteral("NULL"), casePage);
        elseExprEdit_->setFixedHeight(28);
        elseRow->addWidget(elseExprEdit_, 1);
        cLay->addLayout(elseRow);
        modeStack_->addWidget(casePage);

        // Mode 2: 可视化窗口函数（全部 15 个函数 + 实时 OVER 子句预览）
        auto* winPage = new QWidget(modeStack_);
        auto* wLay = new QVBoxLayout(winPage);
        wLay->setContentsMargins(0, 0, 0, 0);
        wLay->setSpacing(8);

        auto* wForm = new QFormLayout();
        wForm->setHorizontalSpacing(10);
        wForm->setVerticalSpacing(8);

        winFuncCombo_ = new QComboBox(winPage);
        winFuncCombo_->setFixedHeight(28);
        for (int i = 0; i <= static_cast<int>(WindowFunc::PctChange); ++i) {
            winFuncCombo_->addItem(studio::windowFuncLabelZh(static_cast<WindowFunc>(i)), i);
        }
        winTargetCombo_ = makeColumnCombo(ctx_.inputColumns, {}, winPage);

        auto* paramHost = new QWidget(winPage);
        auto* paramRow = new QHBoxLayout(paramHost);
        paramRow->setContentsMargins(0, 0, 0, 0);
        paramRow->setSpacing(6);
        ntileSpin_ = new QSpinBox(paramHost);
        ntileSpin_->setRange(2, 1000);
        ntileSpin_->setValue(4);
        ntileSpin_->setFixedHeight(28);
        offsetSpin_ = new QSpinBox(paramHost);
        offsetSpin_->setRange(1, 1000);
        offsetSpin_->setValue(1);
        offsetSpin_->setFixedHeight(28);
        defaultExprEdit_ = new QLineEdit(paramHost);
        defaultExprEdit_->setFixedHeight(28);
        defaultExprEdit_->setPlaceholderText(QStringLiteral("缺省值，如 0"));

        paramRow->addWidget(makeSectionCaption(QStringLiteral("桶数"), paramHost));
        paramRow->addWidget(ntileSpin_);
        paramRow->addWidget(makeSectionCaption(QStringLiteral("偏移"), paramHost));
        paramRow->addWidget(offsetSpin_);
        paramRow->addWidget(defaultExprEdit_, 1);

        frameCombo_ = new QComboBox(winPage);
        frameCombo_->setFixedHeight(28);
        frameCombo_->addItem(QStringLiteral("自动窗口帧"), static_cast<int>(WindowFrameMode::Auto));
        frameCombo_->addItem(QStringLiteral("首行至当前行 (UNBOUNDED PRECEDING TO CURRENT)"),
                             static_cast<int>(WindowFrameMode::UnboundedPrecedingToCurrent));
        frameCombo_->addItem(QStringLiteral("全分区范围 (UNBOUNDED PRECEDING TO FOLLOWING)"),
                             static_cast<int>(WindowFrameMode::UnboundedPrecedingToUnboundedFollowing));
        frameCombo_->addItem(QStringLiteral("自定义滚动行数 (ROWS BETWEEN N AND M)"),
                             static_cast<int>(WindowFrameMode::SlidingRows));
        frameCombo_->addItem(QStringLiteral("时间间隔范围 (RANGE BETWEEN INTERVAL)"),
                             static_cast<int>(WindowFrameMode::RangeInterval));

        slidingFrameRow_ = new QWidget(winPage);
        auto* sfOuter = new QVBoxLayout(slidingFrameRow_);
        sfOuter->setContentsMargins(0, 0, 0, 0);
        sfOuter->setSpacing(4);
        auto* sfRow = new QHBoxLayout();
        sfRow->setContentsMargins(0, 0, 0, 0);
        sfRow->setSpacing(6);
        framePrecedingSpin_ = new QSpinBox(slidingFrameRow_);
        framePrecedingSpin_->setRange(-1, 10000);
        framePrecedingSpin_->setSpecialValueText(QStringLiteral("不限"));
        framePrecedingSpin_->setValue(6);
        framePrecedingSpin_->setFixedHeight(28);
        frameFollowingSpin_ = new QSpinBox(slidingFrameRow_);
        frameFollowingSpin_->setRange(-1, 10000);
        frameFollowingSpin_->setSpecialValueText(QStringLiteral("不限"));
        frameFollowingSpin_->setValue(0);
        frameFollowingSpin_->setFixedHeight(28);
        sfRow->addWidget(makeSectionCaption(QStringLiteral("前 N 行"), slidingFrameRow_));
        sfRow->addWidget(framePrecedingSpin_);
        sfRow->addWidget(makeSectionCaption(QStringLiteral("后 M 行"), slidingFrameRow_));
        sfRow->addWidget(frameFollowingSpin_);
        sfRow->addStretch(1);
        sfOuter->addLayout(sfRow);
        auto* sfHint = new QLabel(QStringLiteral("0 = 当前行 · -1 = 不限（例：前 6 后 0 为 7 期滚动）"),
                                  slidingFrameRow_);
        sfHint->setProperty("muted", true);
        sfHint->setFont(ThemeManager::instance().captionFont(12));
        sfHint->setWordWrap(true);
        sfOuter->addWidget(sfHint);
        slidingFrameRow_->setVisible(false);

        rangeFrameRow_ = new QWidget(winPage);
        auto* rfOuter = new QVBoxLayout(rangeFrameRow_);
        rfOuter->setContentsMargins(0, 0, 0, 0);
        rfOuter->setSpacing(4);
        auto* rfRow = new QHBoxLayout();
        rfRow->setContentsMargins(0, 0, 0, 0);
        rfRow->setSpacing(6);
        rangePrecedingSpin_ = new QSpinBox(rangeFrameRow_);
        rangePrecedingSpin_->setRange(-1, 10000);
        rangePrecedingSpin_->setSpecialValueText(QStringLiteral("不限"));
        rangePrecedingSpin_->setValue(7);
        rangePrecedingSpin_->setFixedHeight(28);
        rangeFollowingSpin_ = new QSpinBox(rangeFrameRow_);
        rangeFollowingSpin_->setRange(-1, 10000);
        rangeFollowingSpin_->setSpecialValueText(QStringLiteral("不限"));
        rangeFollowingSpin_->setValue(0);
        rangeFollowingSpin_->setFixedHeight(28);
        rangeUnitCombo_ = new QComboBox(rangeFrameRow_);
        rangeUnitCombo_->setFixedHeight(28);
        rangeUnitCombo_->addItem(QStringLiteral("天 (DAY)"), QStringLiteral("DAY"));
        rangeUnitCombo_->addItem(QStringLiteral("周 (WEEK)"), QStringLiteral("WEEK"));
        rangeUnitCombo_->addItem(QStringLiteral("月 (MONTH)"), QStringLiteral("MONTH"));
        rangeUnitCombo_->addItem(QStringLiteral("季度 (QUARTER)"), QStringLiteral("QUARTER"));
        rangeUnitCombo_->addItem(QStringLiteral("年 (YEAR)"), QStringLiteral("YEAR"));
        rangeUnitCombo_->addItem(QStringLiteral("小时 (HOUR)"), QStringLiteral("HOUR"));
        rangeUnitCombo_->addItem(QStringLiteral("分钟 (MINUTE)"), QStringLiteral("MINUTE"));
        rangeUnitCombo_->addItem(QStringLiteral("秒 (SECOND)"), QStringLiteral("SECOND"));
        rfRow->addWidget(makeSectionCaption(QStringLiteral("前"), rangeFrameRow_));
        rfRow->addWidget(rangePrecedingSpin_);
        rfRow->addWidget(makeSectionCaption(QStringLiteral("后"), rangeFrameRow_));
        rfRow->addWidget(rangeFollowingSpin_);
        rfRow->addWidget(rangeUnitCombo_);
        rfRow->addStretch(1);
        rfOuter->addLayout(rfRow);
        auto* rfHint = new QLabel(QStringLiteral("需恰好 1 个日期/时间排序列 · 0 = 当前行 · -1 = 不限"),
                                  rangeFrameRow_);
        rfHint->setProperty("muted", true);
        rfHint->setFont(ThemeManager::instance().captionFont(12));
        rfHint->setWordWrap(true);
        rfOuter->addWidget(rfHint);
        rangeFrameRow_->setVisible(false);

        wForm->addRow(makeSectionCaption(QStringLiteral("窗口函数"), winPage), winFuncCombo_);
        wForm->addRow(makeSectionCaption(QStringLiteral("目标列"), winPage), winTargetCombo_);
        wForm->addRow(makeSectionCaption(QStringLiteral("参数"), winPage), paramHost);
        wForm->addRow(makeSectionCaption(QStringLiteral("窗口帧"), winPage), frameCombo_);
        wForm->addRow(QString(), slidingFrameRow_);
        wForm->addRow(QString(), rangeFrameRow_);
        wLay->addLayout(wForm);

        poLayout_ = new QBoxLayout(QBoxLayout::LeftToRight);
        poLayout_->setSpacing(10);
        auto* pCol = new QVBoxLayout();
        pCol->setSpacing(6);
        pCol->addWidget(makeSectionCaption(QStringLiteral("PARTITION BY 分区列"), winPage));
        partitionList_ = new QListWidget(winPage);
        styleStepList(partitionList_);
        pCol->addWidget(partitionList_, 1);

        auto* oCol = new QVBoxLayout();
        oCol->setSpacing(6);
        auto* oHdr = new QHBoxLayout();
        oHdr->addWidget(makeSectionCaption(QStringLiteral("ORDER BY 排序列"), winPage));
        auto* addOrdBtn = new QPushButton(QStringLiteral("+ 添加"), winPage);
        auto* rmOrdBtn = new QPushButton(QStringLiteral("移除"), winPage);
        studio::applyButtonVariant(addOrdBtn, "outline");
        studio::applyButtonVariant(rmOrdBtn, "ghost");
        addOrdBtn->setFixedHeight(24);
        rmOrdBtn->setFixedHeight(24);
        oHdr->addStretch(1);
        oHdr->addWidget(addOrdBtn);
        oHdr->addWidget(rmOrdBtn);
        oCol->addLayout(oHdr);

        orderByTable_ = new QTableWidget(0, 3, winPage);
        styleStepTable(orderByTable_);
        orderByTable_->setHorizontalHeaderLabels(
            {QStringLiteral("排序列"), QStringLiteral("方向"), QStringLiteral("NULL")});
        orderByTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        oCol->addWidget(orderByTable_, 1);

        poLayout_->addLayout(pCol, 2);
        poLayout_->addLayout(oCol, 3);
        wLay->addLayout(poLayout_, 1);

        winPreviewBox_ = new QFrame(winPage);
        winPreviewBox_->setObjectName(QStringLiteral("winClausePreview"));
        winPreviewBox_->setMinimumHeight(40);
        auto* wpLay = new QHBoxLayout(winPreviewBox_);
        wpLay->setContentsMargins(12, 8, 12, 8);
        wpLay->setSpacing(8);

        auto* wpTag = new QLabel(QStringLiteral("SQL"), winPreviewBox_);
        wpTag->setProperty("kbd", true);
        wpTag->setFixedHeight(20);
        wpTag->setAlignment(Qt::AlignCenter);

        winPreviewLabel_ = new QLabel(winPreviewBox_);
        winPreviewLabel_->setFont(ThemeManager::instance().codeFont(13));
        winPreviewLabel_->setWordWrap(true);
        winPreviewLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

        wpLay->addWidget(wpTag, 0, Qt::AlignTop);
        wpLay->addWidget(winPreviewLabel_, 1);
        wLay->addWidget(winPreviewBox_);

        modeStack_->addWidget(winPage);
        rightLay_->addWidget(modeStack_, 1);
        rightScroll_->setWidget(rightWidget_);

        split_->addWidget(leftWidget_);
        split_->addWidget(rightScroll_);
        split_->setStretchFactor(0, 1);
        split_->setStretchFactor(1, 3);
        bodyLay_->addWidget(split_, 1);
        mainLay->addWidget(body, 1);
        outerStack_->addWidget(mainPage);

        // -------------------- Page 1: In-Editor CASE WHEN Branch Sub-Page --------------------
        auto* subPage = new QWidget(outerStack_);
        auto* subLay = new QVBoxLayout(subPage);
        subLay->setContentsMargins(0, 0, 0, 0);
        subLay->setSpacing(0);

        auto* subBar = new QWidget(subPage);
        subBar->setObjectName(QStringLiteral("stepSubPageBar"));
        subBar->setFixedHeight(40);
        auto* sbLay = new QHBoxLayout(subBar);
        sbLay->setContentsMargins(12, 4, 14, 4);
        sbLay->setSpacing(8);

        auto* backBtn = new QPushButton(QStringLiteral("← 返回派生与窗口"), subBar);
        backBtn->setObjectName(QStringLiteral("caseSubBackBtn"));
        studio::applyButtonVariant(backBtn, "ghost");
        backBtn->setFixedHeight(28);
        backBtn->setCursor(Qt::PointingHandCursor);

        caseSubTitleLbl_ = new QLabel(QStringLiteral("分支条件"), subBar);
        caseSubTitleLbl_->setFont(ThemeManager::instance().captionFont(12, true));
        caseSubTitleLbl_->setProperty("secondary", true);

        auto* doneBranchBtn = new QPushButton(QStringLiteral("完成条件"), subBar);
        doneBranchBtn->setObjectName(QStringLiteral("caseSubDoneBtn"));
        studio::applyButtonVariant(doneBranchBtn, "primary");
        doneBranchBtn->setFixedHeight(28);
        doneBranchBtn->setCursor(Qt::PointingHandCursor);

        sbLay->addWidget(backBtn);
        sbLay->addWidget(caseSubTitleLbl_, 1);
        sbLay->addWidget(doneBranchBtn);
        subLay->addWidget(subBar);

        auto* subBody = new QWidget(subPage);
        subBody->setObjectName(QStringLiteral("stepBody"));
        auto* subBodyLay = new QVBoxLayout(subBody);
        subBodyLay->setContentsMargins(16, 10, 16, 10);
        subBodyLay->setSpacing(8);

        auto* subScroll = makeStepScrollArea(subBody);
        caseSubTree_ = new FilterTreeWidget(ctx_.inputColumns, subScroll, mode);
        subScroll->setWidget(caseSubTree_);
        subBodyLay->addWidget(subScroll, 1);

        caseSubSummaryLbl_ = new QLabel(subBody);
        caseSubSummaryLbl_->setFont(ThemeManager::instance().captionFont(12));
        caseSubSummaryLbl_->setProperty("muted", true);
        caseSubSummaryLbl_->setWordWrap(true);
        subBodyLay->addWidget(caseSubSummaryLbl_);

        subLay->addWidget(subBody, 1);
        outerStack_->addWidget(subPage);

        auto markChanged = [this]() {
            if (!initializing_ && !loading_) setDirty(true);
        };

        auto addNewItem = [this, markChanged]() {
            saveEditorToItem();
            ComputeItem it;
            it.output_column = studio::toStd(QStringLiteral("派生列_%1").arg(items_.size() + 1));
            it.mode = ComputeMode::Expression;
            items_.push_back(std::move(it));
            reloadItemList();
            itemList_->setCurrentRow(static_cast<int>(items_.size()) - 1);
            loadItemIntoEditor(static_cast<int>(items_.size()) - 1);
            markChanged();
        };
        auto delCurrentItem = [this, markChanged]() {
            int r = currentIdx_;
            if (r < 0 || static_cast<size_t>(r) >= items_.size()) return;
            items_.erase(items_.begin() + r);
            currentIdx_ = -1;
            reloadItemList();
            if (!items_.empty()) {
                int nextIdx = std::min(r, static_cast<int>(items_.size()) - 1);
                itemList_->setCurrentRow(nextIdx);
                loadItemIntoEditor(nextIdx);
            } else {
                loadItemIntoEditor(-1);
            }
            markChanged();
        };

        connect(addItemBtn, &QPushButton::clicked, this, addNewItem);
        connect(drawerAddBtn, &QPushButton::clicked, this, addNewItem);
        connect(delItemBtn, &QPushButton::clicked, this, delCurrentItem);
        connect(drawerDelBtn, &QPushButton::clicked, this, delCurrentItem);

        connect(modeTabBar_, &AurryTabBar::currentChanged, this, [this, markChanged](int idx) {
            modeStack_->setCurrentIndex(idx);
            if (!loading_) {
                saveEditorToItem();
                updateWindowPreview();
                markChanged();
            }
        });
        connect(itemList_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (!loading_) {
                saveEditorToItem();
                loadItemIntoEditor(row);
            }
        });
        connect(outColEdit_, &QLineEdit::textChanged, this, [this, markChanged](const QString& txt) {
            if (loading_ || currentIdx_ < 0) return;
            if (auto* it = itemList_->item(currentIdx_)) {
                it->setText(txt.isEmpty() ? QStringLiteral("(未命名列)") : txt);
            }
            if (static_cast<size_t>(currentIdx_) < items_.size()) {
                items_[static_cast<size_t>(currentIdx_)].output_column = studio::toStd(txt);
            }
            rebuildDrawerItemChips();
            markChanged();
        });
        connect(overwriteCheck_, &QCheckBox::toggled, this, [markChanged](bool) { markChanged(); });
        connect(exprEdit_, &QPlainTextEdit::textChanged, this, [markChanged]() { markChanged(); });
        connect(elseExprEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(caseTable_, &QTableWidget::itemChanged, this, [markChanged](QTableWidgetItem*) { markChanged(); });

        connect(addBranchBtn, &QPushButton::clicked, this, [this, markChanged]() {
            if (currentIdx_ < 0) return;
            saveEditorToItem();
            CaseWhenBranch b;
            b.when = FilterNode::make_group(LogicOp::And, false);
            if (!ctx_.inputColumns.empty()) {
                b.when.children.push_back(
                    FilterNode::make_condition(ctx_.inputColumns.front().name, FilterOp::Eq, ""));
            }
            b.then_expr = "'分类1'";
            items_[static_cast<size_t>(currentIdx_)].case_branches.push_back(std::move(b));
            rebuildCaseTable();
            caseTable_->setCurrentCell(caseTable_->rowCount() - 1, 0);
            markChanged();
        });
        auto openBranchSubPage = [this]() {
            if (currentIdx_ < 0) return;
            int r = caseTable_->currentRow();
            auto& branches = items_[static_cast<size_t>(currentIdx_)].case_branches;
            if (r < 0 || static_cast<size_t>(r) >= branches.size()) return;
            editingBranchIdx_ = r;
            caseSubTitleLbl_->setText(QStringLiteral("CASE WHEN 分支 #%1 条件").arg(r + 1));
            caseSubTree_->setLayoutMode(layoutMode_);
            caseSubTree_->setFilterNode(branches[static_cast<size_t>(r)].when);
            caseSubSummaryLbl_->setText(
                QStringLiteral("条件摘要：%1").arg(studio::summarizeFilterNode(caseSubTree_->filterNode())));
            outerStack_->setCurrentIndex(1);
            emit statusTextChanged(QStringLiteral("正在编辑 CASE WHEN 分支 #%1 条件（Esc 返回）").arg(r + 1));
            caseSubTree_->focusFirstInput();
        };
        connect(editBranchBtn, &QPushButton::clicked, this, openBranchSubPage);
        connect(caseTable_, &QTableWidget::cellDoubleClicked, this,
                [openBranchSubPage](int, int col) {
                    if (col == 0) openBranchSubPage();
                });
        connect(delBranchBtn, &QPushButton::clicked, this, [this, markChanged]() {
            if (currentIdx_ < 0) return;
            int r = caseTable_->currentRow();
            auto& branches = items_[static_cast<size_t>(currentIdx_)].case_branches;
            if (r >= 0 && static_cast<size_t>(r) < branches.size()) {
                branches.erase(branches.begin() + r);
                rebuildCaseTable();
                markChanged();
            }
        });

        connect(caseSubTree_, &FilterTreeWidget::filterChanged, this, [this]() {
            if (caseSubSummaryLbl_ && caseSubTree_) {
                caseSubSummaryLbl_->setText(
                    QStringLiteral("条件摘要：%1").arg(studio::summarizeFilterNode(caseSubTree_->filterNode())));
            }
        });
        auto finishBranchSubPage = [this]() {
            commitActiveSubPage();
            outerStack_->setCurrentIndex(0);
            emit statusTextChanged(statusText());
        };
        connect(backBtn, &QPushButton::clicked, this, finishBranchSubPage);
        connect(doneBranchBtn, &QPushButton::clicked, this, finishBranchSubPage);

        auto onWinChanged = [this, markChanged]() {
            if (!loading_) {
                updateWindowFieldState();
                updateWindowPreview();
                markChanged();
            }
        };
        connect(winFuncCombo_, &QComboBox::currentIndexChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(winTargetCombo_, &QComboBox::currentTextChanged, this, [onWinChanged](const QString&) { onWinChanged(); });
        connect(ntileSpin_, &QSpinBox::valueChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(offsetSpin_, &QSpinBox::valueChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(defaultExprEdit_, &QLineEdit::textChanged, this, [onWinChanged](const QString&) { onWinChanged(); });
        connect(frameCombo_, &QComboBox::currentIndexChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(framePrecedingSpin_, &QSpinBox::valueChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(frameFollowingSpin_, &QSpinBox::valueChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(rangePrecedingSpin_, &QSpinBox::valueChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(rangeFollowingSpin_, &QSpinBox::valueChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(rangeUnitCombo_, &QComboBox::currentIndexChanged, this, [onWinChanged](int) { onWinChanged(); });
        connect(partitionList_, &QListWidget::itemChanged, this,
                [onWinChanged](QListWidgetItem*) { onWinChanged(); });

        connect(addOrdBtn, &QPushButton::clicked, this, [this, markChanged]() {
            SortSpec sp;
            if (!ctx_.inputColumns.empty()) sp.column = ctx_.inputColumns.front().name;
            addSortRowToTable(orderByTable_, ctx_.inputColumns, sp, [this, markChanged]() {
                updateWindowPreview();
                markChanged();
            });
            updateWindowPreview();
            markChanged();
        });
        connect(rmOrdBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = orderByTable_->currentRow();
            if (r >= 0) {
                orderByTable_->removeRow(r);
                updateWindowPreview();
                markChanged();
            }
        });

        applyLayoutMode();
        if (existing && std::holds_alternative<ComputeWindowSpec>(existing->spec)) {
            setSpec(std::get<ComputeWindowSpec>(existing->spec));
        } else {
            ComputeWindowSpec def;
            ComputeItem it;
            it.output_column = "派生列_1";
            it.mode = ComputeMode::Expression;
            def.items.push_back(std::move(it));
            setSpec(def);
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::ComputeWindow; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("派生计算与窗口函数"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("新增公式列、CASE WHEN 条件分支或 15 种无代码分析窗口函数");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override { return modeHeader_.labelText(); }
    void setStepLabelText(const QString& label) override { modeHeader_.setLabelText(label); }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("支持多派生列串联 · 15 种内置 DuckDB 分析窗口函数");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 480; }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (outerStack_->currentIndex() == 1) {
            caseSubTree_->focusFirstInput();
            return;
        }
        const int m = modeStack_->currentIndex();
        if (m == 0 && exprEdit_) {
            exprEdit_->setFocus(Qt::OtherFocusReason);
        } else if (m == 1 && elseExprEdit_) {
            elseExprEdit_->setFocus(Qt::OtherFocusReason);
        } else if (m == 2 && winFuncCombo_) {
            winFuncCombo_->setFocus(Qt::OtherFocusReason);
        } else if (outColEdit_) {
            outColEdit_->setFocus(Qt::OtherFocusReason);
        }
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<ComputeWindowSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const ComputeWindowSpec& spec) {
        initializing_ = true;
        outerStack_->setCurrentIndex(0);
        editingBranchIdx_ = -1;
        items_ = spec.items;
        if (items_.empty()) {
            ComputeItem it;
            it.output_column = "派生列_1";
            items_.push_back(std::move(it));
        }
        reloadItemList();
        {
            const QSignalBlocker block(itemList_);
            itemList_->setCurrentRow(0);
        }
        loadItemIntoEditor(0);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] QString windowPreviewSql() const override {
        return winPreviewLabel_ ? winPreviewLabel_->text() : QString();
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        auto* self = const_cast<ComputeWindowStepEditor*>(this);
        self->commitActiveSubPage();
        self->saveEditorToItem();
        ComputeWindowSpec spec;
        spec.items = items_;

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::ComputeWindow;
        step.label = studio::toStd(stepLabelText().trimmed());
        if (step.label.empty()) step.label = "派生与窗口计算";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (outerStack_ && outerStack_->currentIndex() == 1 &&
            (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
            const auto* ke = static_cast<const QKeyEvent*>(event);
            if (ke->key() == Qt::Key_Escape) {
                if (event->type() == QEvent::ShortcutOverride) {
                    event->accept();
                    return true;
                }
                editingBranchIdx_ = -1;
                outerStack_->setCurrentIndex(0);
                emit statusTextChanged(statusText());
                return true;
            }
        }
        return StepEditorWidget::eventFilter(watched, event);
    }

private:
    void commitActiveSubPage() {
        if (outerStack_->currentIndex() != 1) return;
        if (currentIdx_ >= 0 && static_cast<size_t>(currentIdx_) < items_.size()) {
            auto& branches = items_[static_cast<size_t>(currentIdx_)].case_branches;
            if (editingBranchIdx_ >= 0 && static_cast<size_t>(editingBranchIdx_) < branches.size()) {
                branches[static_cast<size_t>(editingBranchIdx_)].when = caseSubTree_->filterNode();
                rebuildCaseTable();
                if (!initializing_) setDirty(true);
            }
        }
        editingBranchIdx_ = -1;
    }

    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        modeHeader_.applyMode(layoutMode_);
        drawerItemBar_->setVisible(isDrawer);
        leftWidget_->setVisible(!isDrawer);
        bodyLay_->setContentsMargins(isDrawer ? 14 : 20, 10, isDrawer ? 14 : 20, 10);
        rightLay_->setContentsMargins(isDrawer ? 2 : 10, 0, isDrawer ? 4 : 0, 0);

        poLayout_->setDirection(isDrawer ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        if (isDrawer) {
            partitionList_->setFixedHeight(104);
            orderByTable_->setMinimumHeight(112);
            orderByTable_->setMaximumHeight(160);
        } else {
            partitionList_->setMinimumHeight(72);
            partitionList_->setMaximumHeight(QWIDGETSIZE_MAX);
            orderByTable_->setMinimumHeight(72);
            orderByTable_->setMaximumHeight(QWIDGETSIZE_MAX);
        }
        if (caseSubTree_) caseSubTree_->setLayoutMode(layoutMode_);
        rebuildDrawerItemChips();
    }

    void rebuildDrawerItemChips() {
        if (!drawerChipsLay_) return;
        while (drawerChipsLay_->count() > 0) {
            auto* item = drawerChipsLay_->takeAt(0);
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        for (size_t i = 0; i < items_.size(); ++i) {
            const QString nm = items_[i].output_column.empty()
                                   ? QStringLiteral("(未命名)")
                                   : studio::toQ(items_[i].output_column);
            auto* chip = new QPushButton(QStringLiteral("%1. %2").arg(i + 1).arg(nm), drawerChipsHost_);
            chip->setProperty("chip", true);
            chip->setCheckable(true);
            chip->setChecked(static_cast<int>(i) == currentIdx_);
            chip->setFixedHeight(26);
            chip->setCursor(Qt::PointingHandCursor);
            connect(chip, &QPushButton::clicked, this, [this, idx = static_cast<int>(i)]() {
                if (idx == currentIdx_) return;
                saveEditorToItem();
                {
                    const QSignalBlocker b(itemList_);
                    itemList_->setCurrentRow(idx);
                }
                loadItemIntoEditor(idx);
            });
            drawerChipsLay_->addWidget(chip);
        }
        drawerChipsLay_->addStretch(1);
    }

    void reloadItemList() {
        loading_ = true;
        itemList_->clear();
        for (const auto& it : items_) {
            itemList_->addItem(studio::toQ(it.output_column));
        }
        loading_ = false;
        rebuildDrawerItemChips();
    }

    void loadItemIntoEditor(int idx) {
        loading_ = true;
        currentIdx_ = idx;
        const bool valid = (idx >= 0 && static_cast<size_t>(idx) < items_.size());
        outColEdit_->setEnabled(valid);
        modeTabBar_->setEnabled(valid);
        modeStack_->setEnabled(valid);
        if (!valid) {
            loading_ = false;
            rebuildDrawerItemChips();
            return;
        }

        const auto& it = items_[static_cast<size_t>(idx)];
        outColEdit_->setText(studio::toQ(it.output_column));
        overwriteCheck_->setChecked(it.overwrite);
        const int modeIdx = static_cast<int>(it.mode);
        modeTabBar_->setCurrentIndex(modeIdx, false);
        modeStack_->setCurrentIndex(modeIdx);

        exprEdit_->setPlainText(studio::toQ(it.expression));
        elseExprEdit_->setText(studio::toQ(it.else_expr));
        rebuildCaseTable();

        winFuncCombo_->setCurrentIndex(static_cast<int>(it.window_func));
        winTargetCombo_->setCurrentText(studio::toQ(it.target_column));
        ntileSpin_->setValue(it.ntile_n);
        offsetSpin_->setValue(it.offset);
        defaultExprEdit_->setText(studio::toQ(it.default_expr));
        const int frameIdx = frameCombo_->findData(static_cast<int>(it.frame));
        frameCombo_->setCurrentIndex(frameIdx >= 0 ? frameIdx : 0);
        framePrecedingSpin_->setValue(it.frame_preceding);
        frameFollowingSpin_->setValue(it.frame_following);
        rangePrecedingSpin_->setValue(it.range_preceding_value);
        rangeFollowingSpin_->setValue(it.range_following_value);
        const int ruIdx = rangeUnitCombo_->findData(studio::toQ(it.range_unit).toUpper());
        rangeUnitCombo_->setCurrentIndex(ruIdx >= 0 ? ruIdx : 0);

        populateCheckableColumnList(partitionList_, ctx_.inputColumns, it.partition_by);
        orderByTable_->setRowCount(0);
        for (const auto& s : it.order_by) {
            addSortRowToTable(orderByTable_, ctx_.inputColumns, s, [this]() {
                updateWindowPreview();
                if (!initializing_ && !loading_) setDirty(true);
            });
        }
        loading_ = false;
        updateWindowFieldState();
        updateWindowPreview();
        rebuildDrawerItemChips();
    }

    void updateWindowFieldState() {
        const auto fn = static_cast<WindowFunc>(winFuncCombo_->currentData().toInt());
        const bool needsTarget =
            (fn != WindowFunc::RowNumber && fn != WindowFunc::Rank &&
             fn != WindowFunc::DenseRank && fn != WindowFunc::Ntile);
        const bool isNtile = (fn == WindowFunc::Ntile);
        const bool isLagLead = (fn == WindowFunc::Lag || fn == WindowFunc::Lead);
        const bool usesOffset = isLagLead || fn == WindowFunc::PctChange;

        winTargetCombo_->setEnabled(needsTarget);
        ntileSpin_->setEnabled(isNtile);
        offsetSpin_->setEnabled(usesOffset);
        defaultExprEdit_->setEnabled(usesOffset);
        const auto frameMode = static_cast<WindowFrameMode>(frameCombo_->currentData().toInt());
        if (slidingFrameRow_) {
            slidingFrameRow_->setVisible(frameMode == WindowFrameMode::SlidingRows);
        }
        if (rangeFrameRow_) {
            rangeFrameRow_->setVisible(frameMode == WindowFrameMode::RangeInterval);
        }
    }

    void updateWindowPreview() {
        if (!winPreviewLabel_) return;
        ComputeItem tmp;
        tmp.window_func = static_cast<WindowFunc>(winFuncCombo_->currentData().toInt());
        tmp.target_column = studio::toStd(winTargetCombo_->currentText().trimmed());
        tmp.partition_by = checkedItemsFromList(partitionList_);
        tmp.order_by = readSortRowsFromTable(orderByTable_);
        tmp.ntile_n = ntileSpin_->value();
        tmp.offset = offsetSpin_->value();
        tmp.default_expr = studio::toStd(defaultExprEdit_->text().trimmed());
        tmp.frame = static_cast<WindowFrameMode>(frameCombo_->currentData().toInt());
        tmp.frame_preceding = framePrecedingSpin_->value();
        tmp.frame_following = frameFollowingSpin_->value();
        tmp.range_preceding_value = rangePrecedingSpin_->value();
        tmp.range_following_value = rangeFollowingSpin_->value();
        tmp.range_unit = studio::toStd(rangeUnitCombo_->currentData().toString());
        winPreviewLabel_->setText(buildWindowClausePreviewSql(tmp));
    }

    void rebuildCaseTable() {
        const QSignalBlocker block(caseTable_);
        caseTable_->setRowCount(0);
        if (currentIdx_ < 0 || static_cast<size_t>(currentIdx_) >= items_.size()) return;
        const auto& branches = items_[static_cast<size_t>(currentIdx_)].case_branches;
        for (const auto& b : branches) {
            int r = caseTable_->rowCount();
            caseTable_->insertRow(r);
            auto* condIt = new QTableWidgetItem(studio::summarizeFilterNode(b.when));
            condIt->setFlags(condIt->flags() & ~Qt::ItemIsEditable);
            caseTable_->setItem(r, 0, condIt);
            caseTable_->setItem(r, 1, new QTableWidgetItem(studio::toQ(b.then_expr)));
        }
    }

    void saveEditorToItem() {
        if (currentIdx_ < 0 || static_cast<size_t>(currentIdx_) >= items_.size()) return;
        auto& it = items_[static_cast<size_t>(currentIdx_)];
        it.output_column = studio::toStd(outColEdit_->text().trimmed());
        if (it.output_column.empty()) it.output_column = "派生列";
        it.overwrite = overwriteCheck_->isChecked();
        it.mode = static_cast<ComputeMode>(modeStack_->currentIndex());

        it.expression = studio::toStd(exprEdit_->toPlainText().trimmed());
        it.else_expr = studio::toStd(elseExprEdit_->text().trimmed());
        if (it.else_expr.empty()) it.else_expr = "NULL";
        for (int r = 0; r < caseTable_->rowCount() && static_cast<size_t>(r) < it.case_branches.size();
             ++r) {
            if (auto* cell = caseTable_->item(r, 1)) {
                it.case_branches[static_cast<size_t>(r)].then_expr = studio::toStd(cell->text().trimmed());
            }
        }

        it.window_func = static_cast<WindowFunc>(winFuncCombo_->currentData().toInt());
        it.target_column = studio::toStd(winTargetCombo_->currentText().trimmed());
        it.partition_by = checkedItemsFromList(partitionList_);
        it.order_by = readSortRowsFromTable(orderByTable_);
        it.ntile_n = ntileSpin_->value();
        it.offset = offsetSpin_->value();
        it.default_expr = studio::toStd(defaultExprEdit_->text().trimmed());
        it.frame = static_cast<WindowFrameMode>(frameCombo_->currentData().toInt());
        it.frame_preceding = framePrecedingSpin_->value();
        it.frame_following = frameFollowingSpin_->value();
        it.range_preceding_value = rangePrecedingSpin_->value();
        it.range_following_value = rangeFollowingSpin_->value();
        it.range_unit = studio::toStd(rangeUnitCombo_->currentData().toString());
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        setStyleSheet(buildStepEditorQss());
        if (winPreviewLabel_) {
            winPreviewLabel_->setStyleSheet(
                QStringLiteral("color: %1; background: transparent;").arg(p.text_primary.name()));
        }
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    std::vector<ComputeItem> items_;
    int currentIdx_ = -1;
    int editingBranchIdx_ = -1;
    bool loading_ = false;
    bool initializing_ = true;

    QStackedWidget* outerStack_ = nullptr;
    ResponsiveModeHeader modeHeader_;
    AurryTabBar* modeTabBar_ = nullptr;
    QWidget* drawerItemBar_ = nullptr;
    QWidget* drawerChipsHost_ = nullptr;
    QHBoxLayout* drawerChipsLay_ = nullptr;

    QVBoxLayout* bodyLay_ = nullptr;
    QSplitter* split_ = nullptr;
    QFrame* leftWidget_ = nullptr;
    QScrollArea* rightScroll_ = nullptr;
    QWidget* rightWidget_ = nullptr;
    QVBoxLayout* rightLay_ = nullptr;

    QListWidget* itemList_ = nullptr;
    QLineEdit* outColEdit_ = nullptr;
    QCheckBox* overwriteCheck_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;

    QPlainTextEdit* exprEdit_ = nullptr;
    QTableWidget* caseTable_ = nullptr;
    QLineEdit* elseExprEdit_ = nullptr;

    QComboBox* winFuncCombo_ = nullptr;
    QComboBox* winTargetCombo_ = nullptr;
    QBoxLayout* poLayout_ = nullptr;
    QListWidget* partitionList_ = nullptr;
    QTableWidget* orderByTable_ = nullptr;
    QSpinBox* ntileSpin_ = nullptr;
    QSpinBox* offsetSpin_ = nullptr;
    QLineEdit* defaultExprEdit_ = nullptr;
    QComboBox* frameCombo_ = nullptr;
    QWidget* slidingFrameRow_ = nullptr;
    QSpinBox* framePrecedingSpin_ = nullptr;
    QSpinBox* frameFollowingSpin_ = nullptr;
    QWidget* rangeFrameRow_ = nullptr;
    QSpinBox* rangePrecedingSpin_ = nullptr;
    QSpinBox* rangeFollowingSpin_ = nullptr;
    QComboBox* rangeUnitCombo_ = nullptr;
    QFrame* winPreviewBox_ = nullptr;
    QLabel* winPreviewLabel_ = nullptr;

    // In-editor CASE WHEN sub-page
    QLabel* caseSubTitleLbl_ = nullptr;
    FilterTreeWidget* caseSubTree_ = nullptr;
    QLabel* caseSubSummaryLbl_ = nullptr;
};

// ============================================================================
// (4) AggregatePivotStepEditor — Dual-Host + In-Editor Stacked HAVING Sub-Page
// (In-editor stacked sub-page — zero double-nested modal!)
// ============================================================================

class AggregatePivotStepEditor final : public StepEditorWidget {
public:
    AggregatePivotStepEditor(const StepEditorContext& ctx,
                             const PipelineStep* existing,
                             EditorLayoutMode mode,
                             QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        outerStack_ = new QStackedWidget(this);
        rootLay->addWidget(outerStack_, 1);

        // -------------------- Page 0: Main Aggregate/Pivot Editor --------------------
        auto* mainPage = new QWidget(outerStack_);
        auto* mainLay = new QVBoxLayout(mainPage);
        mainLay->setContentsMargins(0, 0, 0, 0);
        mainLay->setSpacing(0);

        modeHeader_ = makeResponsiveModeHeader(
            {
                {QStringLiteral("分组汇总 (GROUP BY)"), QString(), false},
                {QStringLiteral("透视表 (PIVOT)"), QString(), false},
                {QStringLiteral("逆透视 (UNPIVOT)"), QString(), false},
            },
            {
                {QStringLiteral("分组汇总"), QString(), false},
                {QStringLiteral("透视 PIVOT"), QString(), false},
                {QStringLiteral("逆透视 UNPIVOT"), QString(), false},
            },
            existing ? studio::toQ(existing->label) : QStringLiteral("分组汇总与透视"),
            mode,
            [this](const QString&) {
                if (!initializing_) setDirty(true);
            },
            mainPage);
        modeTabBar_ = modeHeader_.tabBar;
        mainLay->addWidget(modeHeader_.container);

        auto* body = new QWidget(mainPage);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(20, 12, 20, 12);
        bodyLay_->setSpacing(10);

        modeStack_ = new QStackedWidget(body);

        // Mode 0: GROUP BY
        auto* grpScroll = makeStepScrollArea(modeStack_);
        auto* grpPage = new QWidget(grpScroll);
        grpLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, grpPage);
        grpLayout_->setContentsMargins(0, 0, 0, 0);
        grpLayout_->setSpacing(12);

        auto* gLeft = new QVBoxLayout();
        gLeft->setSpacing(6);
        gLeft->addWidget(makeSectionCaption(QStringLiteral("分组维度列 (GROUP BY)"), grpPage));
        groupByList_ = new QListWidget(grpPage);
        styleStepList(groupByList_);
        gLeft->addWidget(groupByList_, 1);
        auto* grpModeRow = new QHBoxLayout();
        grpModeRow->setContentsMargins(0, 0, 0, 0);
        grpModeRow->setSpacing(8);
        grpModeRow->addWidget(makeSectionCaption(QStringLiteral("小计模式"), grpPage));
        groupingModeCombo_ = new QComboBox(grpPage);
        groupingModeCombo_->setFixedHeight(28);
        groupingModeCombo_->addItem(QStringLiteral("无小计（标准分组）"),
                                    static_cast<int>(GroupingMode::Standard));
        groupingModeCombo_->addItem(QStringLiteral("层级小计 (ROLLUP)"),
                                    static_cast<int>(GroupingMode::Rollup));
        groupingModeCombo_->addItem(QStringLiteral("全维交叉小计 (CUBE)"),
                                    static_cast<int>(GroupingMode::Cube));
        grpModeRow->addWidget(groupingModeCombo_, 1);
        gLeft->addLayout(grpModeRow);

        auto* gRight = new QVBoxLayout();
        gRight->setSpacing(6);
        auto* aggHdr = new QHBoxLayout();
        aggHdr->addWidget(makeSectionCaption(QStringLiteral("聚合统计指标"), grpPage));
        auto* addAggBtn = new QPushButton(QStringLiteral("+ 添加指标"), grpPage);
        studio::applyButtonVariant(addAggBtn, "outline");
        addAggBtn->setFixedHeight(26);
        auto* rmAggBtn = new QPushButton(QStringLiteral("删除"), grpPage);
        studio::applyButtonVariant(rmAggBtn, "ghost");
        rmAggBtn->setFixedHeight(26);
        aggHdr->addStretch(1);
        aggHdr->addWidget(addAggBtn);
        aggHdr->addWidget(rmAggBtn);
        gRight->addLayout(aggHdr);

        aggTable_ = new QTableWidget(0, 6, grpPage);
        styleStepTable(aggTable_);
        aggTable_->setMinimumHeight(148);
        aggTable_->setHorizontalHeaderLabels(
            {QStringLiteral("函数"), QStringLiteral("目标列"), QStringLiteral("别名"),
             QStringLiteral("参数/排序列"), QStringLiteral("去重"), QStringLiteral("条件")});
        aggTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        aggTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        aggTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        aggTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
        aggTable_->setColumnWidth(3, 76);
        aggTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
        aggTable_->setColumnWidth(4, 42);
        aggTable_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
        aggTable_->setColumnWidth(5, 58);
        gRight->addWidget(aggTable_, 1);

        auto* havRow = new QHBoxLayout();
        havingBtn_ = new QPushButton(QStringLiteral("设置聚合后筛选 (HAVING)…"), grpPage);
        havingBtn_->setObjectName(QStringLiteral("openHavingSubBtn"));
        studio::applyButtonVariant(havingBtn_, "outline");
        havingBtn_->setFixedHeight(28);
        clearHavingBtn_ = new QPushButton(QStringLiteral("清除 HAVING"), grpPage);
        studio::applyButtonVariant(clearHavingBtn_, "ghost");
        clearHavingBtn_->setFixedHeight(28);
        havRow->addWidget(havingBtn_);
        havRow->addWidget(clearHavingBtn_);
        havRow->addStretch(1);
        gRight->addLayout(havRow);

        grpLayout_->addLayout(gLeft, 2);
        grpLayout_->addLayout(gRight, 4);
        grpScroll->setWidget(grpPage);
        modeStack_->addWidget(grpScroll);

        // Mode 1: PIVOT
        auto* pivScroll = makeStepScrollArea(modeStack_);
        auto* pivPage = new QWidget(pivScroll);
        pivLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, pivPage);
        pivLayout_->setContentsMargins(0, 0, 0, 0);
        pivLayout_->setSpacing(12);
        auto* pLeft = new QVBoxLayout();
        pLeft->setSpacing(6);
        pLeft->addWidget(makeSectionCaption(QStringLiteral("行键列 (GROUP BY)"), pivPage));
        pivotRowKeysList_ = new QListWidget(pivPage);
        styleStepList(pivotRowKeysList_);
        pLeft->addWidget(pivotRowKeysList_, 1);

        auto* pRight = new QVBoxLayout();
        pRight->setSpacing(8);

        auto* pForm = new QFormLayout();
        pForm->setHorizontalSpacing(10);
        pForm->setVerticalSpacing(8);
        pivotColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, pivPage);
        pivotInValuesEdit_ = new QLineEdit(pivPage);
        pivotInValuesEdit_->setFixedHeight(28);
        pivotInValuesEdit_->setPlaceholderText(QStringLiteral("可选，如 Q1, Q2, Q3, Q4"));
        pForm->addRow(makeSectionCaption(QStringLiteral("展开列 ON"), pivPage), pivotColCombo_);
        pForm->addRow(makeSectionCaption(QStringLiteral("限定值 IN"), pivPage), pivotInValuesEdit_);
        pRight->addLayout(pForm);

        auto* pivAggHdr = new QHBoxLayout();
        pivAggHdr->addWidget(makeSectionCaption(QStringLiteral("透视聚合指标 (USING)"), pivPage));
        auto* addPivAggBtn = new QPushButton(QStringLiteral("+ 添加指标"), pivPage);
        studio::applyButtonVariant(addPivAggBtn, "outline");
        addPivAggBtn->setFixedHeight(26);
        auto* rmPivAggBtn = new QPushButton(QStringLiteral("删除"), pivPage);
        studio::applyButtonVariant(rmPivAggBtn, "ghost");
        rmPivAggBtn->setFixedHeight(26);
        pivAggHdr->addStretch(1);
        pivAggHdr->addWidget(addPivAggBtn);
        pivAggHdr->addWidget(rmPivAggBtn);
        pRight->addLayout(pivAggHdr);

        pivotAggTable_ = new QTableWidget(0, 6, pivPage);
        styleStepTable(pivotAggTable_);
        pivotAggTable_->setMinimumHeight(132);
        pivotAggTable_->setHorizontalHeaderLabels(
            {QStringLiteral("函数"), QStringLiteral("目标列"), QStringLiteral("别名"),
             QStringLiteral("参数/排序列"), QStringLiteral("去重"), QStringLiteral("条件")});
        pivotAggTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        pivotAggTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        pivotAggTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        pivotAggTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
        pivotAggTable_->setColumnWidth(3, 76);
        pivotAggTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
        pivotAggTable_->setColumnWidth(4, 42);
        pivotAggTable_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
        pivotAggTable_->setColumnWidth(5, 58);
        pRight->addWidget(pivotAggTable_, 1);

        pivLayout_->addLayout(pLeft, 2);
        pivLayout_->addLayout(pRight, 4);
        pivScroll->setWidget(pivPage);
        modeStack_->addWidget(pivScroll);

        // Mode 2: UNPIVOT
        auto* unpivScroll = makeStepScrollArea(modeStack_);
        auto* unpivPage = new QWidget(unpivScroll);
        unpivLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, unpivPage);
        unpivLayout_->setContentsMargins(0, 0, 0, 0);
        unpivLayout_->setSpacing(12);
        auto* uLeft = new QVBoxLayout();
        uLeft->setSpacing(6);
        uLeft->addWidget(makeSectionCaption(QStringLiteral("选择需要转为行的宽表列"), unpivPage));
        unpivotColsList_ = new QListWidget(unpivPage);
        styleStepList(unpivotColsList_);
        uLeft->addWidget(unpivotColsList_, 1);

        auto* uForm = new QFormLayout();
        uForm->setHorizontalSpacing(10);
        uForm->setVerticalSpacing(10);
        unpivotNameEdit_ = new QLineEdit(QStringLiteral("指标名称"), unpivPage);
        unpivotNameEdit_->setFixedHeight(28);
        unpivotValEdit_ = new QLineEdit(QStringLiteral("指标值"), unpivPage);
        unpivotValEdit_->setFixedHeight(28);
        unpivotNullsCheck_ = new QCheckBox(QStringLiteral("保留空值行 (INCLUDE NULLS)"), unpivPage);
        uForm->addRow(makeSectionCaption(QStringLiteral("名称列 NAME"), unpivPage), unpivotNameEdit_);
        uForm->addRow(makeSectionCaption(QStringLiteral("数值列 VALUE"), unpivPage), unpivotValEdit_);
        uForm->addRow(QString(), unpivotNullsCheck_);

        unpivLayout_->addLayout(uLeft, 2);
        unpivLayout_->addLayout(uForm, 3);
        unpivScroll->setWidget(unpivPage);
        modeStack_->addWidget(unpivScroll);

        bodyLay_->addWidget(modeStack_, 1);
        mainLay->addWidget(body, 1);
        outerStack_->addWidget(mainPage);

        // -------------------- Page 1: In-Editor HAVING Sub-Page --------------------
        auto* havSubPage = new QWidget(outerStack_);
        auto* hsLay = new QVBoxLayout(havSubPage);
        hsLay->setContentsMargins(0, 0, 0, 0);
        hsLay->setSpacing(0);

        auto* subBar = new QWidget(havSubPage);
        subBar->setObjectName(QStringLiteral("stepSubPageBar"));
        subBar->setFixedHeight(40);
        auto* sbLay = new QHBoxLayout(subBar);
        sbLay->setContentsMargins(12, 4, 14, 4);
        sbLay->setSpacing(8);

        auto* backBtn = new QPushButton(QStringLiteral("← 返回分组汇总"), subBar);
        backBtn->setObjectName(QStringLiteral("havingSubBackBtn"));
        studio::applyButtonVariant(backBtn, "ghost");
        backBtn->setFixedHeight(28);
        backBtn->setCursor(Qt::PointingHandCursor);

        subTitleLbl_ = new QLabel(QStringLiteral("聚合后筛选 (HAVING)"), subBar);
        subTitleLbl_->setFont(ThemeManager::instance().captionFont(12, true));
        subTitleLbl_->setProperty("secondary", true);

        doneSubBtn_ = new QPushButton(QStringLiteral("保存 HAVING"), subBar);
        doneSubBtn_->setObjectName(QStringLiteral("havingSubDoneBtn"));
        studio::applyButtonVariant(doneSubBtn_, "primary");
        doneSubBtn_->setFixedHeight(28);
        doneSubBtn_->setCursor(Qt::PointingHandCursor);

        sbLay->addWidget(backBtn);
        sbLay->addWidget(subTitleLbl_, 1);
        sbLay->addWidget(doneSubBtn_);
        hsLay->addWidget(subBar);

        auto* havBody = new QWidget(havSubPage);
        havBody->setObjectName(QStringLiteral("stepBody"));
        auto* havBodyLay = new QVBoxLayout(havBody);
        havBodyLay->setContentsMargins(16, 10, 16, 10);
        havBodyLay->setSpacing(8);

        havingSubScroll_ = makeStepScrollArea(havBody);
        havBodyLay->addWidget(havingSubScroll_, 1);

        havingSubSummaryLbl_ = new QLabel(havBody);
        havingSubSummaryLbl_->setFont(ThemeManager::instance().captionFont(12));
        havingSubSummaryLbl_->setProperty("muted", true);
        havingSubSummaryLbl_->setWordWrap(true);
        havBodyLay->addWidget(havingSubSummaryLbl_);

        hsLay->addWidget(havBody, 1);
        outerStack_->addWidget(havSubPage);

        auto markChanged = [this]() {
            if (!initializing_) setDirty(true);
        };

        connect(modeTabBar_, &AurryTabBar::currentChanged, this, [this, markChanged](int idx) {
            modeStack_->setCurrentIndex(idx);
            markChanged();
        });
        connect(groupByList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });
        connect(groupingModeCombo_, &QComboBox::currentIndexChanged, this, [this, markChanged](int) {
            customGroupingSetsActive_ = false;
            markChanged();
        });
        connect(aggTable_, &QTableWidget::itemChanged, this, [markChanged](QTableWidgetItem*) { markChanged(); });
        connect(pivotRowKeysList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });
        connect(pivotColCombo_, &QComboBox::currentTextChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(pivotInValuesEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(pivotAggTable_, &QTableWidget::itemChanged, this, [markChanged](QTableWidgetItem*) { markChanged(); });
        connect(unpivotColsList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });
        connect(unpivotNameEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(unpivotValEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(unpivotNullsCheck_, &QCheckBox::toggled, this, [markChanged](bool) { markChanged(); });

        connect(addAggBtn, &QPushButton::clicked, this, [this, markChanged]() {
            AggSpec a;
            a.func = AggFunc::Sum;
            if (!ctx_.inputColumns.empty()) a.column = ctx_.inputColumns.front().name;
            a.alias = studio::toStd(QStringLiteral("指标_%1").arg(aggTable_->rowCount() + 1));
            addAggRowToTable(aggTable_, aggFilters_, SubPageTarget::GroupByAggFilter, a);
            markChanged();
        });
        connect(rmAggBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = aggTable_->currentRow();
            if (r >= 0) {
                aggTable_->removeRow(r);
                if (static_cast<size_t>(r) < aggFilters_.size()) {
                    aggFilters_.erase(aggFilters_.begin() + r);
                }
                markChanged();
            }
        });
        connect(addPivAggBtn, &QPushButton::clicked, this, [this, markChanged]() {
            AggSpec a;
            a.func = AggFunc::Sum;
            if (!ctx_.inputColumns.empty()) a.column = ctx_.inputColumns.front().name;
            addAggRowToTable(pivotAggTable_, pivotAggFilters_, SubPageTarget::PivotAggFilter, a);
            markChanged();
        });
        connect(rmPivAggBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = pivotAggTable_->currentRow();
            if (r >= 0) {
                pivotAggTable_->removeRow(r);
                if (static_cast<size_t>(r) < pivotAggFilters_.size()) {
                    pivotAggFilters_.erase(pivotAggFilters_.begin() + r);
                }
                markChanged();
            }
        });

        connect(havingBtn_, &QPushButton::clicked, this, [this]() { openHavingSubPage(); });
        connect(clearHavingBtn_, &QPushButton::clicked, this, [this, markChanged]() {
            havingFilter_.reset();
            updateHavingButton();
            markChanged();
        });

        auto finishHavingSubPage = [this]() {
            commitActiveSubPage();
            outerStack_->setCurrentIndex(0);
            emit statusTextChanged(statusText());
        };
        connect(backBtn, &QPushButton::clicked, this, finishHavingSubPage);
        connect(doneSubBtn_, &QPushButton::clicked, this, finishHavingSubPage);

        applyLayoutMode();
        if (existing && std::holds_alternative<AggregatePivotSpec>(existing->spec)) {
            setSpec(std::get<AggregatePivotSpec>(existing->spec));
        } else {
            AggregatePivotSpec def;
            AggSpec cnt;
            cnt.func = AggFunc::CountAll;
            cnt.alias = "记录数";
            def.aggregations.push_back(cnt);
            setSpec(def);
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::AggregatePivot; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("分组汇总与透视"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("支持 GROUP BY 多维汇总、ROLLUP / CUBE 小计、HAVING 后筛以及 PIVOT / UNPIVOT");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override { return modeHeader_.labelText(); }
    void setStepLabelText(const QString& label) override { modeHeader_.setLabelText(label); }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("汇总步骤可于结果网格中双击行触发明细下钻穿透");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 480; }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (outerStack_->currentIndex() == 1 && havingSubTree_) {
            havingSubTree_->focusFirstInput();
            return;
        }
        const int idx = modeStack_->currentIndex();
        if (idx == 0 && groupByList_) groupByList_->setFocus(Qt::OtherFocusReason);
        else if (idx == 1 && pivotColCombo_) pivotColCombo_->setFocus(Qt::OtherFocusReason);
        else if (idx == 2 && unpivotColsList_) unpivotColsList_->setFocus(Qt::OtherFocusReason);
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<AggregatePivotSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const AggregatePivotSpec& spec) {
        initializing_ = true;
        outerStack_->setCurrentIndex(0);
        const int idx = static_cast<int>(spec.mode);
        modeTabBar_->setCurrentIndex(idx, false);
        modeStack_->setCurrentIndex(idx);
        populateCheckableColumnList(groupByList_, ctx_.inputColumns, spec.group_by);
        GroupingMode effMode = spec.grouping_mode;
        if (effMode == GroupingMode::Standard && spec.rollup) {
            effMode = GroupingMode::Rollup;
        }
        customGroupingSets_ = spec.grouping_sets;
        customGroupingSetsActive_ = (effMode == GroupingMode::GroupingSets);
        const int gmIdx = groupingModeCombo_->findData(
            static_cast<int>(customGroupingSetsActive_ ? GroupingMode::Standard : effMode));
        groupingModeCombo_->setCurrentIndex(gmIdx >= 0 ? gmIdx : 0);

        aggTable_->setRowCount(0);
        aggFilters_.clear();
        for (const auto& a : spec.aggregations) {
            addAggRowToTable(aggTable_, aggFilters_, SubPageTarget::GroupByAggFilter, a);
        }
        havingFilter_ = spec.having;
        updateHavingButton();

        populateCheckableColumnList(pivotRowKeysList_, ctx_.inputColumns, spec.pivot.row_keys);
        if (!spec.pivot.pivot_column.empty()) {
            pivotColCombo_->setCurrentText(studio::toQ(spec.pivot.pivot_column));
        }
        QStringList inVals;
        for (const auto& v : spec.pivot.in_values) inVals << studio::toQ(v);
        pivotInValuesEdit_->setText(inVals.join(QStringLiteral(", ")));

        pivotAggTable_->setRowCount(0);
        pivotAggFilters_.clear();
        if (!spec.pivot.aggregations.empty()) {
            for (const auto& a : spec.pivot.aggregations) {
                addAggRowToTable(pivotAggTable_, pivotAggFilters_, SubPageTarget::PivotAggFilter, a);
            }
        } else {
            AggSpec legacy;
            legacy.func = spec.pivot.agg_func;
            legacy.column = spec.pivot.value_column.empty() && !ctx_.inputColumns.empty()
                                ? ctx_.inputColumns.front().name
                                : spec.pivot.value_column;
            addAggRowToTable(pivotAggTable_, pivotAggFilters_, SubPageTarget::PivotAggFilter, legacy);
        }

        populateCheckableColumnList(unpivotColsList_, ctx_.inputColumns, spec.unpivot.unpivot_columns);
        unpivotNameEdit_->setText(studio::toQ(spec.unpivot.name_column));
        unpivotValEdit_->setText(studio::toQ(spec.unpivot.value_column));
        unpivotNullsCheck_->setChecked(spec.unpivot.include_nulls);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        const_cast<AggregatePivotStepEditor*>(this)->commitActiveSubPage();
        AggregatePivotSpec spec;
        spec.mode = static_cast<AggregateMode>(modeStack_->currentIndex());
        spec.group_by = checkedItemsFromList(groupByList_);
        if (customGroupingSetsActive_) {
            spec.grouping_mode = GroupingMode::GroupingSets;
            spec.grouping_sets = customGroupingSets_;
            spec.rollup = false;
        } else {
            spec.grouping_mode =
                static_cast<GroupingMode>(groupingModeCombo_->currentData().toInt());
            spec.rollup = (spec.grouping_mode == GroupingMode::Rollup);
        }
        spec.having = havingFilter_;

        spec.aggregations = readAggTable(aggTable_, aggFilters_, true);

        spec.pivot.row_keys = checkedItemsFromList(pivotRowKeysList_);
        spec.pivot.pivot_column = studio::toStd(pivotColCombo_->currentText().trimmed());
        spec.pivot.aggregations = readAggTable(pivotAggTable_, pivotAggFilters_, false);
        if (!spec.pivot.aggregations.empty()) {
            spec.pivot.agg_func = spec.pivot.aggregations.front().func;
            spec.pivot.value_column = spec.pivot.aggregations.front().column;
        }
        for (const QString& v : pivotInValuesEdit_->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            QString t = v.trimmed();
            if (!t.isEmpty()) spec.pivot.in_values.push_back(studio::toStd(t));
        }

        spec.unpivot.unpivot_columns = checkedItemsFromList(unpivotColsList_);
        spec.unpivot.name_column = studio::toStd(unpivotNameEdit_->text().trimmed());
        if (spec.unpivot.name_column.empty()) spec.unpivot.name_column = "指标名称";
        spec.unpivot.value_column = studio::toStd(unpivotValEdit_->text().trimmed());
        if (spec.unpivot.value_column.empty()) spec.unpivot.value_column = "指标值";
        spec.unpivot.include_nulls = unpivotNullsCheck_->isChecked();

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::AggregatePivot;
        step.label = studio::toStd(stepLabelText().trimmed());
        if (step.label.empty()) step.label = "分组汇总与透视";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (outerStack_ && outerStack_->currentIndex() == 1 &&
            (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
            const auto* ke = static_cast<const QKeyEvent*>(event);
            if (ke->key() == Qt::Key_Escape) {
                if (event->type() == QEvent::ShortcutOverride) {
                    event->accept();
                    return true;
                }
                outerStack_->setCurrentIndex(0);
                emit statusTextChanged(statusText());
                return true;
            }
        }
        return StepEditorWidget::eventFilter(watched, event);
    }

private:
    enum class SubPageTarget { Having, GroupByAggFilter, PivotAggFilter };

    void openHavingSubPage() {
        subPageTarget_ = SubPageTarget::Having;
        subPageRow_ = -1;
        if (subTitleLbl_) subTitleLbl_->setText(QStringLiteral("聚合后筛选 (HAVING)"));
        if (doneSubBtn_) doneSubBtn_->setText(QStringLiteral("保存 HAVING"));

        std::vector<ColumnSchema> havCols;
        for (const auto& g : checkedItemsFromList(groupByList_)) {
            havCols.push_back(ColumnSchema{g, "VARCHAR", LogicalCategory::Text, true, false});
        }
        for (int r = 0; r < aggTable_->rowCount(); ++r) {
            if (auto* al = aggTable_->item(r, 2); al && !al->text().trimmed().isEmpty()) {
                havCols.push_back(ColumnSchema{studio::toStd(al->text().trimmed()), "DOUBLE",
                                               LogicalCategory::Float, true, false});
            }
        }
        const auto& colsToUse = havCols.empty() ? ctx_.inputColumns : havCols;

        openFilterSubPageImpl(colsToUse, havingFilter_, QStringLiteral("HAVING 摘要：%1"),
                              QStringLiteral("正在配置聚合后筛选 HAVING（Esc 返回）"));
    }

    void openAggFilterSubPage(SubPageTarget target, int row) {
        auto& filters = (target == SubPageTarget::GroupByAggFilter) ? aggFilters_ : pivotAggFilters_;
        if (row < 0 || static_cast<size_t>(row) >= filters.size()) return;
        subPageTarget_ = target;
        subPageRow_ = row;
        if (subTitleLbl_) subTitleLbl_->setText(QStringLiteral("聚合条件筛选 (FILTER WHERE)"));
        if (doneSubBtn_) doneSubBtn_->setText(QStringLiteral("保存条件"));

        openFilterSubPageImpl(ctx_.inputColumns, filters[static_cast<size_t>(row)],
                              QStringLiteral("FILTER 摘要：%1"),
                              QStringLiteral("正在配置指标条件筛选 FILTER (WHERE)（Esc 返回）"));
    }

    void openFilterSubPageImpl(const std::vector<ColumnSchema>& colsToUse,
                               const std::optional<FilterNode>& existingFilter,
                               const QString& summaryTpl,
                               const QString& statusMsg) {
        havingSubTree_ = new FilterTreeWidget(colsToUse, havingSubScroll_, layoutMode_);
        if (existingFilter.has_value()) {
            havingSubTree_->setFilterNode(*existingFilter);
        } else if (!colsToUse.empty()) {
            FilterNode root = FilterNode::make_group(LogicOp::And, false);
            root.children.push_back(FilterNode::make_condition(
                colsToUse.front().name, FilterOp::Eq, "",
                studio::toStd(studio::valueTypeFromCategory(colsToUse.front().category))));
            havingSubTree_->setFilterNode(root);
        }
        havingSubScroll_->setWidget(havingSubTree_);
        connect(havingSubTree_, &FilterTreeWidget::filterChanged, this, [this, summaryTpl]() {
            if (havingSubSummaryLbl_ && havingSubTree_) {
                havingSubSummaryLbl_->setText(
                    summaryTpl.arg(studio::summarizeFilterNode(havingSubTree_->filterNode())));
            }
        });
        havingSubSummaryLbl_->setText(
            summaryTpl.arg(studio::summarizeFilterNode(havingSubTree_->filterNode())));

        outerStack_->setCurrentIndex(1);
        emit statusTextChanged(statusMsg);
        havingSubTree_->focusFirstInput();
    }

    void commitActiveSubPage() {
        if (outerStack_->currentIndex() != 1 || !havingSubTree_) return;
        FilterNode fn = havingSubTree_->filterNode();
        auto opt = fn.children.empty() ? std::nullopt : std::make_optional(std::move(fn));
        if (subPageTarget_ == SubPageTarget::Having) {
            havingFilter_ = std::move(opt);
            updateHavingButton();
        } else if (subPageTarget_ == SubPageTarget::GroupByAggFilter) {
            if (subPageRow_ >= 0 && static_cast<size_t>(subPageRow_) < aggFilters_.size()) {
                aggFilters_[static_cast<size_t>(subPageRow_)] = std::move(opt);
                updateAggFilterButton(aggTable_, subPageRow_,
                                      aggFilters_[static_cast<size_t>(subPageRow_)]);
            }
        } else if (subPageTarget_ == SubPageTarget::PivotAggFilter) {
            if (subPageRow_ >= 0 && static_cast<size_t>(subPageRow_) < pivotAggFilters_.size()) {
                pivotAggFilters_[static_cast<size_t>(subPageRow_)] = std::move(opt);
                updateAggFilterButton(pivotAggTable_, subPageRow_,
                                      pivotAggFilters_[static_cast<size_t>(subPageRow_)]);
            }
        }
        if (!initializing_) setDirty(true);
    }

    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        modeHeader_.applyMode(layoutMode_);
        bodyLay_->setContentsMargins(isDrawer ? 14 : 20, 10, isDrawer ? 14 : 20, 10);

        const auto dir = isDrawer ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        grpLayout_->setDirection(dir);
        pivLayout_->setDirection(dir);
        unpivLayout_->setDirection(dir);

        if (isDrawer) {
            groupByList_->setFixedHeight(132);
            pivotRowKeysList_->setFixedHeight(132);
            unpivotColsList_->setFixedHeight(140);
        } else {
            groupByList_->setMinimumHeight(80);
            groupByList_->setMaximumHeight(QWIDGETSIZE_MAX);
            pivotRowKeysList_->setMinimumHeight(80);
            pivotRowKeysList_->setMaximumHeight(QWIDGETSIZE_MAX);
            unpivotColsList_->setMinimumHeight(80);
            unpivotColsList_->setMaximumHeight(QWIDGETSIZE_MAX);
        }
        if (havingSubTree_) havingSubTree_->setLayoutMode(layoutMode_);
    }

    static QString filterButtonText(const std::optional<FilterNode>& f) {
        if (f.has_value() && !f->children.empty()) {
            return QStringLiteral("筛选(%1)").arg(f->children.size());
        }
        return QStringLiteral("筛选");
    }

    static void updateAggFilterButton(QTableWidget* table,
                                      int row,
                                      const std::optional<FilterNode>& f) {
        if (!table || row < 0 || row >= table->rowCount()) return;
        if (auto* btn = qobject_cast<QPushButton*>(table->cellWidget(row, 5))) {
            btn->setText(filterButtonText(f));
        }
    }

    void addAggRowToTable(QTableWidget* table,
                          std::vector<std::optional<FilterNode>>& filters,
                          SubPageTarget target,
                          const AggSpec& a) {
        int r = table->rowCount();
        table->insertRow(r);
        filters.push_back(a.filter);

        auto* funcCb = new QComboBox(table);
        funcCb->setFixedHeight(28);
        for (int i = 0; i <= static_cast<int>(AggFunc::ArgMin); ++i) {
            funcCb->addItem(studio::aggFuncLabelZh(static_cast<AggFunc>(i)), i);
        }
        funcCb->setCurrentIndex(static_cast<int>(a.func));
        table->setCellWidget(r, 0, funcCb);

        auto* colCb = makeColumnCombo(ctx_.inputColumns, studio::toQ(a.column), table);
        colCb->setEnabled(a.func != AggFunc::CountAll);
        table->setCellWidget(r, 1, colCb);
        connect(funcCb, &QComboBox::currentIndexChanged, this, [this, funcCb, colCb](int) {
            colCb->setEnabled(static_cast<AggFunc>(funcCb->currentData().toInt()) != AggFunc::CountAll);
            if (!initializing_) setDirty(true);
        });
        connect(colCb, &QComboBox::currentTextChanged, this, [this](const QString&) {
            if (!initializing_) setDirty(true);
        });

        table->setItem(r, 2, new QTableWidgetItem(studio::toQ(a.alias)));
        QString extra;
        if (a.func == AggFunc::Quantile) {
            extra = QString::number(a.quantile, 'f', 2);
        } else if (a.func == AggFunc::StringAgg) {
            extra = studio::toQ(a.separator);
        } else if (a.func == AggFunc::ArgMax || a.func == AggFunc::ArgMin) {
            extra = studio::toQ(a.order_column);
        }
        table->setItem(r, 3, new QTableWidgetItem(extra));

        auto* distChk = new QCheckBox(table);
        distChk->setChecked(a.distinct);
        connect(distChk, &QCheckBox::toggled, this, [this](bool) {
            if (!initializing_) setDirty(true);
        });
        table->setCellWidget(r, 4, distChk);

        auto* filterBtn = new QPushButton(filterButtonText(a.filter), table);
        studio::applyButtonVariant(filterBtn, "ghost");
        filterBtn->setFixedHeight(26);
        connect(filterBtn, &QPushButton::clicked, this, [this, table, target, filterBtn]() {
            for (int row = 0; row < table->rowCount(); ++row) {
                if (table->cellWidget(row, 5) == filterBtn) {
                    openAggFilterSubPage(target, row);
                    return;
                }
            }
        });
        table->setCellWidget(r, 5, filterBtn);
    }

    [[nodiscard]] static std::vector<AggSpec> readAggTable(
        QTableWidget* table,
        const std::vector<std::optional<FilterNode>>& filters,
        bool requireAlias) {
        std::vector<AggSpec> out;
        if (!table) return out;
        for (int r = 0; r < table->rowCount(); ++r) {
            auto* funcCb = qobject_cast<QComboBox*>(table->cellWidget(r, 0));
            auto* colCb = qobject_cast<QComboBox*>(table->cellWidget(r, 1));
            auto* distChk = qobject_cast<QCheckBox*>(table->cellWidget(r, 4));
            if (!funcCb) continue;
            AggSpec a;
            a.func = static_cast<AggFunc>(funcCb->currentData().toInt());
            a.column = (a.func == AggFunc::CountAll || !colCb)
                           ? ""
                           : studio::toStd(colCb->currentText().trimmed());
            a.alias = table->item(r, 2) ? studio::toStd(table->item(r, 2)->text().trimmed()) : "";
            if (requireAlias && a.alias.empty()) {
                a.alias = studio::toStd(QStringLiteral("聚合_%1").arg(r + 1));
            }
            QString extra = table->item(r, 3) ? table->item(r, 3)->text().trimmed() : QString();
            if (a.func == AggFunc::Quantile) {
                bool ok = false;
                double q = extra.toDouble(&ok);
                a.quantile = (ok && q >= 0.0 && q <= 1.0) ? q : 0.95;
            } else if (a.func == AggFunc::StringAgg) {
                a.separator = extra.isEmpty() ? "," : studio::toStd(extra);
            } else if (a.func == AggFunc::ArgMax || a.func == AggFunc::ArgMin) {
                a.order_column = studio::toStd(extra);
            }
            a.distinct = distChk && distChk->isChecked();
            if (static_cast<size_t>(r) < filters.size()) {
                a.filter = filters[static_cast<size_t>(r)];
            }
            out.push_back(std::move(a));
        }
        return out;
    }

    void updateHavingButton() {
        const bool has = havingFilter_.has_value() && !havingFilter_->children.empty();
        havingBtn_->setText(has ? QStringLiteral("已配置 HAVING (%1 项)…")
                                      .arg(havingFilter_->children.size())
                                : QStringLiteral("设置聚合后筛选 (HAVING)…"));
        clearHavingBtn_->setVisible(has);
    }

    void applyTheme() {
        setStyleSheet(buildStepEditorQss());
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    std::optional<FilterNode> havingFilter_;
    bool initializing_ = true;

    QStackedWidget* outerStack_ = nullptr;
    ResponsiveModeHeader modeHeader_;
    AurryTabBar* modeTabBar_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;

    QBoxLayout* grpLayout_ = nullptr;
    QListWidget* groupByList_ = nullptr;
    QComboBox* groupingModeCombo_ = nullptr;
    bool customGroupingSetsActive_ = false;
    std::vector<std::vector<std::string>> customGroupingSets_;
    QTableWidget* aggTable_ = nullptr;
    std::vector<std::optional<FilterNode>> aggFilters_;
    QPushButton* havingBtn_ = nullptr;
    QPushButton* clearHavingBtn_ = nullptr;

    QBoxLayout* pivLayout_ = nullptr;
    QListWidget* pivotRowKeysList_ = nullptr;
    QComboBox* pivotColCombo_ = nullptr;
    QLineEdit* pivotInValuesEdit_ = nullptr;
    QTableWidget* pivotAggTable_ = nullptr;
    std::vector<std::optional<FilterNode>> pivotAggFilters_;

    QBoxLayout* unpivLayout_ = nullptr;
    QListWidget* unpivotColsList_ = nullptr;
    QLineEdit* unpivotNameEdit_ = nullptr;
    QLineEdit* unpivotValEdit_ = nullptr;
    QCheckBox* unpivotNullsCheck_ = nullptr;

    // In-editor HAVING / FILTER sub-page
    SubPageTarget subPageTarget_ = SubPageTarget::Having;
    int subPageRow_ = -1;
    QLabel* subTitleLbl_ = nullptr;
    QPushButton* doneSubBtn_ = nullptr;
    QScrollArea* havingSubScroll_ = nullptr;
    QPointer<FilterTreeWidget> havingSubTree_;
    QLabel* havingSubSummaryLbl_ = nullptr;
};

// ============================================================================
// (5) JoinSetOpStepEditor — Dual-Host + Pinned JoinPreflightGauge in SideDrawer
// ============================================================================

class JoinSetOpStepEditor final : public StepEditorWidget {
public:
    JoinSetOpStepEditor(const StepEditorContext& ctx,
                        const PipelineStep* existing,
                        EditorLayoutMode mode,
                        QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        modeHeader_ = makeResponsiveModeHeader(
            {
                {QStringLiteral("多表关联 (JOIN)"), QString(), false},
                {QStringLiteral("集合运算 (UNION / EXCEPT)"), QString(), false},
            },
            {
                {QStringLiteral("多表关联 JOIN"), QString(), false},
                {QStringLiteral("集合运算 UNION"), QString(), false},
            },
            existing ? studio::toQ(existing->label) : QStringLiteral("多表关联与集合"),
            mode,
            [this](const QString&) {
                if (!initializing_) setDirty(true);
            },
            this);
        modeTabBar_ = modeHeader_.tabBar;
        rootLay->addWidget(modeHeader_.container);

        auto* body = new QWidget(this);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(20, 12, 20, 12);
        bodyLay_->setSpacing(10);

        modeStack_ = new QStackedWidget(body);

        // Mode 0: JOIN
        auto* joinPage = new QWidget(modeStack_);
        joinOuterLay_ = new QVBoxLayout(joinPage);
        joinOuterLay_->setContentsMargins(0, 0, 0, 0);
        joinOuterLay_->setSpacing(10);

        joinTopGaugeSlot_ = new QVBoxLayout();
        joinTopGaugeSlot_->setContentsMargins(0, 0, 0, 0);
        joinTopGaugeSlot_->setSpacing(0);

        joinScroll_ = makeStepScrollArea(joinPage);
        auto* joinContent = new QWidget(joinScroll_);
        auto* jLay = new QVBoxLayout(joinContent);
        jLay->setContentsMargins(0, 0, 2, 0);
        jLay->setSpacing(10);

        // Top controls (2 rows in SideDrawer, 1 row in FloatingSheet)
        topConfigHost_ = new QWidget(joinContent);
        topConfigGrid_ = new QGridLayout(topConfigHost_);
        topConfigGrid_->setContentsMargins(0, 0, 0, 0);
        topConfigGrid_->setHorizontalSpacing(8);
        topConfigGrid_->setVerticalSpacing(8);

        rightTblLbl_ = makeSectionCaption(QStringLiteral("右表 / 视图"), topConfigHost_);
        joinRightCombo_ = new QComboBox(topConfigHost_);
        joinRightCombo_->setEditable(true);
        joinRightCombo_->setFixedHeight(28);
        for (const auto& r : ctx_.catalogRelations) {
            joinRightCombo_->addItem(studio::toQ(r.name));
        }

        joinTypeLbl_ = makeSectionCaption(QStringLiteral("关联方式"), topConfigHost_);
        joinTypeCombo_ = new QComboBox(topConfigHost_);
        joinTypeCombo_->setFixedHeight(28);
        for (int i = 0; i <= static_cast<int>(JoinType::AsofInner); ++i) {
            joinTypeCombo_->addItem(studio::joinTypeLabelZh(static_cast<JoinType>(i)), i);
        }
        joinTypeCombo_->setCurrentIndex(static_cast<int>(JoinType::Left));

        prefixLbl_ = makeSectionCaption(QStringLiteral("右表前缀"), topConfigHost_);
        rightPrefixEdit_ = new QLineEdit(QStringLiteral("右_"), topConfigHost_);
        rightPrefixEdit_->setFixedHeight(28);
        rightPrefixEdit_->setMaximumWidth(92);

        jLay->addWidget(topConfigHost_);

        asofHintLabel_ = new QLabel(
            QStringLiteral("ASOF 时序最近邻关联：请配置且仅配置 1 对排序不等式键（≥ / ≤ / > / <），其余等值键用于精确分组。"),
            joinContent);
        asofHintLabel_->setFont(ThemeManager::instance().captionFont(12));
        asofHintLabel_->setProperty("muted", true);
        asofHintLabel_->setWordWrap(true);
        asofHintLabel_->setVisible(false);
        jLay->addWidget(asofHintLabel_);

        jLay->addLayout(joinTopGaugeSlot_);

        // Join keys + Right cols
        bodySplit_ = new QSplitter(Qt::Horizontal, joinContent);

        auto* keysHost = new QWidget(bodySplit_);
        auto* kLay = new QVBoxLayout(keysHost);
        kLay->setContentsMargins(0, 0, 0, 0);
        kLay->setSpacing(6);
        auto* kHdr = new QHBoxLayout();
        kHdr->addWidget(makeSectionCaption(QStringLiteral("关联键对 (ON)"), keysHost));
        auto* addKeyBtn = new QPushButton(QStringLiteral("+ 添加键对"), keysHost);
        auto* rmKeyBtn = new QPushButton(QStringLiteral("移除"), keysHost);
        studio::applyButtonVariant(addKeyBtn, "outline");
        studio::applyButtonVariant(rmKeyBtn, "ghost");
        addKeyBtn->setFixedHeight(24);
        rmKeyBtn->setFixedHeight(24);
        kHdr->addStretch(1);
        kHdr->addWidget(addKeyBtn);
        kHdr->addWidget(rmKeyBtn);
        kLay->addLayout(kHdr);

        keysTable_ = new QTableWidget(0, 3, keysHost);
        styleStepTable(keysTable_);
        keysTable_->setMinimumHeight(124);
        keysTable_->setHorizontalHeaderLabels(
            {QStringLiteral("左表键列"), QStringLiteral("右表键列"), QStringLiteral("运算符")});
        keysTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        keysTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        keysTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
        keysTable_->setColumnWidth(2, 126);
        kLay->addWidget(keysTable_, 1);

        auto* rColsHost = new QWidget(bodySplit_);
        auto* rcLay = new QVBoxLayout(rColsHost);
        rcLay->setContentsMargins(0, 0, 0, 0);
        rcLay->setSpacing(6);

        rColsToggleBtn_ = new QPushButton(QStringLiteral("▸ 保留右表列（默认全部）"), rColsHost);
        studio::applyButtonVariant(rColsToggleBtn_, "ghost");
        rColsToggleBtn_->setFixedHeight(26);
        rColsToggleBtn_->setCursor(Qt::PointingHandCursor);
        rColsToggleBtn_->setStyleSheet(QStringLiteral("text-align: left; padding-left: 2px;"));

        rColsCaption_ = makeSectionCaption(QStringLiteral("保留右表列（全不选表示保留全部）"), rColsHost);
        rcLay->addWidget(rColsCaption_);
        rcLay->addWidget(rColsToggleBtn_);

        rightColsList_ = new QListWidget(rColsHost);
        styleStepList(rightColsList_);
        rcLay->addWidget(rightColsList_, 1);

        bodySplit_->addWidget(keysHost);
        bodySplit_->addWidget(rColsHost);
        bodySplit_->setStretchFactor(0, 3);
        bodySplit_->setStretchFactor(1, 2);
        jLay->addWidget(bodySplit_, 1);

        joinScroll_->setWidget(joinContent);
        joinOuterLay_->addWidget(joinScroll_, 1);

        joinBottomGaugeSlot_ = new QVBoxLayout();
        joinBottomGaugeSlot_->setContentsMargins(0, 0, 0, 0);
        joinBottomGaugeSlot_->setSpacing(0);
        joinOuterLay_->addLayout(joinBottomGaugeSlot_);

        preflightGauge_ = new JoinPreflightGauge(joinPage);

        modeStack_->addWidget(joinPage);

        // Mode 1: SET OP
        auto* setPage = new QWidget(modeStack_);
        auto* sForm = new QFormLayout(setPage);
        sForm->setHorizontalSpacing(12);
        sForm->setVerticalSpacing(10);
        setRightCombo_ = new QComboBox(setPage);
        setRightCombo_->setEditable(true);
        setRightCombo_->setFixedHeight(28);
        for (const auto& r : ctx_.catalogRelations) {
            setRightCombo_->addItem(studio::toQ(r.name));
        }
        setOpCombo_ = new QComboBox(setPage);
        setOpCombo_->setFixedHeight(28);
        for (int i = 0; i <= static_cast<int>(SetOpType::Except); ++i) {
            setOpCombo_->addItem(studio::setOpLabelZh(static_cast<SetOpType>(i)), i);
        }
        byNameCheck_ = new QCheckBox(QStringLiteral("按列名自动对齐合并 (BY NAME)"), setPage);
        byNameCheck_->setChecked(true);
        sForm->addRow(makeSectionCaption(QStringLiteral("合并对象表"), setPage), setRightCombo_);
        sForm->addRow(makeSectionCaption(QStringLiteral("集合运算"), setPage), setOpCombo_);
        sForm->addRow(QString(), byNameCheck_);
        modeStack_->addWidget(setPage);

        bodyLay_->addWidget(modeStack_, 1);
        rootLay->addWidget(body, 1);

        preflightScope_ = std::make_unique<UiChannelScope>(
            this, ctx_.engine, "join_preflight:" + stepId_);

        preflightTimer_ = new QTimer(this);
        preflightTimer_->setSingleShot(true);
        preflightTimer_->setInterval(250);

        auto markChanged = [this]() {
            if (!initializing_) setDirty(true);
        };

        connect(modeTabBar_, &AurryTabBar::currentChanged, this, [this, markChanged](int idx) {
            modeStack_->setCurrentIndex(idx);
            markChanged();
        });
        connect(preflightTimer_, &QTimer::timeout, this, [this]() { runPreflightAsync(); });
        connect(preflightGauge_, &JoinPreflightGauge::refreshRequested, this,
                [this]() { triggerPreflightNow(); });

        connect(joinRightCombo_, &QComboBox::currentTextChanged, this, [this, markChanged](const QString&) {
            reloadRightSchema();
            schedulePreflight();
            markChanged();
        });
        connect(joinTypeCombo_, &QComboBox::currentIndexChanged, this, [this, markChanged](int) {
            updateAsofHintVisibility();
            schedulePreflight();
            markChanged();
        });
        connect(rightPrefixEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(rightColsList_, &QListWidget::itemChanged, this, [this, markChanged](QListWidgetItem*) {
            updateRightColsToggleText();
            markChanged();
        });
        connect(rColsToggleBtn_, &QPushButton::clicked, this, [this]() {
            rightColsExpanded_ = !rightColsExpanded_;
            rightColsList_->setVisible(rightColsExpanded_);
            updateRightColsToggleText();
        });
        connect(addKeyBtn, &QPushButton::clicked, this, [this, markChanged]() {
            JoinKeyPair kp;
            if (!ctx_.inputColumns.empty()) kp.left_column = ctx_.inputColumns.front().name;
            if (!rightCols_.empty()) kp.right_column = rightCols_.front().name;
            addKeyRow(kp);
            schedulePreflight();
            markChanged();
        });
        connect(rmKeyBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = keysTable_->currentRow();
            if (r >= 0) {
                keysTable_->removeRow(r);
                schedulePreflight();
                markChanged();
            }
        });
        connect(setRightCombo_, &QComboBox::currentTextChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(setOpCombo_, &QComboBox::currentIndexChanged, this, [markChanged](int) { markChanged(); });
        connect(byNameCheck_, &QCheckBox::toggled, this, [markChanged](bool) { markChanged(); });

        applyLayoutMode();
        reloadRightSchema();
        if (existing && std::holds_alternative<JoinSetOpSpec>(existing->spec)) {
            setSpec(std::get<JoinSetOpSpec>(existing->spec));
        } else {
            JoinSetOpSpec def;
            if (!ctx_.catalogRelations.empty()) def.right_source = ctx_.catalogRelations.front().name;
            if (!ctx_.inputColumns.empty() && !rightCols_.empty()) {
                def.keys.push_back(JoinKeyPair{ctx_.inputColumns.front().name, rightCols_.front().name, false});
            }
            setSpec(def);
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    ~JoinSetOpStepEditor() override {
        if (preflightScope_) preflightScope_->cancelAll();
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::JoinSetOp; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("多表关联与集合运算"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("实时计算左 / 右表关联匹配率与 1:N 扇出膨胀风险，或执行纵向集合合并");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override { return modeHeader_.labelText(); }
    void setStepLabelText(const QString& label) override { modeHeader_.setLabelText(label); }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("异步预检基于 DuckDB 实时估算，不会修改源表数据");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 480; }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (modeStack_->currentIndex() == 0 && joinRightCombo_) {
            joinRightCombo_->setFocus(Qt::OtherFocusReason);
        } else if (setRightCombo_) {
            setRightCombo_->setFocus(Qt::OtherFocusReason);
        }
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<JoinSetOpSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const JoinSetOpSpec& spec) {
        initializing_ = true;
        const int idx = static_cast<int>(spec.mode);
        modeTabBar_->setCurrentIndex(idx, false);
        modeStack_->setCurrentIndex(idx);
        if (!spec.right_source.empty()) {
            joinRightCombo_->setCurrentText(studio::toQ(spec.right_source));
            setRightCombo_->setCurrentText(studio::toQ(spec.right_source));
        }
        reloadRightSchema();
        const int jtIdx = joinTypeCombo_->findData(static_cast<int>(spec.join_type));
        joinTypeCombo_->setCurrentIndex(jtIdx >= 0 ? jtIdx : static_cast<int>(JoinType::Left));
        updateAsofHintVisibility();
        rightPrefixEdit_->setText(studio::toQ(spec.right_prefix));

        keysTable_->setRowCount(0);
        for (const auto& kp : spec.keys) addKeyRow(kp);
        populateCheckableColumnList(rightColsList_, rightCols_, spec.select_right_columns);
        if (layoutMode_ == EditorLayoutMode::SideDrawer) {
            rightColsExpanded_ = !spec.select_right_columns.empty();
            rightColsList_->setVisible(rightColsExpanded_);
        }
        updateRightColsToggleText();

        setOpCombo_->setCurrentIndex(static_cast<int>(spec.set_op));
        byNameCheck_->setChecked(spec.by_name);
        schedulePreflight();
        initializing_ = false;
        setDirty(false);
    }

    void triggerPreflightNow() override {
        if (preflightTimer_) preflightTimer_->stop();
        runPreflightAsync();
    }

    [[nodiscard]] QString preflightSummaryText() const override {
        return preflightGauge_ ? preflightGauge_->summaryText() : QString();
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        JoinSetOpSpec spec;
        spec.mode = static_cast<JoinSetMode>(modeStack_->currentIndex());
        if (spec.mode == JoinSetMode::Join) {
            spec.right_source = studio::toStd(joinRightCombo_->currentText().trimmed());
            spec.join_type = static_cast<JoinType>(joinTypeCombo_->currentData().toInt());
            spec.right_prefix = studio::toStd(rightPrefixEdit_->text());
            for (int r = 0; r < keysTable_->rowCount(); ++r) {
                auto* lCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 0));
                auto* rCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 1));
                auto* opCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 2));
                if (!lCb || !rCb) continue;
                std::string lc = studio::toStd(lCb->currentText().trimmed());
                std::string rc = studio::toStd(rCb->currentText().trimmed());
                if (!lc.empty() && !rc.empty()) {
                    const auto [op, nullSafe] = decodeJoinOpCombo(opCb);
                    spec.keys.push_back(JoinKeyPair{std::move(lc), std::move(rc), nullSafe, op});
                }
            }
            spec.select_right_columns = checkedItemsFromList(rightColsList_);
        } else {
            spec.right_source = studio::toStd(setRightCombo_->currentText().trimmed());
            spec.set_op = static_cast<SetOpType>(setOpCombo_->currentData().toInt());
            spec.by_name = byNameCheck_->isChecked();
        }

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::JoinSetOp;
        step.label = studio::toStd(stepLabelText().trimmed());
        if (step.label.empty()) step.label = "多表关联与集合";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

private:
    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        modeHeader_.applyMode(layoutMode_);
        bodyLay_->setContentsMargins(isDrawer ? 14 : 20, 10, isDrawer ? 14 : 20, 10);

        // Re-arrange topConfigGrid_
        while (topConfigGrid_->count() > 0) {
            topConfigGrid_->takeAt(0);
        }
        if (isDrawer) {
            topConfigGrid_->addWidget(rightTblLbl_, 0, 0);
            topConfigGrid_->addWidget(joinRightCombo_, 0, 1, 1, 3);
            topConfigGrid_->addWidget(joinTypeLbl_, 1, 0);
            topConfigGrid_->addWidget(joinTypeCombo_, 1, 1);
            topConfigGrid_->addWidget(prefixLbl_, 1, 2);
            topConfigGrid_->addWidget(rightPrefixEdit_, 1, 3);
            topConfigGrid_->setColumnStretch(0, 0);
            topConfigGrid_->setColumnStretch(1, 2);
            topConfigGrid_->setColumnStretch(2, 0);
            topConfigGrid_->setColumnStretch(3, 1);
        } else {
            topConfigGrid_->addWidget(rightTblLbl_, 0, 0);
            topConfigGrid_->addWidget(joinRightCombo_, 0, 1);
            topConfigGrid_->addWidget(joinTypeLbl_, 0, 2);
            topConfigGrid_->addWidget(joinTypeCombo_, 0, 3);
            topConfigGrid_->addWidget(prefixLbl_, 0, 4);
            topConfigGrid_->addWidget(rightPrefixEdit_, 0, 5);
            topConfigGrid_->setColumnStretch(0, 0);
            topConfigGrid_->setColumnStretch(1, 1);
            topConfigGrid_->setColumnStretch(2, 0);
            topConfigGrid_->setColumnStretch(3, 1);
            topConfigGrid_->setColumnStretch(4, 0);
            topConfigGrid_->setColumnStretch(5, 0);
        }

        // Move JoinPreflightGauge: pinned directly above footer in SideDrawer; top slot in FloatingSheet
        joinTopGaugeSlot_->removeWidget(preflightGauge_);
        joinBottomGaugeSlot_->removeWidget(preflightGauge_);
        if (isDrawer) {
            joinBottomGaugeSlot_->addWidget(preflightGauge_);
        } else {
            joinTopGaugeSlot_->addWidget(preflightGauge_);
        }

        bodySplit_->setOrientation(isDrawer ? Qt::Vertical : Qt::Horizontal);
        keysTable_->setColumnWidth(2, isDrawer ? 116 : 134);

        rColsCaption_->setVisible(!isDrawer);
        rColsToggleBtn_->setVisible(isDrawer);
        if (isDrawer) {
            rightColsList_->setFixedHeight(124);
            rightColsList_->setVisible(rightColsExpanded_);
        } else {
            rightColsList_->setMinimumHeight(80);
            rightColsList_->setMaximumHeight(QWIDGETSIZE_MAX);
            rightColsList_->setVisible(true);
        }
        updateRightColsToggleText();
    }

    void updateRightColsToggleText() {
        if (!rColsToggleBtn_) return;
        const auto chosen = checkedItemsFromList(rightColsList_);
        const QString arrow = rightColsExpanded_ ? QStringLiteral("▾") : QStringLiteral("▸");
        if (chosen.empty()) {
            rColsToggleBtn_->setText(QStringLiteral("%1 保留右表列（默认保留全部）").arg(arrow));
        } else {
            rColsToggleBtn_->setText(
                QStringLiteral("%1 保留右表列（已勾选 %2 列）").arg(arrow).arg(chosen.size()));
        }
    }

    void updateAsofHintVisibility() {
        if (!asofHintLabel_ || !joinTypeCombo_) return;
        const auto jt = static_cast<JoinType>(joinTypeCombo_->currentData().toInt());
        asofHintLabel_->setVisible(jt == JoinType::AsofLeft || jt == JoinType::AsofInner);
    }

    void reloadRightSchema() {
        rightCols_.clear();
        const QString rName = joinRightCombo_->currentText().trimmed();
        if (ctx_.engine && !rName.isEmpty()) {
            auto res = ctx_.engine->describe_sql(
                "SELECT * FROM " + quote_ident(studio::toStd(rName)) + " LIMIT 0");
            if (res.has_value()) {
                rightCols_ = std::move(res.value());
            }
        }
        populateCheckableColumnList(rightColsList_, rightCols_, checkedItemsFromList(rightColsList_));
        for (int r = 0; r < keysTable_->rowCount(); ++r) {
            if (auto* cb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 1))) {
                const QString cur = cb->currentText();
                const QSignalBlocker b(cb);
                cb->clear();
                for (const auto& c : rightCols_) cb->addItem(studio::toQ(c.name));
                cb->setCurrentText(cur);
            }
        }
    }

    void addKeyRow(const JoinKeyPair& kp) {
        int r = keysTable_->rowCount();
        keysTable_->insertRow(r);
        auto* lCb = makeColumnCombo(ctx_.inputColumns, studio::toQ(kp.left_column), keysTable_);
        auto* rCb = makeColumnCombo(rightCols_, studio::toQ(kp.right_column), keysTable_);
        auto* opCb = makeJoinOpCombo(kp.op, kp.null_safe, keysTable_);

        connect(lCb, &QComboBox::currentTextChanged, this, [this](const QString&) {
            schedulePreflight();
            if (!initializing_) setDirty(true);
        });
        connect(rCb, &QComboBox::currentTextChanged, this, [this](const QString&) {
            schedulePreflight();
            if (!initializing_) setDirty(true);
        });
        connect(opCb, &QComboBox::currentIndexChanged, this, [this](int) {
            schedulePreflight();
            if (!initializing_) setDirty(true);
        });

        keysTable_->setCellWidget(r, 0, lCb);
        keysTable_->setCellWidget(r, 1, rCb);
        keysTable_->setCellWidget(r, 2, opCb);
    }

    void schedulePreflight() {
        if (preflightTimer_) preflightTimer_->start();
    }

    void runPreflightAsync() {
        if (!ctx_.engine || ctx_.prevStepSql.trimmed().isEmpty()) return;
        const QString rightRel = joinRightCombo_->currentText().trimmed();
        if (rightRel.isEmpty()) return;

        const auto jt = static_cast<JoinType>(joinTypeCombo_->currentData().toInt());
        const bool isAsof = (jt == JoinType::AsofLeft || jt == JoinType::AsofInner);

        std::vector<JoinKeyPair> keys;
        bool hasNonEqui = false;
        int inequalityCount = 0;
        for (int r = 0; r < keysTable_->rowCount(); ++r) {
            auto* lCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 0));
            auto* rCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 1));
            auto* opCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 2));
            if (!lCb || !rCb) continue;
            std::string lc = studio::toStd(lCb->currentText().trimmed());
            std::string rc = studio::toStd(rCb->currentText().trimmed());
            if (!lc.empty() && !rc.empty()) {
                const auto [op, nullSafe] = decodeJoinOpCombo(opCb);
                if (op != JoinOp::Eq) {
                    hasNonEqui = true;
                    if (op == JoinOp::Gt || op == JoinOp::Gte ||
                        op == JoinOp::Lt || op == JoinOp::Lte) {
                        ++inequalityCount;
                    }
                }
                keys.push_back(JoinKeyPair{std::move(lc), std::move(rc), nullSafe, op});
            }
        }
        if (keys.empty()) {
            preflightGauge_->setIdleMessage(QStringLiteral("请添加至少一对关联键以执行实时匹配率预检。"));
            return;
        }
        if (isAsof && inequalityCount != 1) {
            preflightGauge_->setIdleMessage(
                QStringLiteral("ASOF 最近邻关联需配置且仅配置 1 对排序不等式键（≥ / ≤ / > / <）。"));
            return;
        }
        (void)hasNonEqui;

        if (!preflightScope_) return;
        const uint64_t gen = preflightScope_->nextGen("analyze");
        preflightGauge_->setLoading(QStringLiteral("正在分析左 / 右表关联匹配率与扇出倍数…"));

        const std::string leftSql = studio::toStd(ctx_.prevStepSql);
        const std::string rightStd = studio::toStd(rightRel);

        ctx_.engine->submit_analyze_join(
            preflightScope_->channel("analyze"),
            leftSql, rightStd, std::move(keys),
            preflightScope_->bind<Result<JoinPreflightReport>>(
                "analyze", gen,
                [this](Result<JoinPreflightReport> res) {
                    if (!res.has_value()) {
                        if (res.error().code == ErrorCode::Cancelled) return;
                        preflightGauge_->setError(
                            QStringLiteral("预检暂不可用：%1").arg(studio::toQ(res.error().message)));
                        return;
                    }
                    preflightGauge_->setReport(res.value());
                }),
            jt);
    }

    void applyTheme() {
        setStyleSheet(buildStepEditorQss());
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    std::vector<ColumnSchema> rightCols_;
    bool initializing_ = true;
    bool rightColsExpanded_ = false;

    ResponsiveModeHeader modeHeader_;
    AurryTabBar* modeTabBar_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;

    QVBoxLayout* joinOuterLay_ = nullptr;
    QScrollArea* joinScroll_ = nullptr;
    QVBoxLayout* joinTopGaugeSlot_ = nullptr;
    QVBoxLayout* joinBottomGaugeSlot_ = nullptr;

    QWidget* topConfigHost_ = nullptr;
    QGridLayout* topConfigGrid_ = nullptr;
    QLabel* rightTblLbl_ = nullptr;
    QLabel* joinTypeLbl_ = nullptr;
    QLabel* prefixLbl_ = nullptr;

    QComboBox* joinRightCombo_ = nullptr;
    QComboBox* joinTypeCombo_ = nullptr;
    QLineEdit* rightPrefixEdit_ = nullptr;
    QLabel* asofHintLabel_ = nullptr;
    QSplitter* bodySplit_ = nullptr;
    QTableWidget* keysTable_ = nullptr;
    QLabel* rColsCaption_ = nullptr;
    QPushButton* rColsToggleBtn_ = nullptr;
    QListWidget* rightColsList_ = nullptr;
    JoinPreflightGauge* preflightGauge_ = nullptr;
    QTimer* preflightTimer_ = nullptr;

    QComboBox* setRightCombo_ = nullptr;
    QComboBox* setOpCombo_ = nullptr;
    QCheckBox* byNameCheck_ = nullptr;

    std::unique_ptr<UiChannelScope> preflightScope_;
};

// ============================================================================
// (6) DedupeSampleStepEditor — Dual-Host Responsive Vertical Stack
// ============================================================================

class DedupeSampleStepEditor final : public StepEditorWidget {
public:
    DedupeSampleStepEditor(const StepEditorContext& ctx,
                           const PipelineStep* existing,
                           EditorLayoutMode mode,
                           QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        modeHeader_ = makeResponsiveModeHeader(
            {
                {QStringLiteral("去重 (Deduplicate)"), QString(), false},
                {QStringLiteral("查重 (Find Duplicates)"), QString(), false},
                {QStringLiteral("可复现抽样 (Sample)"), QString(), false},
            },
            {
                {QStringLiteral("去重"), QString(), false},
                {QStringLiteral("查重"), QString(), false},
                {QStringLiteral("可复现抽样"), QString(), false},
            },
            existing ? studio::toQ(existing->label) : QStringLiteral("去重查重与抽样"),
            mode,
            [this](const QString&) {
                if (!initializing_) setDirty(true);
            },
            this);
        modeTabBar_ = modeHeader_.tabBar;
        rootLay->addWidget(modeHeader_.container);

        auto* body = new QWidget(this);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(20, 12, 20, 12);
        bodyLay_->setSpacing(10);

        modeStack_ = new QStackedWidget(body);

        // Mode 0: Deduplicate
        auto* ddScroll = makeStepScrollArea(modeStack_);
        auto* ddPage = new QWidget(ddScroll);
        ddLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, ddPage);
        ddLayout_->setContentsMargins(0, 0, 0, 0);
        ddLayout_->setSpacing(12);
        auto* ddLeft = new QVBoxLayout();
        ddLeft->setSpacing(6);
        ddLeft->addWidget(makeSectionCaption(QStringLiteral("去重判定键列"), ddPage));
        dedupeKeysList_ = new QListWidget(ddPage);
        styleStepList(dedupeKeysList_);
        ddLeft->addWidget(dedupeKeysList_, 1);

        auto* ddRight = new QVBoxLayout();
        ddRight->setSpacing(8);
        auto* keepRow = new QHBoxLayout();
        keepFirstRadio_ = new QRadioButton(QStringLiteral("保留首条 (FIRST)"), ddPage);
        keepLastRadio_ = new QRadioButton(QStringLiteral("保留末条 (LAST)"), ddPage);
        keepFirstRadio_->setChecked(true);
        keepRow->addWidget(makeSectionCaption(QStringLiteral("保留策略"), ddPage));
        keepRow->addWidget(keepFirstRadio_);
        keepRow->addWidget(keepLastRadio_);
        keepRow->addStretch(1);
        ddRight->addLayout(keepRow);

        auto* ordHdr = new QHBoxLayout();
        ordHdr->addWidget(makeSectionCaption(QStringLiteral("组内先后排序依据 (ORDER BY)"), ddPage));
        auto* addOrdBtn = new QPushButton(QStringLiteral("+ 添加"), ddPage);
        auto* rmOrdBtn = new QPushButton(QStringLiteral("移除"), ddPage);
        studio::applyButtonVariant(addOrdBtn, "outline");
        studio::applyButtonVariant(rmOrdBtn, "ghost");
        addOrdBtn->setFixedHeight(24);
        rmOrdBtn->setFixedHeight(24);
        ordHdr->addStretch(1);
        ordHdr->addWidget(addOrdBtn);
        ordHdr->addWidget(rmOrdBtn);
        ddRight->addLayout(ordHdr);

        dedupeOrderTable_ = new QTableWidget(0, 3, ddPage);
        styleStepTable(dedupeOrderTable_);
        dedupeOrderTable_->setMinimumHeight(124);
        dedupeOrderTable_->setHorizontalHeaderLabels(
            {QStringLiteral("排序列"), QStringLiteral("方向"), QStringLiteral("NULL")});
        dedupeOrderTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        ddRight->addWidget(dedupeOrderTable_, 1);

        ddLayout_->addLayout(ddLeft, 2);
        ddLayout_->addLayout(ddRight, 3);
        ddScroll->setWidget(ddPage);
        modeStack_->addWidget(ddScroll);

        // Mode 1: Find Duplicates
        auto* fdScroll = makeStepScrollArea(modeStack_);
        auto* fdPage = new QWidget(fdScroll);
        fdLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, fdPage);
        fdLayout_->setContentsMargins(0, 0, 0, 0);
        fdLayout_->setSpacing(12);
        auto* fdLeft = new QVBoxLayout();
        fdLeft->setSpacing(6);
        fdLeft->addWidget(makeSectionCaption(QStringLiteral("查重判定键列"), fdPage));
        dupKeysList_ = new QListWidget(fdPage);
        styleStepList(dupKeysList_);
        fdLeft->addWidget(dupKeysList_, 1);

        auto* fdForm = new QFormLayout();
        fdForm->setHorizontalSpacing(10);
        fdForm->setVerticalSpacing(10);
        dupIsolateRadio_ = new QRadioButton(QStringLiteral("仅筛出重复记录（附 _dup_count / 组号）"), fdPage);
        dupFlagRadio_ = new QRadioButton(QStringLiteral("保留全部行（附 _is_duplicate 标记列）"), fdPage);
        dupIsolateRadio_->setChecked(true);
        minDupSpin_ = new QSpinBox(fdPage);
        minDupSpin_->setRange(2, 1000000);
        minDupSpin_->setValue(2);
        minDupSpin_->setFixedHeight(28);
        fdForm->addRow(makeSectionCaption(QStringLiteral("输出模式"), fdPage), dupIsolateRadio_);
        fdForm->addRow(QString(), dupFlagRadio_);
        fdForm->addRow(makeSectionCaption(QStringLiteral("最小重复次数"), fdPage), minDupSpin_);

        fdLayout_->addLayout(fdLeft, 2);
        fdLayout_->addLayout(fdForm, 3);
        fdScroll->setWidget(fdPage);
        modeStack_->addWidget(fdScroll);

        // Mode 2: Sample
        auto* spScroll = makeStepScrollArea(modeStack_);
        auto* spPage = new QWidget(spScroll);
        spLayout_ = new QBoxLayout(QBoxLayout::LeftToRight, spPage);
        spLayout_->setContentsMargins(0, 0, 0, 0);
        spLayout_->setSpacing(12);
        auto* spForm = new QFormLayout();
        spForm->setHorizontalSpacing(10);
        spForm->setVerticalSpacing(10);

        sampleMethodCombo_ = new QComboBox(spPage);
        sampleMethodCombo_->setFixedHeight(28);
        sampleMethodCombo_->addItem(QStringLiteral("随机抽样 (Random / Reservoir)"),
                                    static_cast<int>(SampleMethod::Random));
        sampleMethodCombo_->addItem(QStringLiteral("系统等距抽样 (Systematic)"),
                                    static_cast<int>(SampleMethod::Systematic));
        sampleMethodCombo_->addItem(QStringLiteral("分层抽样 (Stratified)"),
                                    static_cast<int>(SampleMethod::Stratified));

        sampleSizeModeCombo_ = new QComboBox(spPage);
        sampleSizeModeCombo_->setFixedHeight(28);
        sampleSizeModeCombo_->addItem(QStringLiteral("固定行数 (Count)"),
                                      static_cast<int>(SampleSizeMode::Count));
        sampleSizeModeCombo_->addItem(QStringLiteral("百分比 (Percent %)"),
                                      static_cast<int>(SampleSizeMode::Percent));

        sampleValueSpin_ = new QDoubleSpinBox(spPage);
        sampleValueSpin_->setRange(0.01, 100000000.0);
        sampleValueSpin_->setDecimals(2);
        sampleValueSpin_->setValue(100.0);
        sampleValueSpin_->setFixedHeight(28);

        seedSpin_ = new QSpinBox(spPage);
        seedSpin_->setRange(0, 2000000000);
        seedSpin_->setValue(42);
        seedSpin_->setFixedHeight(28);
        seedSpin_->setToolTip(QStringLiteral("固定随机种子，确保任何时间复跑都能抽到完全一致的样本行"));

        sampleValueLabel_ = makeSectionCaption(QStringLiteral("抽样行数"), spPage);
        spForm->addRow(makeSectionCaption(QStringLiteral("抽样方法"), spPage), sampleMethodCombo_);
        spForm->addRow(makeSectionCaption(QStringLiteral("抽样规模"), spPage), sampleSizeModeCombo_);
        spForm->addRow(sampleValueLabel_, sampleValueSpin_);
        spForm->addRow(makeSectionCaption(QStringLiteral("随机种子 Seed"), spPage), seedSpin_);

        auto* stratCol = new QVBoxLayout();
        stratCol->setSpacing(6);
        stratCol->addWidget(makeSectionCaption(QStringLiteral("分层依据列（仅分层抽样生效）"), spPage));
        stratifyColsList_ = new QListWidget(spPage);
        styleStepList(stratifyColsList_);
        stratCol->addWidget(stratifyColsList_, 1);

        spLayout_->addLayout(spForm, 3);
        spLayout_->addLayout(stratCol, 2);
        spScroll->setWidget(spPage);
        modeStack_->addWidget(spScroll);

        bodyLay_->addWidget(modeStack_, 1);
        rootLay->addWidget(body, 1);

        auto markChanged = [this]() {
            if (!initializing_) setDirty(true);
        };

        connect(modeTabBar_, &AurryTabBar::currentChanged, this, [this, markChanged](int idx) {
            modeStack_->setCurrentIndex(idx);
            markChanged();
        });
        connect(dedupeKeysList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });
        connect(keepFirstRadio_, &QRadioButton::toggled, this, [markChanged](bool) { markChanged(); });
        connect(keepLastRadio_, &QRadioButton::toggled, this, [markChanged](bool) { markChanged(); });
        connect(dupKeysList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });
        connect(dupIsolateRadio_, &QRadioButton::toggled, this, [markChanged](bool) { markChanged(); });
        connect(dupFlagRadio_, &QRadioButton::toggled, this, [markChanged](bool) { markChanged(); });
        connect(minDupSpin_, &QSpinBox::valueChanged, this, [markChanged](int) { markChanged(); });
        connect(sampleValueSpin_, &QDoubleSpinBox::valueChanged, this, [markChanged](double) { markChanged(); });
        connect(seedSpin_, &QSpinBox::valueChanged, this, [markChanged](int) { markChanged(); });
        connect(stratifyColsList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });

        connect(addOrdBtn, &QPushButton::clicked, this, [this, markChanged]() {
            SortSpec sp;
            if (!ctx_.inputColumns.empty()) sp.column = ctx_.inputColumns.front().name;
            addDedupeOrderRow(sp);
            markChanged();
        });
        connect(rmOrdBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = dedupeOrderTable_->currentRow();
            if (r >= 0) {
                dedupeOrderTable_->removeRow(r);
                markChanged();
            }
        });
        connect(sampleMethodCombo_, &QComboBox::currentIndexChanged, this, [this, markChanged](int) {
            stratifyColsList_->setEnabled(
                static_cast<SampleMethod>(sampleMethodCombo_->currentData().toInt()) ==
                SampleMethod::Stratified);
            updateSampleValueLabel();
            markChanged();
        });
        connect(sampleSizeModeCombo_, &QComboBox::currentIndexChanged, this, [this, markChanged](int) {
            updateSampleValueLabel();
            markChanged();
        });

        applyLayoutMode();
        if (existing && std::holds_alternative<DedupeSampleSpec>(existing->spec)) {
            setSpec(std::get<DedupeSampleSpec>(existing->spec));
        } else {
            setSpec(DedupeSampleSpec{});
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::DedupeSample; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("去重、查重与抽样"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("按键列精准去重、筛查重复记录或执行固定随机种子可复现抽样");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override { return modeHeader_.labelText(); }
    void setStepLabelText(const QString& label) override { modeHeader_.setLabelText(label); }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("所有去重与抽样操作均编译为确定性可复现 SQL");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 460; }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        const int idx = modeStack_->currentIndex();
        if (idx == 0 && dedupeKeysList_) dedupeKeysList_->setFocus(Qt::OtherFocusReason);
        else if (idx == 1 && dupKeysList_) dupKeysList_->setFocus(Qt::OtherFocusReason);
        else if (idx == 2 && sampleMethodCombo_) sampleMethodCombo_->setFocus(Qt::OtherFocusReason);
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<DedupeSampleSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const DedupeSampleSpec& spec) {
        initializing_ = true;
        const int idx = static_cast<int>(spec.mode);
        modeTabBar_->setCurrentIndex(idx, false);
        modeStack_->setCurrentIndex(idx);
        populateCheckableColumnList(dedupeKeysList_, ctx_.inputColumns, spec.key_columns);
        keepFirstRadio_->setChecked(spec.keep == KeepWhich::First);
        keepLastRadio_->setChecked(spec.keep == KeepWhich::Last);
        dedupeOrderTable_->setRowCount(0);
        for (const auto& s : spec.order_by) addDedupeOrderRow(s);

        populateCheckableColumnList(dupKeysList_, ctx_.inputColumns, spec.key_columns);
        dupIsolateRadio_->setChecked(spec.dup_output_mode == DupOutputMode::IsolateOnly);
        dupFlagRadio_->setChecked(spec.dup_output_mode == DupOutputMode::FlagAll);
        minDupSpin_->setValue(std::max(2, spec.min_dup_count));

        sampleMethodCombo_->setCurrentIndex(static_cast<int>(spec.sample_method));
        sampleSizeModeCombo_->setCurrentIndex(static_cast<int>(spec.sample_size_mode));
        sampleValueSpin_->setValue(spec.sample_value);
        seedSpin_->setValue(static_cast<int>(spec.seed));
        populateCheckableColumnList(stratifyColsList_, ctx_.inputColumns, spec.stratify_columns);
        stratifyColsList_->setEnabled(spec.sample_method == SampleMethod::Stratified);
        updateSampleValueLabel();
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        DedupeSampleSpec spec;
        spec.mode = static_cast<DedupeSampleMode>(modeStack_->currentIndex());
        if (spec.mode == DedupeSampleMode::Deduplicate) {
            spec.key_columns = checkedItemsFromList(dedupeKeysList_);
            spec.keep = keepLastRadio_->isChecked() ? KeepWhich::Last : KeepWhich::First;
            spec.order_by = readSortRowsFromTable(dedupeOrderTable_);
        } else if (spec.mode == DedupeSampleMode::FindDuplicates) {
            spec.key_columns = checkedItemsFromList(dupKeysList_);
            spec.dup_output_mode = dupFlagRadio_->isChecked() ? DupOutputMode::FlagAll
                                                              : DupOutputMode::IsolateOnly;
            spec.min_dup_count = minDupSpin_->value();
        } else {
            spec.sample_method = static_cast<SampleMethod>(sampleMethodCombo_->currentData().toInt());
            spec.sample_size_mode =
                static_cast<SampleSizeMode>(sampleSizeModeCombo_->currentData().toInt());
            spec.sample_value = sampleValueSpin_->value();
            spec.seed = seedSpin_->value();
            spec.stratify_columns = checkedItemsFromList(stratifyColsList_);
        }

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::DedupeSample;
        step.label = studio::toStd(stepLabelText().trimmed());
        if (step.label.empty()) step.label = "去重查重与抽样";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

private:
    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        modeHeader_.applyMode(layoutMode_);
        bodyLay_->setContentsMargins(isDrawer ? 14 : 20, 10, isDrawer ? 14 : 20, 10);

        const auto dir = isDrawer ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        ddLayout_->setDirection(dir);
        fdLayout_->setDirection(dir);
        spLayout_->setDirection(dir);

        if (isDrawer) {
            dedupeKeysList_->setFixedHeight(140);
            dupKeysList_->setFixedHeight(148);
            stratifyColsList_->setFixedHeight(132);
        } else {
            dedupeKeysList_->setMinimumHeight(80);
            dedupeKeysList_->setMaximumHeight(QWIDGETSIZE_MAX);
            dupKeysList_->setMinimumHeight(80);
            dupKeysList_->setMaximumHeight(QWIDGETSIZE_MAX);
            stratifyColsList_->setMinimumHeight(80);
            stratifyColsList_->setMaximumHeight(QWIDGETSIZE_MAX);
        }
    }

    void addDedupeOrderRow(const SortSpec& s) {
        addSortRowToTable(dedupeOrderTable_, ctx_.inputColumns, s, [this]() {
            if (!initializing_) setDirty(true);
        });
    }

    void updateSampleValueLabel() {
        if (!sampleValueLabel_) return;
        const auto method = static_cast<SampleMethod>(sampleMethodCombo_->currentData().toInt());
        const auto szMode = static_cast<SampleSizeMode>(sampleSizeModeCombo_->currentData().toInt());
        if (method == SampleMethod::Systematic && szMode == SampleSizeMode::Count) {
            sampleValueLabel_->setText(QStringLiteral("抽样间隔 (每 N 行取 1 行)"));
        } else if (szMode == SampleSizeMode::Percent) {
            sampleValueLabel_->setText(QStringLiteral("抽样比例 (%)"));
        } else {
            sampleValueLabel_->setText(QStringLiteral("抽样行数"));
        }
    }

    void applyTheme() {
        setStyleSheet(buildStepEditorQss());
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    bool initializing_ = true;

    ResponsiveModeHeader modeHeader_;
    AurryTabBar* modeTabBar_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;

    QBoxLayout* ddLayout_ = nullptr;
    QListWidget* dedupeKeysList_ = nullptr;
    QRadioButton* keepFirstRadio_ = nullptr;
    QRadioButton* keepLastRadio_ = nullptr;
    QTableWidget* dedupeOrderTable_ = nullptr;

    QBoxLayout* fdLayout_ = nullptr;
    QListWidget* dupKeysList_ = nullptr;
    QRadioButton* dupIsolateRadio_ = nullptr;
    QRadioButton* dupFlagRadio_ = nullptr;
    QSpinBox* minDupSpin_ = nullptr;

    QBoxLayout* spLayout_ = nullptr;
    QComboBox* sampleMethodCombo_ = nullptr;
    QComboBox* sampleSizeModeCombo_ = nullptr;
    QLabel* sampleValueLabel_ = nullptr;
    QDoubleSpinBox* sampleValueSpin_ = nullptr;
    QSpinBox* seedSpin_ = nullptr;
    QListWidget* stratifyColsList_ = nullptr;
};

// ============================================================================
// (7) SortSliceStepEditor — Dual-Host Responsive Grid Radios & Params
// ============================================================================

class SortSliceStepEditor final : public StepEditorWidget {
public:
    SortSliceStepEditor(const StepEditorContext& ctx,
                        const PipelineStep* existing,
                        EditorLayoutMode mode,
                        QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        inlineNameBar_ = makeInlineNameBar(
            labelEdit_,
            existing ? studio::toQ(existing->label) : QStringLiteral("排序与切片"),
            this);
        rootLay->addWidget(inlineNameBar_);

        auto* scroll = makeStepScrollArea(this);
        auto* body = new QWidget(scroll);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(20, 14, 20, 12);
        bodyLay_->setSpacing(10);

        auto* sortHdr = new QHBoxLayout();
        sortHdr->addWidget(makeSectionCaption(QStringLiteral("多键排序规则 (ORDER BY)"), body));
        auto* addBtn = new QPushButton(QStringLiteral("+ 添加排序键"), body);
        studio::applyButtonVariant(addBtn, "outline");
        addBtn->setFixedHeight(26);
        auto* rmBtn = new QPushButton(QStringLiteral("删除选中"), body);
        studio::applyButtonVariant(rmBtn, "ghost");
        rmBtn->setFixedHeight(26);
        sortHdr->addStretch(1);
        sortHdr->addWidget(addBtn);
        sortHdr->addWidget(rmBtn);
        bodyLay_->addLayout(sortHdr);

        sortTable_ = new QTableWidget(0, 3, body);
        styleStepTable(sortTable_);
        sortTable_->setMinimumHeight(156);
        sortTable_->setHorizontalHeaderLabels(
            {QStringLiteral("排序列"), QStringLiteral("排序方向"), QStringLiteral("空值位置")});
        sortTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        bodyLay_->addWidget(sortTable_, 1);

        sliceDivider_ = makeHairlineDivider(body);
        bodyLay_->addWidget(sliceDivider_);

        sliceGrp_ = new QFrame(body);
        sliceGrp_->setProperty("stepPane", true);
        sgLay_ = new QVBoxLayout(sliceGrp_);
        sgLay_->setContentsMargins(14, 10, 14, 10);
        sgLay_->setSpacing(8);
        sgLay_->addWidget(makeSectionCaption(QStringLiteral("行数切片配置"), sliceGrp_));

        radioGrid_ = new QGridLayout();
        radioGrid_->setContentsMargins(0, 0, 0, 0);
        radioGrid_->setHorizontalSpacing(12);
        radioGrid_->setVerticalSpacing(6);
        sliceNoneRadio_ = new QRadioButton(QStringLiteral("不切片（保留全部）"), sliceGrp_);
        sliceLimitRadio_ = new QRadioButton(QStringLiteral("分页 (LIMIT / OFFSET)"), sliceGrp_);
        sliceTopNRadio_ = new QRadioButton(QStringLiteral("最大 Top-N"), sliceGrp_);
        sliceBottomNRadio_ = new QRadioButton(QStringLiteral("最小 Bottom-N"), sliceGrp_);
        sliceNoneRadio_->setChecked(true);
        sgLay_->addLayout(radioGrid_);

        paramGrid_ = new QGridLayout();
        paramGrid_->setContentsMargins(0, 2, 0, 0);
        paramGrid_->setHorizontalSpacing(8);
        paramGrid_->setVerticalSpacing(8);

        limitLbl_ = makeSectionCaption(QStringLiteral("保留行数 (N)"), sliceGrp_);
        limitSpin_ = new QSpinBox(sliceGrp_);
        limitSpin_->setRange(1, 100000000);
        limitSpin_->setValue(100);
        limitSpin_->setFixedHeight(28);

        offsetLbl_ = makeSectionCaption(QStringLiteral("起始偏移"), sliceGrp_);
        offsetSpin_ = new QSpinBox(sliceGrp_);
        offsetSpin_->setRange(0, 100000000);
        offsetSpin_->setValue(0);
        offsetSpin_->setFixedHeight(28);

        rankLbl_ = makeSectionCaption(QStringLiteral("Top / Bottom 基准列"), sliceGrp_);
        rankColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, sliceGrp_);
        sgLay_->addLayout(paramGrid_);

        partitionLbl_ = makeSectionCaption(QStringLiteral("分组内切片列 (PARTITION BY，留空则全局切片)"), sliceGrp_);
        partitionList_ = new QListWidget(sliceGrp_);
        styleStepList(partitionList_);
        partitionList_->setFixedHeight(88);
        sgLay_->addWidget(partitionLbl_);
        sgLay_->addWidget(partitionList_);

        bodyLay_->addWidget(sliceGrp_);
        scroll->setWidget(body);
        rootLay->addWidget(scroll, 1);

        auto markChanged = [this]() {
            if (!initializing_) setDirty(true);
        };

        connect(labelEdit_, &QLineEdit::textChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(addBtn, &QPushButton::clicked, this, [this, markChanged]() {
            SortSpec sp;
            if (!ctx_.inputColumns.empty()) sp.column = ctx_.inputColumns.front().name;
            addSortKeyRow(sp);
            markChanged();
        });
        connect(rmBtn, &QPushButton::clicked, this, [this, markChanged]() {
            int r = sortTable_->currentRow();
            if (r >= 0) {
                sortTable_->removeRow(r);
                markChanged();
            }
        });
        connect(sliceNoneRadio_, &QRadioButton::toggled, this, [this, markChanged](bool) {
            updateSliceControls();
            markChanged();
        });
        connect(sliceLimitRadio_, &QRadioButton::toggled, this, [this, markChanged](bool) {
            updateSliceControls();
            markChanged();
        });
        connect(sliceTopNRadio_, &QRadioButton::toggled, this, [this, markChanged](bool) {
            updateSliceControls();
            markChanged();
        });
        connect(sliceBottomNRadio_, &QRadioButton::toggled, this, [this, markChanged](bool) {
            updateSliceControls();
            markChanged();
        });
        connect(limitSpin_, &QSpinBox::valueChanged, this, [markChanged](int) { markChanged(); });
        connect(offsetSpin_, &QSpinBox::valueChanged, this, [markChanged](int) { markChanged(); });
        connect(rankColCombo_, &QComboBox::currentTextChanged, this, [markChanged](const QString&) { markChanged(); });
        connect(partitionList_, &QListWidget::itemChanged, this, [markChanged](QListWidgetItem*) { markChanged(); });

        applyLayoutMode();
        if (existing && std::holds_alternative<SortSliceSpec>(existing->spec)) {
            setSpec(std::get<SortSliceSpec>(existing->spec));
        } else {
            SortSliceSpec def;
            if (!ctx_.inputColumns.empty()) {
                def.sort_keys.push_back(SortSpec{ctx_.inputColumns.front().name, false, false});
            }
            setSpec(def);
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::SortSlice; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("排序与切片"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("配置多键排序规则与 LIMIT / OFFSET、Top-N / Bottom-N 切片");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override {
        return labelEdit_ ? labelEdit_->text() : QString();
    }
    void setStepLabelText(const QString& label) override {
        if (!labelEdit_) return;
        const QSignalBlocker b(labelEdit_);
        labelEdit_->setText(label);
    }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("支持多列稳定排序及精确 NULL 位置控制");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 460; }

    void setInlineNameVisible(bool visible) {
        externalNameManaged_ = !visible;
        if (inlineNameBar_) {
            inlineNameBar_->setVisible(visible && layoutMode_ == EditorLayoutMode::SideDrawer);
        }
    }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (sortTable_ && sortTable_->rowCount() > 0) {
            if (auto* w = sortTable_->cellWidget(0, 0)) {
                w->setFocus(Qt::OtherFocusReason);
                return;
            }
        }
        if (sortTable_) sortTable_->setFocus(Qt::OtherFocusReason);
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<SortSliceSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const SortSliceSpec& spec) {
        initializing_ = true;
        sortTable_->setRowCount(0);
        for (const auto& s : spec.sort_keys) addSortKeyRow(s);
        sliceNoneRadio_->setChecked(spec.slice_mode == SliceMode::None);
        sliceLimitRadio_->setChecked(spec.slice_mode == SliceMode::LimitOffset);
        sliceTopNRadio_->setChecked(spec.slice_mode == SliceMode::TopN);
        sliceBottomNRadio_->setChecked(spec.slice_mode == SliceMode::BottomN);
        limitSpin_->setValue(static_cast<int>(std::max<int64_t>(1, spec.limit)));
        offsetSpin_->setValue(static_cast<int>(std::max<int64_t>(0, spec.offset)));
        if (!spec.rank_column.empty()) {
            rankColCombo_->setCurrentText(studio::toQ(spec.rank_column));
        }
        populateCheckableColumnList(partitionList_, ctx_.inputColumns, spec.partition_by);
        updateSliceControls();
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        SortSliceSpec spec;
        spec.sort_keys = readSortRowsFromTable(sortTable_);
        if (sliceLimitRadio_->isChecked()) spec.slice_mode = SliceMode::LimitOffset;
        else if (sliceTopNRadio_->isChecked()) spec.slice_mode = SliceMode::TopN;
        else if (sliceBottomNRadio_->isChecked()) spec.slice_mode = SliceMode::BottomN;
        else spec.slice_mode = SliceMode::None;
        spec.limit = limitSpin_->value();
        spec.offset = offsetSpin_->value();
        spec.rank_column = studio::toStd(rankColCombo_->currentText().trimmed());
        spec.partition_by = checkedItemsFromList(partitionList_);

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::SortSlice;
        step.label = studio::toStd(labelEdit_->text().trimmed());
        if (step.label.empty()) step.label = "排序与切片";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

private:
    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        inlineNameBar_->setVisible(isDrawer && !externalNameManaged_);
        bodyLay_->setContentsMargins(isDrawer ? 16 : 20, 12, isDrawer ? 16 : 20, 12);
        sliceDivider_->setVisible(isDrawer);
        sliceGrp_->setProperty("stepPane", isDrawer ? QVariant(QStringLiteral("flush")) : QVariant(true));
        sgLay_->setContentsMargins(isDrawer ? 0 : 14, isDrawer ? 4 : 10, isDrawer ? 0 : 14, isDrawer ? 4 : 10);
        studio::polishWidget(sliceGrp_);

        while (radioGrid_->count() > 0) radioGrid_->takeAt(0);
        while (paramGrid_->count() > 0) paramGrid_->takeAt(0);

        if (isDrawer) {
            radioGrid_->addWidget(sliceNoneRadio_, 0, 0);
            radioGrid_->addWidget(sliceLimitRadio_, 0, 1);
            radioGrid_->addWidget(sliceTopNRadio_, 1, 0);
            radioGrid_->addWidget(sliceBottomNRadio_, 1, 1);

            paramGrid_->addWidget(limitLbl_, 0, 0);
            paramGrid_->addWidget(limitSpin_, 0, 1);
            paramGrid_->addWidget(offsetLbl_, 0, 2);
            paramGrid_->addWidget(offsetSpin_, 0, 3);
            paramGrid_->addWidget(rankLbl_, 1, 0);
            paramGrid_->addWidget(rankColCombo_, 1, 1, 1, 3);
            paramGrid_->setColumnStretch(0, 0);
            paramGrid_->setColumnStretch(1, 1);
            paramGrid_->setColumnStretch(2, 0);
            paramGrid_->setColumnStretch(3, 1);
        } else {
            radioGrid_->addWidget(sliceNoneRadio_, 0, 0);
            radioGrid_->addWidget(sliceLimitRadio_, 0, 1);
            radioGrid_->addWidget(sliceTopNRadio_, 0, 2);
            radioGrid_->addWidget(sliceBottomNRadio_, 0, 3);

            paramGrid_->addWidget(limitLbl_, 0, 0);
            paramGrid_->addWidget(limitSpin_, 0, 1);
            paramGrid_->addWidget(offsetLbl_, 0, 2);
            paramGrid_->addWidget(offsetSpin_, 0, 3);
            paramGrid_->addWidget(rankLbl_, 0, 4);
            paramGrid_->addWidget(rankColCombo_, 0, 5);
            paramGrid_->setColumnStretch(0, 0);
            paramGrid_->setColumnStretch(1, 0);
            paramGrid_->setColumnStretch(2, 0);
            paramGrid_->setColumnStretch(3, 0);
            paramGrid_->setColumnStretch(4, 0);
            paramGrid_->setColumnStretch(5, 1);
        }
    }

    void addSortKeyRow(const SortSpec& s) {
        addSortRowToTable(sortTable_, ctx_.inputColumns, s, [this]() {
            if (!initializing_) setDirty(true);
        });
    }

    void updateSliceControls() {
        const bool isNone = sliceNoneRadio_->isChecked();
        const bool isLimit = sliceLimitRadio_->isChecked();
        const bool isTopBot = sliceTopNRadio_->isChecked() || sliceBottomNRadio_->isChecked();
        limitSpin_->setEnabled(!isNone);
        offsetSpin_->setEnabled(isLimit);
        rankColCombo_->setEnabled(isTopBot);
        if (partitionList_) partitionList_->setEnabled(!isNone);
    }

    void applyTheme() {
        setStyleSheet(buildStepEditorQss());
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    bool initializing_ = true;
    bool externalNameManaged_ = false;

    QWidget* inlineNameBar_ = nullptr;
    QLineEdit* labelEdit_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QTableWidget* sortTable_ = nullptr;
    QFrame* sliceDivider_ = nullptr;
    QFrame* sliceGrp_ = nullptr;
    QVBoxLayout* sgLay_ = nullptr;
    QGridLayout* radioGrid_ = nullptr;
    QGridLayout* paramGrid_ = nullptr;

    QRadioButton* sliceNoneRadio_ = nullptr;
    QRadioButton* sliceLimitRadio_ = nullptr;
    QRadioButton* sliceTopNRadio_ = nullptr;
    QRadioButton* sliceBottomNRadio_ = nullptr;
    QLabel* limitLbl_ = nullptr;
    QLabel* offsetLbl_ = nullptr;
    QLabel* rankLbl_ = nullptr;
    QSpinBox* limitSpin_ = nullptr;
    QSpinBox* offsetSpin_ = nullptr;
    QComboBox* rankColCombo_ = nullptr;
    QLabel* partitionLbl_ = nullptr;
    QListWidget* partitionList_ = nullptr;
};

// ============================================================================
// (8) RawSqlStepEditor — Dual-Host Native SQL Node
// ============================================================================

class RawSqlStepEditor final : public StepEditorWidget {
public:
    RawSqlStepEditor(const StepEditorContext& ctx,
                     const PipelineStep* existing,
                     EditorLayoutMode mode,
                     QWidget* parent)
        : StepEditorWidget(parent), ctx_(ctx) {
        layoutMode_ = mode;
        stepId_ = existing ? existing->id : generate_id("stp");

        auto* rootLay = new QVBoxLayout(this);
        rootLay->setContentsMargins(0, 0, 0, 0);
        rootLay->setSpacing(0);

        inlineNameBar_ = makeInlineNameBar(
            labelEdit_,
            existing ? studio::toQ(existing->label) : QStringLiteral("原生 SQL 节点"),
            this);
        rootLay->addWidget(inlineNameBar_);

        auto* body = new QWidget(this);
        body->setObjectName(QStringLiteral("stepBody"));
        bodyLay_ = new QVBoxLayout(body);
        bodyLay_->setContentsMargins(20, 14, 20, 12);
        bodyLay_->setSpacing(10);

        banner_ = new QLabel(
            QStringLiteral("提示：使用 _prev 代表上一步流水线输出表（如 SELECT * FROM _prev WHERE ...），也可直接 JOIN 目录中的任意表或视图。"),
            body);
        banner_->setObjectName(QStringLiteral("rawSqlTipBanner"));
        banner_->setFont(ThemeManager::instance().captionFont(12));
        banner_->setWordWrap(true);
        bodyLay_->addWidget(banner_);

        auto* toolRow = new QHBoxLayout();
        toolRow->setContentsMargins(0, 0, 0, 0);
        toolRow->setSpacing(6);
        toolRow->addWidget(makeSectionCaption(QStringLiteral("SQL 转换逻辑（⌘↵ 应用）"), body));
        toolRow->addStretch(1);
        auto* fmtBtn = new QPushButton(QStringLiteral("格式化 SQL"), body);
        studio::applyButtonVariant(fmtBtn, "outline");
        fmtBtn->setFixedHeight(26);
        fmtBtn->setCursor(Qt::PointingHandCursor);
        toolRow->addWidget(fmtBtn);
        bodyLay_->addLayout(toolRow);

        if (!ctx_.inputColumns.empty()) {
            auto* chipScroll = new QScrollArea(body);
            chipScroll->setProperty("stepScroll", true);
            chipScroll->setWidgetResizable(true);
            chipScroll->setFixedHeight(38);
            chipScroll->setFrameShape(QFrame::NoFrame);
            chipScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            auto* host = new QWidget(chipScroll);
            auto* row = new QHBoxLayout(host);
            row->setContentsMargins(0, 2, 0, 2);
            row->setSpacing(6);
            for (const auto& c : ctx_.inputColumns) {
                auto* chip = new QPushButton(studio::toQ(c.name), host);
                chip->setProperty("chip", true);
                chip->setFixedHeight(26);
                connect(chip, &QPushButton::clicked, this, [this, cn = c.name]() {
                    sqlEdit_->insertPlainText(studio::toQ(quote_ident(cn)));
                    sqlEdit_->setFocus(Qt::OtherFocusReason);
                });
                row->addWidget(chip);
            }
            row->addStretch(1);
            chipScroll->setWidget(host);
            bodyLay_->addWidget(chipScroll);
        }

        sqlEdit_ = new QPlainTextEdit(body);
        sqlEdit_->setFont(ThemeManager::instance().codeFont(13));
        highlighter_ = new DuckDbSqlHighlighter(sqlEdit_->document());
        bodyLay_->addWidget(sqlEdit_, 1);
        rootLay->addWidget(body, 1);

        connect(labelEdit_, &QLineEdit::textChanged, this, [this](const QString&) {
            if (!initializing_) setDirty(true);
        });
        connect(sqlEdit_, &QPlainTextEdit::textChanged, this, [this]() {
            if (!initializing_) setDirty(true);
        });
        connect(fmtBtn, &QPushButton::clicked, this, [this]() {
            if (ctx_.compiler) {
                sqlEdit_->setPlainText(
                    studio::toQ(ctx_.compiler->format_sql(studio::toStd(sqlEdit_->toPlainText()))));
            }
        });

        applyLayoutMode();
        if (existing && std::holds_alternative<RawSqlSpec>(existing->spec)) {
            setSpec(std::get<RawSqlSpec>(existing->spec));
        } else {
            setSpec(RawSqlSpec{"SELECT *\nFROM _prev"});
        }
        applyTheme();
        installSubmitShortcutOnSubtree(this);
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] StepKind stepKind() const noexcept override { return StepKind::RawSql; }
    [[nodiscard]] QString headerTitle() const override { return QStringLiteral("内联原生 SQL 节点"); }
    [[nodiscard]] QString headerSubtitle() const override {
        return QStringLiteral("基于 _prev 引用上一步结果，自由编排 DuckDB SQL 转换逻辑");
    }
    [[nodiscard]] QString primaryActionLabel() const override { return QStringLiteral("应用步骤"); }
    [[nodiscard]] QString stepLabelText() const override {
        return labelEdit_ ? labelEdit_->text() : QString();
    }
    void setStepLabelText(const QString& label) override {
        if (!labelEdit_) return;
        const QSignalBlocker b(labelEdit_);
        labelEdit_->setText(label);
    }
    [[nodiscard]] QString statusText() const override {
        return QStringLiteral("原生 SQL 节点自动嵌入下游 CTE 流水线");
    }
    [[nodiscard]] int preferredDrawerWidth() const noexcept override { return 460; }

    void setInlineNameVisible(bool visible) {
        externalNameManaged_ = !visible;
        if (inlineNameBar_) {
            inlineNameBar_->setVisible(visible && layoutMode_ == EditorLayoutMode::SideDrawer);
        }
    }

    void setLayoutMode(EditorLayoutMode mode) override {
        if (layoutMode_ == mode) return;
        layoutMode_ = mode;
        applyLayoutMode();
    }

    void focusPrimaryField() override {
        if (sqlEdit_) sqlEdit_->setFocus(Qt::OtherFocusReason);
    }

    void setStep(const PipelineStep& step) override {
        if (const auto* s = std::get_if<RawSqlSpec>(&step.spec)) setSpec(*s);
    }

    void setSpec(const RawSqlSpec& spec) {
        initializing_ = true;
        sqlEdit_->setPlainText(studio::toQ(spec.sql));
        initializing_ = false;
        setDirty(false);
    }

    [[nodiscard]] PipelineStep buildStep() const override {
        RawSqlSpec spec;
        spec.sql = studio::toStd(sqlEdit_->toPlainText().trimmed());
        if (spec.sql.empty()) spec.sql = "SELECT * FROM _prev";

        PipelineStep step;
        step.id = stepId_;
        step.kind = StepKind::RawSql;
        step.label = studio::toStd(labelEdit_->text().trimmed());
        if (step.label.empty()) step.label = "原生 SQL 节点";
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

private:
    void applyLayoutMode() {
        const bool isDrawer = (layoutMode_ == EditorLayoutMode::SideDrawer);
        inlineNameBar_->setVisible(isDrawer && !externalNameManaged_);
        bodyLay_->setContentsMargins(isDrawer ? 16 : 20, 12, isDrawer ? 16 : 20, 12);
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        setStyleSheet(buildStepEditorQss());
        if (banner_) {
            banner_->setStyleSheet(
                QStringLiteral("background: %1; color: %2; border: 1px solid %3; "
                               "border-radius: 6px; padding: 8px 12px; font-size: 12px;")
                    .arg(p.bg_subtle.name(), p.text_secondary.name(), p.border_hairline.name()));
        }
        update();
    }

    StepEditorContext ctx_;
    std::string stepId_;
    bool initializing_ = true;
    bool externalNameManaged_ = false;

    QWidget* inlineNameBar_ = nullptr;
    QLineEdit* labelEdit_ = nullptr;
    QVBoxLayout* bodyLay_ = nullptr;
    QLabel* banner_ = nullptr;
    QPlainTextEdit* sqlEdit_ = nullptr;
    DuckDbSqlHighlighter* highlighter_ = nullptr;
};

// ============================================================================
// Dual-Host Factory: createStepEditorWidget(...)
// ============================================================================

std::unique_ptr<StepEditorWidget> createStepEditorWidget(StepKind kind,
                                                         const PipelineStep* existing,
                                                         const StepEditorContext& ctx,
                                                         EditorLayoutMode layoutMode,
                                                         QWidget* parent) {
    switch (kind) {
        case StepKind::ColumnOps:
            return std::make_unique<ColumnOpsStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::Filter:
            return std::make_unique<FilterStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::ComputeWindow:
            return std::make_unique<ComputeWindowStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::AggregatePivot:
            return std::make_unique<AggregatePivotStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::JoinSetOp:
            return std::make_unique<JoinSetOpStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::DedupeSample:
            return std::make_unique<DedupeSampleStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::SortSlice:
            return std::make_unique<SortSliceStepEditor>(ctx, existing, layoutMode, parent);
        case StepKind::RawSql:
            return std::make_unique<RawSqlStepEditor>(ctx, existing, layoutMode, parent);
    }
    return nullptr;
}

} // namespace aurry::ui
