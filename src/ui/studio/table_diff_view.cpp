#include "ui/studio/table_diff_view.hpp"

#include "core/sql_utils.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace aurry::ui {

TableDiffView::TableDiffView(IQueryEngine* engine,
                             IPipelineCompiler* compiler,
                             IIngestService* ingest,
                             QWidget* parent)
    : QWidget(parent), engine_(engine), compiler_(compiler), ingest_(ingest) {
    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // 顶部极简配置条 + 大字号等宽指标卡片区
    auto* headerWrap = new QWidget(this);
    headerWrap->setObjectName(QStringLiteral("diffConfigBar"));
    auto* cfgLay = new QVBoxLayout(headerWrap);
    cfgLay->setContentsMargins(16, 12, 16, 12);
    cfgLay->setSpacing(12);

    // 第 1 行：单行精炼配置条
    auto* row1 = new QHBoxLayout();
    row1->setSpacing(8);

    auto makeLbl = [&](const QString& t) {
        auto* l = new QLabel(t, headerWrap);
        l->setProperty("secondary", true);
        return l;
    };

    leftCombo_ = new QComboBox(headerWrap);
    leftCombo_->setMinimumWidth(148);
    rightCombo_ = new QComboBox(headerWrap);
    rightCombo_->setMinimumWidth(148);

    keyColsBtn_ = new QPushButton(QStringLiteral("主键列: 未选择"), headerWrap);
    keyColsBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(keyColsBtn_, "ghost");

    compareColsBtn_ = new QPushButton(QStringLiteral("对比列: 全部共同列"), headerWrap);
    compareColsBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(compareColsBtn_, "ghost");

    toleranceSpin_ = new QDoubleSpinBox(headerWrap);
    toleranceSpin_->setRange(0.0, 1e9);
    toleranceSpin_->setDecimals(4);
    toleranceSpin_->setSingleStep(0.01);
    toleranceSpin_->setValue(0.0);
    toleranceSpin_->setMaximumWidth(90);
    toleranceSpin_->setToolTip(QStringLiteral("数值差异绝对值不超过此容差时视为一致"));

    ignoreWsCheck_ = new QCheckBox(QStringLiteral("忽略空白"), headerWrap);
    ignoreCaseCheck_ = new QCheckBox(QStringLiteral("忽略大小写"), headerWrap);

    runBtn_ = new QPushButton(QStringLiteral("开始对比"), headerWrap);
    runBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(runBtn_, "primary");

    exportBtn_ = new QPushButton(QStringLiteral("导出"), headerWrap);
    exportBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(exportBtn_, "ghost");

    row1->addWidget(makeLbl(QStringLiteral("基准表")));
    row1->addWidget(leftCombo_);
    row1->addWidget(makeLbl(QStringLiteral("对比表")));
    row1->addWidget(rightCombo_);
    row1->addWidget(keyColsBtn_);
    row1->addWidget(compareColsBtn_);
    row1->addWidget(makeLbl(QStringLiteral("容差")));
    row1->addWidget(toleranceSpin_);
    row1->addWidget(ignoreWsCheck_);
    row1->addWidget(ignoreCaseCheck_);
    row1->addStretch(1);
    row1->addWidget(exportBtn_);
    row1->addWidget(runBtn_);
    cfgLay->addLayout(row1);

    // 第 2 行：大字号等宽指标筛选卡片（总计 / 新增 / 删除 / 变更 / 一致）
    auto* kpiRow = new QHBoxLayout();
    kpiRow->setSpacing(10);

    auto makeKpiCard = [&](const QString& label, const QString& statusVal) -> KpiCardWidgets {
        KpiCardWidgets w;
        w.button = new QPushButton(headerWrap);
        w.button->setCheckable(true);
        w.button->setCursor(Qt::PointingHandCursor);
        w.button->setFixedHeight(68);
        w.button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        w.button->setMinimumWidth(124);

        auto* lay = new QVBoxLayout(w.button);
        lay->setContentsMargins(14, 9, 14, 9);
        lay->setSpacing(4);

        auto* top = new QHBoxLayout();
        top->setContentsMargins(0, 0, 0, 0);
        top->setSpacing(6);
        w.dot = new QLabel(w.button);
        w.dot->setFixedSize(8, 8);
        w.dot->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        w.title = new QLabel(label, w.button);
        w.title->setFixedHeight(16);
        w.title->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        top->addWidget(w.dot, 0, Qt::AlignVCenter);
        top->addWidget(w.title, 0, Qt::AlignVCenter);
        top->addStretch(1);

        w.count = new QLabel(QStringLiteral("0"), w.button);
        w.count->setFixedHeight(26);
        w.count->setFont(ThemeManager::instance().monoFont(22, true));
        w.count->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        lay->addLayout(top);
        lay->addWidget(w.count);

        connect(w.button, &QPushButton::clicked, this, [this, statusVal]() {
            setStatusFilter(statusVal);
        });
        return w;
    };

    cardAll_ = makeKpiCard(QStringLiteral("总计行"), QString());
    cardAll_.button->setChecked(true);
    cardAdded_ = makeKpiCard(QStringLiteral("新增"), QStringLiteral("新增"));
    cardRemoved_ = makeKpiCard(QStringLiteral("删除"), QStringLiteral("删除"));
    cardChanged_ = makeKpiCard(QStringLiteral("变更"), QStringLiteral("变更"));
    cardUnchanged_ = makeKpiCard(QStringLiteral("一致"), QStringLiteral("一致"));

    kpiRow->addWidget(cardAll_.button, 1);
    kpiRow->addWidget(cardAdded_.button, 1);
    kpiRow->addWidget(cardRemoved_.button, 1);
    kpiRow->addWidget(cardChanged_.button, 1);
    kpiRow->addWidget(cardUnchanged_.button, 1);
    cfgLay->addLayout(kpiRow);

    infoLabel_ = new QLabel(QStringLiteral("选择基准表、对比表及主键列，点击「开始对比」查看逐行差异"),
                            headerWrap);
    cfgLay->addWidget(infoLabel_);

    mainLay->addWidget(headerWrap);

    diffGrid_ = new DataGridView(engine_, this);
    diffGrid_->setDiffHighlightMode(true);
    mainLay->addWidget(diffGrid_, 1);

    connect(leftCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!reloadingCombos_) reloadCommonColumns();
    });
    connect(rightCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!reloadingCombos_) reloadCommonColumns();
    });
    connect(keyColsBtn_, &QPushButton::clicked, this, [this]() { pickColumnsDialog(true); });
    connect(compareColsBtn_, &QPushButton::clicked, this, [this]() { pickColumnsDialog(false); });
    connect(runBtn_, &QPushButton::clicked, this, &TableDiffView::runDiff);
    connect(exportBtn_, &QPushButton::clicked, this, &TableDiffView::exportDiffResult);
    connect(diffGrid_, &DataGridView::selectionStatsChanged, this,
            &TableDiffView::selectionStatsChanged);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    applyTheme();
}

void TableDiffView::refreshRelations() {
    if (!engine_) return;
    const QString prevL = leftCombo_->currentText();
    const QString prevR = rightCombo_->currentText();

    reloadingCombos_ = true;
    leftCombo_->clear();
    rightCombo_->clear();
    auto res = engine_->list_relations();
    if (res.has_value()) {
        for (const auto& rel : res.value()) {
            const QString name = studio::toQ(rel.name);
            leftCombo_->addItem(name);
            rightCombo_->addItem(name);
        }
    }
    int idxL = leftCombo_->findText(prevL);
    int idxR = rightCombo_->findText(prevR);
    if (idxL >= 0) leftCombo_->setCurrentIndex(idxL);
    if (idxR >= 0) {
        rightCombo_->setCurrentIndex(idxR);
    } else if (rightCombo_->count() > 1) {
        rightCombo_->setCurrentIndex(1);
    }
    reloadingCombos_ = false;
    reloadCommonColumns();
}

void TableDiffView::setThousandSeparatorEnabled(bool enabled) {
    if (diffGrid_) diffGrid_->setThousandSeparatorEnabled(enabled);
}

void TableDiffView::setSpec(const TableDiffSpec& spec) {
    reloadingCombos_ = true;
    if (!spec.left_relation.empty()) {
        int i = leftCombo_->findText(studio::toQ(spec.left_relation));
        if (i < 0) {
            leftCombo_->addItem(studio::toQ(spec.left_relation));
            i = leftCombo_->count() - 1;
        }
        leftCombo_->setCurrentIndex(i);
    }
    if (!spec.right_relation.empty()) {
        int i = rightCombo_->findText(studio::toQ(spec.right_relation));
        if (i < 0) {
            rightCombo_->addItem(studio::toQ(spec.right_relation));
            i = rightCombo_->count() - 1;
        }
        rightCombo_->setCurrentIndex(i);
    }
    reloadingCombos_ = false;
    reloadCommonColumns();

    selectedKeys_ = spec.key_columns;
    selectedCompareCols_ = spec.compare_columns;
    toleranceSpin_->setValue(spec.numeric_tolerance);
    ignoreWsCheck_->setChecked(spec.ignore_whitespace);
    ignoreCaseCheck_->setChecked(spec.ignore_case);
    activeStatusFilter_ = studio::toQ(spec.status_filter);
    updatePickerButtonTexts();
    updateKpiCards();
}

TableDiffSpec TableDiffView::currentSpec() const {
    TableDiffSpec spec;
    spec.left_relation = studio::toStd(leftCombo_->currentText());
    spec.right_relation = studio::toStd(rightCombo_->currentText());
    spec.key_columns = selectedKeys_;
    if (selectedCompareCols_.empty()) {
        std::set<std::string> keySet(selectedKeys_.begin(), selectedKeys_.end());
        for (const auto& c : commonColumns_) {
            if (!keySet.contains(c)) spec.compare_columns.push_back(c);
        }
    } else {
        spec.compare_columns = selectedCompareCols_;
    }
    spec.numeric_tolerance = toleranceSpin_->value();
    spec.ignore_whitespace = ignoreWsCheck_->isChecked();
    spec.ignore_case = ignoreCaseCheck_->isChecked();
    spec.status_filter = studio::toStd(activeStatusFilter_);
    return spec;
}

void TableDiffView::reloadCommonColumns() {
    commonColumns_.clear();
    if (!engine_) return;
    const QString l = leftCombo_->currentText().trimmed();
    const QString r = rightCombo_->currentText().trimmed();
    if (l.isEmpty() || r.isEmpty()) return;

    auto lCols = engine_->describe_sql("SELECT * FROM " + quote_ident(studio::toStd(l)) + " LIMIT 0");
    auto rCols = engine_->describe_sql("SELECT * FROM " + quote_ident(studio::toStd(r)) + " LIMIT 0");
    if (!lCols.has_value() || !rCols.has_value()) return;

    std::set<std::string> rSet;
    for (const auto& c : rCols.value()) rSet.insert(c.name);
    for (const auto& c : lCols.value()) {
        if (rSet.contains(c.name)) {
            commonColumns_.push_back(c.name);
        }
    }

    std::set<std::string> commonSet(commonColumns_.begin(), commonColumns_.end());
    std::erase_if(selectedKeys_, [&](const std::string& k) { return !commonSet.contains(k); });
    std::erase_if(selectedCompareCols_,
                  [&](const std::string& c) { return !commonSet.contains(c); });
    if (selectedKeys_.empty() && !commonColumns_.empty()) {
        selectedKeys_.push_back(commonColumns_.front());
    }
    updatePickerButtonTexts();
}

void TableDiffView::pickColumnsDialog(bool isKeyPicker) {
    QDialog dlg(this);
    dlg.setWindowTitle(isKeyPicker ? QStringLiteral("选择主键列（支持多列联合主键）")
                                   : QStringLiteral("选择对比值列（留空表示全部共同非主键列）"));
    dlg.resize(380, 400);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(20, 18, 20, 18);
    lay->setSpacing(12);
    auto* list = new QListWidget(&dlg);

    std::set<std::string> cur(isKeyPicker ? selectedKeys_.begin() : selectedCompareCols_.begin(),
                              isKeyPicker ? selectedKeys_.end() : selectedCompareCols_.end());
    for (const auto& c : commonColumns_) {
        auto* it = new QListWidgetItem(studio::toQ(c), list);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(cur.contains(c) ? Qt::Checked : Qt::Unchecked);
    }
    lay->addWidget(list, 1);

    auto* row = new QHBoxLayout();
    auto* allBtn = new QPushButton(QStringLiteral("全选"), &dlg);
    studio::applyButtonVariant(allBtn, "ghost");
    auto* noneBtn = new QPushButton(QStringLiteral("清空"), &dlg);
    studio::applyButtonVariant(noneBtn, "ghost");
    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), &dlg);
    studio::applyButtonVariant(cancelBtn, "ghost");
    auto* okBtn = new QPushButton(QStringLiteral("确定"), &dlg);
    studio::applyButtonVariant(okBtn, "primary");
    row->addWidget(allBtn);
    row->addWidget(noneBtn);
    row->addStretch(1);
    row->addWidget(cancelBtn);
    row->addWidget(okBtn);
    lay->addLayout(row);

    connect(allBtn, &QPushButton::clicked, &dlg, [list]() {
        for (int i = 0; i < list->count(); ++i) list->item(i)->setCheckState(Qt::Checked);
    });
    connect(noneBtn, &QPushButton::clicked, &dlg, [list]() {
        for (int i = 0; i < list->count(); ++i) list->item(i)->setCheckState(Qt::Unchecked);
    });
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    if (dlg.exec() == QDialog::Accepted) {
        std::vector<std::string> chosen;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->checkState() == Qt::Checked) {
                chosen.push_back(studio::toStd(list->item(i)->text()));
            }
        }
        if (isKeyPicker) {
            selectedKeys_ = std::move(chosen);
        } else {
            selectedCompareCols_ = std::move(chosen);
        }
        updatePickerButtonTexts();
    }
}

void TableDiffView::updatePickerButtonTexts() {
    if (selectedKeys_.empty()) {
        keyColsBtn_->setText(QStringLiteral("主键列: 未选择"));
    } else {
        QStringList ks;
        for (size_t i = 0; i < selectedKeys_.size() && i < 2; ++i) {
            ks << studio::toQ(selectedKeys_[i]);
        }
        QString s = ks.join(QStringLiteral(", "));
        if (selectedKeys_.size() > 2) s += QStringLiteral(" 等%1列").arg(selectedKeys_.size());
        keyColsBtn_->setText(QStringLiteral("主键: %1").arg(s));
    }

    if (selectedCompareCols_.empty()) {
        compareColsBtn_->setText(QStringLiteral("对比列: 全部共同列"));
    } else {
        compareColsBtn_->setText(
            QStringLiteral("对比列: 已选 %1 列").arg(selectedCompareCols_.size()));
    }
}

void TableDiffView::runDiff() {
    if (!engine_ || !compiler_) return;
    TableDiffSpec spec = currentSpec();
    if (spec.left_relation.empty() || spec.right_relation.empty()) {
        infoLabel_->setText(QStringLiteral("请先选择基准表和对比表。"));
        return;
    }
    if (spec.key_columns.empty()) {
        infoLabel_->setText(QStringLiteral("请至少选择一个共同列作为主键列。"));
        return;
    }

    TableDiffSpec summarySpec = spec;
    summarySpec.status_filter.clear();
    auto sumSqlRes = compiler_->compile_table_diff_summary(summarySpec);
    if (!sumSqlRes.has_value()) {
        infoLabel_->setText(
            QStringLiteral("表对比编译失败: %1").arg(studio::toQ(sumSqlRes.error().full_message())));
        return;
    }

    auto sumExec = engine_->execute_sync(sumSqlRes.value(), 100);
    lastSummary_ = TableDiffSummary{};
    if (sumExec.has_value() && !sumExec->rows.empty()) {
        auto parseI64 = [](const std::string& s) -> int64_t {
            try {
                return std::stoll(s);
            } catch (...) {
                return 0;
            }
        };
        if (sumExec->columns.size() >= 4 && sumExec->rows.size() == 1) {
            for (size_t c = 0; c < sumExec->columns.size() && c < sumExec->rows[0].size(); ++c) {
                const std::string& cn = sumExec->columns[c].name;
                int64_t val = parseI64(sumExec->rows[0][c].text);
                if (cn.find("total") != std::string::npos || cn.find("总") != std::string::npos) {
                    lastSummary_.total_rows = val;
                } else if (cn.find("add") != std::string::npos || cn.find("新增") != std::string::npos) {
                    lastSummary_.added_rows = val;
                } else if (cn.find("remov") != std::string::npos || cn.find("del") != std::string::npos ||
                           cn.find("删除") != std::string::npos) {
                    lastSummary_.removed_rows = val;
                } else if (cn.find("unchang") != std::string::npos || cn.find("一致") != std::string::npos) {
                    lastSummary_.unchanged_rows = val;
                } else if (cn.find("chang") != std::string::npos || cn.find("变更") != std::string::npos) {
                    lastSummary_.changed_rows = val;
                }
            }
            if (lastSummary_.total_rows == 0) {
                lastSummary_.total_rows = lastSummary_.added_rows + lastSummary_.removed_rows +
                                          lastSummary_.changed_rows + lastSummary_.unchanged_rows;
            }
        } else {
            for (const auto& row : sumExec->rows) {
                if (row.size() < 2) continue;
                const std::string& st = row[0].text;
                int64_t cnt = parseI64(row[1].text);
                if (st == "新增") lastSummary_.added_rows = cnt;
                else if (st == "删除") lastSummary_.removed_rows = cnt;
                else if (st == "变更") lastSummary_.changed_rows = cnt;
                else if (st == "一致") lastSummary_.unchanged_rows = cnt;
            }
            lastSummary_.total_rows = lastSummary_.added_rows + lastSummary_.removed_rows +
                                      lastSummary_.changed_rows + lastSummary_.unchanged_rows;
        }
    }
    updateKpiCards();

    auto diffSqlRes = compiler_->compile_table_diff(spec);
    if (!diffSqlRes.has_value()) {
        infoLabel_->setText(
            QStringLiteral("表对比 SQL 生成失败: %1")
                .arg(studio::toQ(diffSqlRes.error().full_message())));
        return;
    }
    lastDiffSql_ = studio::toQ(diffSqlRes.value());
    diffGrid_->setDiffHighlightMode(true);
    diffGrid_->setQuery(lastDiffSql_, QStringLiteral("table_diff_grid"));

    const QString summaryMsg = QStringLiteral("对比完成：共 %1 行 · 新增 %2 · 删除 %3 · 变更 %4 · 一致 %5（点击上方指标卡可快速筛选）")
                                   .arg(studio::formatGroupedInt(lastSummary_.total_rows))
                                   .arg(studio::formatGroupedInt(lastSummary_.added_rows))
                                   .arg(studio::formatGroupedInt(lastSummary_.removed_rows))
                                   .arg(studio::formatGroupedInt(lastSummary_.changed_rows))
                                   .arg(studio::formatGroupedInt(lastSummary_.unchanged_rows));
    infoLabel_->setText(summaryMsg);
    emit statusMessageChanged(summaryMsg);
}

void TableDiffView::setStatusFilter(const QString& status) {
    activeStatusFilter_ = status;
    updateKpiCards();
    if (!lastDiffSql_.isEmpty() && compiler_) {
        auto spec = currentSpec();
        auto sqlRes = compiler_->compile_table_diff(spec);
        if (sqlRes.has_value()) {
            lastDiffSql_ = studio::toQ(sqlRes.value());
            diffGrid_->setQuery(lastDiffSql_, QStringLiteral("table_diff_grid"));
        }
    }
}

void TableDiffView::showFindBar() {
    if (diffGrid_) diffGrid_->showFindBar();
}

void TableDiffView::updateKpiCards() {
    cardAll_.count->setText(studio::formatGroupedInt(lastSummary_.total_rows));
    cardAdded_.count->setText(studio::formatGroupedInt(lastSummary_.added_rows));
    cardRemoved_.count->setText(studio::formatGroupedInt(lastSummary_.removed_rows));
    cardChanged_.count->setText(studio::formatGroupedInt(lastSummary_.changed_rows));
    cardUnchanged_.count->setText(studio::formatGroupedInt(lastSummary_.unchanged_rows));

    cardAll_.button->setChecked(activeStatusFilter_.isEmpty());
    cardAdded_.button->setChecked(activeStatusFilter_ == QStringLiteral("新增"));
    cardRemoved_.button->setChecked(activeStatusFilter_ == QStringLiteral("删除"));
    cardChanged_.button->setChecked(activeStatusFilter_ == QStringLiteral("变更"));
    cardUnchanged_.button->setChecked(activeStatusFilter_ == QStringLiteral("一致"));
}

void TableDiffView::exportDiffResult() {
    if (lastDiffSql_.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("请先执行表对比，再导出对比结果。"));
        return;
    }
    ExportDialog dlg(ingest_, lastDiffSql_, QStringLiteral("table_diff_result"), this);
    dlg.exec();
}

void TableDiffView::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    if (auto* bar = findChild<QWidget*>(QStringLiteral("diffConfigBar"))) {
        bar->setStyleSheet(
            QStringLiteral("QWidget#diffConfigBar { background:%1; border-bottom:1px solid %2; }")
                .arg(p.bg_surface.name(), p.border_hairline.name()));
    }

    keyColsBtn_->setIcon(renderIcon(IconId::Pin, p.text_secondary, 14, 1.55));
    compareColsBtn_->setIcon(renderIcon(IconId::Columns, p.text_secondary, 14, 1.55));
    runBtn_->setIcon(renderIcon(IconId::TableDiff, studio::primaryButtonFgColor(), 14, 1.65));
    exportBtn_->setIcon(renderIcon(IconId::Export, p.text_secondary, 14, 1.55));

    auto styleCard = [&](KpiCardWidgets& c, const QColor& dotColor, const QColor& checkedBg,
                         const QColor& checkedBorder, const QColor& countColor) {
        c.button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; border:1px solid %2; border-radius:9px; "
                           "padding:0px; min-height:68px; max-height:68px; text-align:left; }"
                           "QPushButton:hover { background:%3; border-color:%4; }"
                           "QPushButton:checked { background:%5; border:1.5px solid %6; }")
                .arg(p.bg_canvas.name(), p.border_hairline.name(), p.bg_hover.name(),
                     p.border_strong.name(), checkedBg.name(), checkedBorder.name()));
        c.dot->setStyleSheet(
            QStringLiteral("background:%1; border-radius:4px; border:none;").arg(dotColor.name()));
        c.title->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; font-weight:500; background:transparent; border:none;")
                .arg(p.text_secondary.name()));
        c.count->setStyleSheet(
            QStringLiteral("color:%1; font-family:\"SF Mono\",\"Menlo\",\"JetBrains Mono\",monospace; "
                           "font-size:21px; font-weight:700; background:transparent; border:none;")
                .arg(countColor.name()));
    };

    styleCard(cardAll_, p.accent, p.accent_subtle, p.accent, p.text_primary);
    styleCard(cardAdded_, p.semantic_added, p.semantic_added_bg, p.semantic_added, p.semantic_added);
    styleCard(cardRemoved_, p.semantic_removed, p.semantic_removed_bg, p.semantic_removed,
              p.semantic_removed);
    styleCard(cardChanged_, p.semantic_changed, p.semantic_changed_bg, p.semantic_changed,
              p.semantic_changed);
    styleCard(cardUnchanged_, p.text_muted, p.bg_subtle, p.border_strong, p.text_secondary);

    infoLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-size:12px; background:transparent;")
            .arg(p.text_muted.name()));
}

} // namespace aurry::ui
