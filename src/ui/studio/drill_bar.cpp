#include "ui/studio/drill_bar.hpp"

#include "core/sql_utils.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace aurry::ui {

namespace {

std::vector<HierarchyLevel> defaultDatePartLevels() {
    return {
        HierarchyLevel{"年", "", "year"},
        HierarchyLevel{"季度", "", "quarter"},
        HierarchyLevel{"月", "", "month"},
        HierarchyLevel{"日", "", "day"},
    };
}

} // namespace

// ============================================================================
// HierarchyEditorDialog
// ============================================================================

HierarchyEditorDialog::HierarchyEditorDialog(const QString& sourceRelation,
                                             const std::vector<ColumnSchema>& columns,
                                             const std::vector<DimensionHierarchy>& existing,
                                             QWidget* parent)
    : QDialog(parent), sourceRelation_(sourceRelation), columns_(columns), items_(existing) {
    setWindowTitle(QStringLiteral("管理维度层级"));
    resize(740, 460);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* body = new QHBoxLayout();
    body->setSpacing(14);

    // 左侧：层级列表
    auto* leftCol = new QVBoxLayout();
    leftCol->setSpacing(6);
    auto* leftTitle = new QLabel(QStringLiteral("已定义层级"), this);
    leftTitle->setFont(ThemeManager::instance().uiFont(13, true));
    leftCol->addWidget(leftTitle);

    listWidget_ = new QListWidget(this);
    listWidget_->setMinimumWidth(210);
    leftCol->addWidget(listWidget_, 1);

    auto* leftBtns = new QHBoxLayout();
    addHierBtn_ = new QPushButton(QStringLiteral("+ 新建层级"), this);
    delHierBtn_ = new QPushButton(QStringLiteral("删除"), this);
    studio::applyButtonVariant(addHierBtn_, "primary");
    leftBtns->addWidget(addHierBtn_);
    leftBtns->addWidget(delHierBtn_);
    leftCol->addLayout(leftBtns);
    body->addLayout(leftCol, 1);

    // 右侧：详情编辑器
    auto* rightCol = new QVBoxLayout();
    rightCol->setSpacing(10);

    auto* form = new QFormLayout();
    nameEdit_ = new QLineEdit(this);
    nameEdit_->setPlaceholderText(QStringLiteral("例如：地区三级层级 或 下单时间层级"));
    form->addRow(QStringLiteral("层级名称:"), nameEdit_);

    auto* kindRow = new QHBoxLayout();
    colPathRadio_ = new QRadioButton(QStringLiteral("自定义多列层级（如 大区 → 省份 → 城市）"), this);
    datePartRadio_ = new QRadioButton(QStringLiteral("日期自动层级（年 → 季度 → 月 → 日）"), this);
    colPathRadio_->setChecked(true);
    kindRow->addWidget(colPathRadio_);
    kindRow->addWidget(datePartRadio_);
    form->addRow(QStringLiteral("层级类型:"), kindRow);
    rightCol->addLayout(form);

    // 多列层级配置区
    colPathBox_ = new QWidget(this);
    auto* cpLay = new QVBoxLayout(colPathBox_);
    cpLay->setContentsMargins(0, 0, 0, 0);
    cpLay->setSpacing(6);

    levelsTable_ = new QTableWidget(0, 2, colPathBox_);
    levelsTable_->setHorizontalHeaderLabels({QStringLiteral("层级显示名"), QStringLiteral("绑定列名")});
    levelsTable_->horizontalHeader()->setStretchLastSection(true);
    levelsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    levelsTable_->verticalHeader()->setVisible(false);
    cpLay->addWidget(levelsTable_, 1);

    auto* lvlBtns = new QHBoxLayout();
    auto* addLvlBtn = new QPushButton(QStringLiteral("+ 添加下级"), colPathBox_);
    auto* rmLvlBtn = new QPushButton(QStringLiteral("移除选中级"), colPathBox_);
    auto* upLvlBtn = new QPushButton(QStringLiteral("上移"), colPathBox_);
    auto* dnLvlBtn = new QPushButton(QStringLiteral("下移"), colPathBox_);
    lvlBtns->addWidget(addLvlBtn);
    lvlBtns->addWidget(rmLvlBtn);
    lvlBtns->addWidget(upLvlBtn);
    lvlBtns->addWidget(dnLvlBtn);
    lvlBtns->addStretch(1);
    cpLay->addLayout(lvlBtns);
    rightCol->addWidget(colPathBox_, 1);

    // 日期层级配置区
    datePartBox_ = new QWidget(this);
    auto* dpLay = new QVBoxLayout(datePartBox_);
    dpLay->setContentsMargins(0, 0, 0, 0);
    dpLay->setSpacing(8);
    auto* dpForm = new QFormLayout();
    dateColCombo_ = new QComboBox(datePartBox_);
    for (const auto& c : columns_) {
        dateColCombo_->addItem(studio::toQ(c.name));
    }
    dpForm->addRow(QStringLiteral("源日期/时间列:"), dateColCombo_);
    dpLay->addLayout(dpForm);
    auto* dpNote = new QLabel(
        QStringLiteral("系统将自动展开 4 级下钻路径：年 (YYYY) ▸ 季度 (YYYY-Q#) ▸ 月 (YYYY-MM) ▸ 日 (YYYY-MM-DD)"),
        datePartBox_);
    dpNote->setWordWrap(true);
    dpLay->addWidget(dpNote);
    dpLay->addStretch(1);
    rightCol->addWidget(datePartBox_, 1);

    body->addLayout(rightCol, 2);
    mainLay->addLayout(body, 1);

    auto* footer = new QHBoxLayout();
    footer->addStretch(1);
    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), this);
    auto* okBtn = new QPushButton(QStringLiteral("保存层级"), this);
    studio::applyButtonVariant(okBtn, "primary");
    footer->addWidget(cancelBtn);
    footer->addWidget(okBtn);
    mainLay->addLayout(footer);

    auto appendLevelRow = [this](const QString& label, const QString& colName) {
        int r = levelsTable_->rowCount();
        levelsTable_->insertRow(r);
        levelsTable_->setItem(r, 0, new QTableWidgetItem(label));
        auto* cb = new QComboBox(levelsTable_);
        cb->setEditable(true);
        for (const auto& c : columns_) {
            cb->addItem(studio::toQ(c.name));
        }
        if (!colName.isEmpty()) {
            cb->setCurrentText(colName);
        }
        levelsTable_->setCellWidget(r, 1, cb);
        connect(cb, &QComboBox::currentTextChanged, this, [this](const QString&) {
            if (!loading_) saveCurrentEditorToItem();
        });
    };

    connect(addLvlBtn, &QPushButton::clicked, this, [this, appendLevelRow]() {
        const QString defaultCol =
            columns_.empty() ? QString() : studio::toQ(columns_.front().name);
        appendLevelRow(QStringLiteral("层级 %1").arg(levelsTable_->rowCount() + 1), defaultCol);
        saveCurrentEditorToItem();
    });
    connect(rmLvlBtn, &QPushButton::clicked, this, [this]() {
        int r = levelsTable_->currentRow();
        if (r >= 0) {
            levelsTable_->removeRow(r);
            saveCurrentEditorToItem();
        }
    });
    connect(upLvlBtn, &QPushButton::clicked, this, [this]() {
        int r = levelsTable_->currentRow();
        if (r <= 0 || currentIdx_ < 0) return;
        saveCurrentEditorToItem();
        auto& lvls = items_[static_cast<size_t>(currentIdx_)].levels;
        if (static_cast<size_t>(r) < lvls.size()) {
            std::swap(lvls[static_cast<size_t>(r)], lvls[static_cast<size_t>(r - 1)]);
            loadSelectedIntoEditor(currentIdx_);
            levelsTable_->selectRow(r - 1);
        }
    });
    connect(dnLvlBtn, &QPushButton::clicked, this, [this]() {
        int r = levelsTable_->currentRow();
        if (r < 0 || currentIdx_ < 0) return;
        saveCurrentEditorToItem();
        auto& lvls = items_[static_cast<size_t>(currentIdx_)].levels;
        if (static_cast<size_t>(r + 1) < lvls.size()) {
            std::swap(lvls[static_cast<size_t>(r)], lvls[static_cast<size_t>(r + 1)]);
            loadSelectedIntoEditor(currentIdx_);
            levelsTable_->selectRow(r + 1);
        }
    });

    connect(addHierBtn_, &QPushButton::clicked, this, [this]() {
        saveCurrentEditorToItem();
        DimensionHierarchy h;
        h.id = generate_id("hier");
        h.name = studio::toStd(QStringLiteral("新建层级 %1").arg(items_.size() + 1));
        h.source_relation = studio::toStd(sourceRelation_);
        h.kind = HierarchyKind::ColumnPath;
        if (!columns_.empty()) {
            h.levels.push_back(HierarchyLevel{columns_[0].name, columns_[0].name, ""});
        }
        items_.push_back(std::move(h));
        reloadList();
        listWidget_->setCurrentRow(static_cast<int>(items_.size()) - 1);
    });

    connect(delHierBtn_, &QPushButton::clicked, this, [this]() {
        int r = listWidget_->currentRow();
        if (r < 0 || static_cast<size_t>(r) >= items_.size()) return;
        items_.erase(items_.begin() + r);
        currentIdx_ = -1;
        reloadList();
        if (!items_.empty()) {
            listWidget_->setCurrentRow(std::min(r, static_cast<int>(items_.size()) - 1));
        }
    });

    connect(listWidget_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!loading_) {
            saveCurrentEditorToItem();
            loadSelectedIntoEditor(row);
        }
    });
    connect(nameEdit_, &QLineEdit::textChanged, this, [this](const QString& txt) {
        if (loading_ || currentIdx_ < 0) return;
        items_[static_cast<size_t>(currentIdx_)].name = studio::toStd(txt);
        if (auto* it = listWidget_->item(currentIdx_)) {
            it->setText(txt.isEmpty() ? QStringLiteral("(未命名层级)") : txt);
        }
    });
    connect(colPathRadio_, &QRadioButton::toggled, this, [this](bool) {
        if (!loading_) {
            updateKindVisibility();
            saveCurrentEditorToItem();
        }
    });
    connect(dateColCombo_, &QComboBox::currentTextChanged, this, [this](const QString&) {
        if (!loading_) saveCurrentEditorToItem();
    });
    connect(levelsTable_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem*) {
        if (!loading_) saveCurrentEditorToItem();
    });

    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(okBtn, &QPushButton::clicked, this, [this]() {
        saveCurrentEditorToItem();
        accept();
    });

    reloadList();
    if (!items_.empty()) {
        listWidget_->setCurrentRow(0);
    } else {
        loadSelectedIntoEditor(-1);
    }
}

std::vector<DimensionHierarchy> HierarchyEditorDialog::hierarchies() const {
    return items_;
}

void HierarchyEditorDialog::addColumnPathHierarchy(
    const QString& name, const std::vector<std::pair<QString, QString>>& levels) {
    DimensionHierarchy h;
    h.id = generate_id("hier");
    h.name = studio::toStd(name);
    h.source_relation = studio::toStd(sourceRelation_);
    h.kind = HierarchyKind::ColumnPath;
    for (const auto& [lbl, col] : levels) {
        h.levels.push_back(HierarchyLevel{studio::toStd(lbl), studio::toStd(col), ""});
    }
    items_.push_back(std::move(h));
    reloadList();
    listWidget_->setCurrentRow(static_cast<int>(items_.size()) - 1);
}

void HierarchyEditorDialog::addDatePartHierarchy(const QString& name, const QString& dateColumn) {
    DimensionHierarchy h;
    h.id = generate_id("hier");
    h.name = studio::toStd(name);
    h.source_relation = studio::toStd(sourceRelation_);
    h.kind = HierarchyKind::DatePart;
    h.date_column = studio::toStd(dateColumn);
    h.levels = defaultDatePartLevels();
    items_.push_back(std::move(h));
    reloadList();
    listWidget_->setCurrentRow(static_cast<int>(items_.size()) - 1);
}

void HierarchyEditorDialog::reloadList() {
    loading_ = true;
    listWidget_->clear();
    for (const auto& h : items_) {
        listWidget_->addItem(studio::toQ(h.name));
    }
    loading_ = false;
}

void HierarchyEditorDialog::loadSelectedIntoEditor(int row) {
    loading_ = true;
    currentIdx_ = row;
    const bool valid = (row >= 0 && static_cast<size_t>(row) < items_.size());
    nameEdit_->setEnabled(valid);
    colPathRadio_->setEnabled(valid);
    datePartRadio_->setEnabled(valid);
    colPathBox_->setEnabled(valid);
    datePartBox_->setEnabled(valid);

    if (!valid) {
        nameEdit_->clear();
        levelsTable_->setRowCount(0);
        updateKindVisibility();
        loading_ = false;
        return;
    }

    const auto& h = items_[static_cast<size_t>(row)];
    nameEdit_->setText(studio::toQ(h.name));
    colPathRadio_->setChecked(h.kind == HierarchyKind::ColumnPath);
    datePartRadio_->setChecked(h.kind == HierarchyKind::DatePart);

    levelsTable_->setRowCount(0);
    if (h.kind == HierarchyKind::ColumnPath) {
        for (const auto& lv : h.levels) {
            int r = levelsTable_->rowCount();
            levelsTable_->insertRow(r);
            levelsTable_->setItem(r, 0, new QTableWidgetItem(studio::toQ(lv.label)));
            auto* cb = new QComboBox(levelsTable_);
            cb->setEditable(true);
            for (const auto& c : columns_) {
                cb->addItem(studio::toQ(c.name));
            }
            cb->setCurrentText(studio::toQ(lv.column));
            levelsTable_->setCellWidget(r, 1, cb);
            connect(cb, &QComboBox::currentTextChanged, this, [this](const QString&) {
                if (!loading_) saveCurrentEditorToItem();
            });
        }
    }
    if (!h.date_column.empty()) {
        dateColCombo_->setCurrentText(studio::toQ(h.date_column));
    }
    updateKindVisibility();
    loading_ = false;
}

void HierarchyEditorDialog::saveCurrentEditorToItem() {
    if (currentIdx_ < 0 || static_cast<size_t>(currentIdx_) >= items_.size()) return;
    auto& h = items_[static_cast<size_t>(currentIdx_)];
    h.name = studio::toStd(nameEdit_->text().trimmed());
    if (h.name.empty()) h.name = "未命名层级";
    if (datePartRadio_->isChecked()) {
        h.kind = HierarchyKind::DatePart;
        h.date_column = studio::toStd(dateColCombo_->currentText().trimmed());
        h.levels = defaultDatePartLevels();
    } else {
        h.kind = HierarchyKind::ColumnPath;
        h.levels.clear();
        for (int r = 0; r < levelsTable_->rowCount(); ++r) {
            QString lbl = levelsTable_->item(r, 0) ? levelsTable_->item(r, 0)->text().trimmed()
                                                   : QString();
            QString col;
            if (auto* cb = qobject_cast<QComboBox*>(levelsTable_->cellWidget(r, 1))) {
                col = cb->currentText().trimmed();
            }
            if (lbl.isEmpty()) lbl = col;
            if (!col.isEmpty()) {
                h.levels.push_back(HierarchyLevel{studio::toStd(lbl), studio::toStd(col), ""});
            }
        }
    }
}

void HierarchyEditorDialog::updateKindVisibility() {
    const bool isDate = datePartRadio_->isChecked();
    colPathBox_->setVisible(!isDate);
    datePartBox_->setVisible(isDate);
}

// ============================================================================
// DrillBar
// ============================================================================

DrillBar::DrillBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("drillBar"));
    setFixedHeight(40);

    auto* mainLay = new QHBoxLayout(this);
    mainLay->setContentsMargins(12, 4, 12, 4);
    mainLay->setSpacing(8);

    auto* hierLbl = new QLabel(QStringLiteral("层级"), this);
    hierLbl->setProperty("secondary", true);
    hierarchyCombo_ = new QComboBox(this);
    hierarchyCombo_->setMinimumWidth(128);
    hierarchyCombo_->setMaximumWidth(196);
    hierarchyCombo_->addItem(QStringLiteral("无维度层级"), QString());

    manageHierBtn_ = new QPushButton(QStringLiteral("管理层级"), this);
    manageHierBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(manageHierBtn_, "ghost");

    crumbHost_ = new QWidget(this);
    crumbLayout_ = new QHBoxLayout(crumbHost_);
    crumbLayout_->setContentsMargins(2, 0, 2, 0);
    crumbLayout_->setSpacing(4);

    // 明细穿透横幅
    drillThroughBanner_ = new QWidget(this);
    drillThroughBanner_->setVisible(false);
    auto* dtLay = new QHBoxLayout(drillThroughBanner_);
    dtLay->setContentsMargins(8, 2, 8, 2);
    dtLay->setSpacing(8);
    drillThroughLabel_ = new QLabel(QStringLiteral("明细穿透视图"), drillThroughBanner_);
    backToAggBtn_ = new QPushButton(QStringLiteral("返回汇总"), drillThroughBanner_);
    saveDetailSheetBtn_ = new QPushButton(QStringLiteral("另存明细为新工作表"), drillThroughBanner_);
    studio::applyButtonVariant(backToAggBtn_, "ghost");
    studio::applyButtonVariant(saveDetailSheetBtn_, "primary");
    dtLay->addWidget(drillThroughLabel_);
    dtLay->addWidget(backToAggBtn_);
    dtLay->addWidget(saveDetailSheetBtn_);

    // 时间旅行预览提示条
    timeTravelBanner_ = new QWidget(this);
    timeTravelBanner_->setVisible(false);
    auto* ttLay = new QHBoxLayout(timeTravelBanner_);
    ttLay->setContentsMargins(8, 2, 8, 2);
    ttLay->setSpacing(6);
    timeTravelLabel_ = new QLabel(timeTravelBanner_);
    exitTimeTravelBtn_ = new QPushButton(QStringLiteral("回到末步"), timeTravelBanner_);
    studio::applyButtonVariant(exitTimeTravelBtn_, "ghost");
    ttLay->addWidget(timeTravelLabel_);
    ttLay->addWidget(exitTimeTravelBtn_);

    chartBtn_ = new QPushButton(QStringLiteral("图表"), this);
    chartBtn_->setCheckable(true);
    chartBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(chartBtn_, "ghost");

    exportBtn_ = new QPushButton(QStringLiteral("导出"), this);
    exportBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(exportBtn_, "ghost");

    mainLay->addWidget(hierLbl);
    mainLay->addWidget(hierarchyCombo_);
    mainLay->addWidget(manageHierBtn_);
    mainLay->addWidget(crumbHost_);
    mainLay->addWidget(drillThroughBanner_);
    mainLay->addWidget(timeTravelBanner_);
    mainLay->addStretch(1);
    mainLay->addWidget(chartBtn_);
    mainLay->addWidget(exportBtn_);

    connect(hierarchyCombo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (updatingCombo_) return;
        emit hierarchySelected(hierarchyCombo_->itemData(idx).toString());
    });
    connect(manageHierBtn_, &QPushButton::clicked, this, &DrillBar::manageHierarchiesRequested);
    connect(backToAggBtn_, &QPushButton::clicked, this, &DrillBar::exitDrillThroughRequested);
    connect(saveDetailSheetBtn_, &QPushButton::clicked, this,
            &DrillBar::saveDrillThroughAsSheetRequested);
    connect(exitTimeTravelBtn_, &QPushButton::clicked, this, &DrillBar::exitTimeTravelRequested);
    connect(chartBtn_, &QPushButton::toggled, this, &DrillBar::toggleChartRequested);
    connect(exportBtn_, &QPushButton::clicked, this, &DrillBar::exportRequested);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    applyTheme();
}

void DrillBar::setHierarchies(const std::vector<DimensionHierarchy>& hierarchies,
                              const QString& activeHierarchyId) {
    updatingCombo_ = true;
    hierarchyCombo_->clear();
    hierarchyCombo_->addItem(QStringLiteral("无维度层级"), QString());
    int selectIdx = 0;
    for (const auto& h : hierarchies) {
        QString id = studio::toQ(h.id);
        hierarchyCombo_->addItem(studio::toQ(h.name), id);
        if (id == activeHierarchyId && !activeHierarchyId.isEmpty()) {
            selectIdx = hierarchyCombo_->count() - 1;
        }
    }
    hierarchyCombo_->setCurrentIndex(selectIdx);
    updatingCombo_ = false;
}

void DrillBar::setDrillState(const std::optional<DimensionHierarchy>& activeHierarchy,
                             const DrillState& state) {
    activeHierarchy_ = activeHierarchy;
    drillState_ = state;
    rebuildBreadcrumbs();
}

void DrillBar::setDrillThroughBanner(bool active, const QString& summaryText) {
    drillThroughActive_ = active;
    drillThroughBanner_->setVisible(active);
    crumbHost_->setVisible(!active);
    if (active) {
        drillThroughLabel_->setText(
            summaryText.isEmpty() ? QStringLiteral("明细穿透中")
                                  : QStringLiteral("明细穿透: %1").arg(summaryText));
    }
}

void DrillBar::setChartChecked(bool checked) {
    QSignalBlocker blk(chartBtn_);
    chartBtn_->setChecked(checked);
}

void DrillBar::setTimeTravelBanner(bool active, const QString& stepLabel) {
    timeTravelBanner_->setVisible(active);
    if (active) {
        timeTravelLabel_->setText(QStringLiteral("时间旅行预览: %1").arg(stepLabel));
    }
}

int DrillBar::breadcrumbChipCount() const {
    return chipCount_;
}

void DrillBar::rebuildBreadcrumbs() {
    while (QLayoutItem* item = crumbLayout_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    chipCount_ = 0;

    if (!activeHierarchy_.has_value() || !drillState_.active || activeHierarchy_->levels.empty()) {
        return;
    }

    const auto& p = ThemeManager::instance().palette();
    auto addSep = [&]() {
        auto* sep = new QLabel(crumbHost_);
        sep->setFixedSize(12, 12);
        sep->setPixmap(renderIconPixmap(IconId::ChevronRight, p.text_muted, 11, 1.6));
        crumbLayout_->addWidget(sep);
    };

    // 根面包屑：全部 -> 回到第 0 级
    auto* rootBtn = new QPushButton(QStringLiteral("全部"), crumbHost_);
    rootBtn->setProperty("chip", true);
    rootBtn->setChecked(drillState_.current_level == 0 && drillState_.path_filters.empty());
    connect(rootBtn, &QPushButton::clicked, this, [this]() { emit rollUpRequested(0); });
    crumbLayout_->addWidget(rootBtn);
    ++chipCount_;

    // 已下钻路径过滤值
    for (size_t i = 0; i < drillState_.path_filters.size(); ++i) {
        addSep();
        const auto& pf = drillState_.path_filters[i];
        QString valTxt = pf.is_null ? QStringLiteral("NULL") : studio::toQ(pf.value);
        auto* btn = new QPushButton(
            QStringLiteral("%1: %2").arg(studio::toQ(pf.label), valTxt), crumbHost_);
        btn->setProperty("chip", true);
        const int targetLevel = static_cast<int>(i) + 1;
        connect(btn, &QPushButton::clicked, this,
                [this, targetLevel]() { emit rollUpRequested(targetLevel); });
        crumbLayout_->addWidget(btn);
        ++chipCount_;
    }

    // 当前活跃层级芯片
    const int lvl = drillState_.current_level;
    if (lvl >= 0 && static_cast<size_t>(lvl) < activeHierarchy_->levels.size()) {
        addSep();
        auto* curBtn = new QPushButton(
            studio::toQ(activeHierarchy_->levels[static_cast<size_t>(lvl)].label), crumbHost_);
        curBtn->setProperty("chip", true);
        curBtn->setCheckable(true);
        curBtn->setChecked(true);
        connect(curBtn, &QPushButton::clicked, this,
                [this, lvl]() { emit rollUpRequested(lvl); });
        crumbLayout_->addWidget(curBtn);
        ++chipCount_;
    }
}

void DrillBar::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    manageHierBtn_->setIcon(renderIcon(IconId::Hierarchy, p.text_secondary, 14, 1.55));
    chartBtn_->setIcon(
        renderIcon(IconId::ChartBar, chartBtn_->isChecked() ? p.accent : p.text_secondary, 14, 1.55));
    exportBtn_->setIcon(renderIcon(IconId::Export, p.text_secondary, 14, 1.55));

    drillThroughBanner_->setStyleSheet(
        QStringLiteral("background:%1; border:1px solid %2; border-radius:6px;")
            .arg(p.accent_subtle.name(), p.accent.name()));
    drillThroughLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-weight:600; background:transparent; border:none;")
            .arg(p.accent.name()));
    timeTravelBanner_->setStyleSheet(
        QStringLiteral("background:%1; border:1px solid %2; border-radius:6px;")
            .arg(p.semantic_changed_bg.name(), p.semantic_changed.name()));
    timeTravelLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-weight:600; background:transparent; border:none;")
            .arg(p.semantic_changed.name()));
    rebuildBreadcrumbs();
}

} // namespace aurry::ui
