#include "ui/studio/drill_bar.hpp"

#include "core/sql_utils.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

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
// HierarchyEditorPanel — Non-Modal Docked Right-Pane Hierarchy Editor
// ============================================================================

HierarchyEditorPanel::HierarchyEditorPanel(QWidget* parent) : QWidget(parent) {
    buildUi();
}

HierarchyEditorPanel::HierarchyEditorPanel(const QString& sourceRelation,
                                           const std::vector<ColumnSchema>& columns,
                                           const std::vector<DimensionHierarchy>& existing,
                                           QWidget* parent)
    : QWidget(parent) {
    buildUi();
    configure(sourceRelation, columns, existing);
}

void HierarchyEditorPanel::buildUi() {
    setObjectName(QStringLiteral("hierarchyEditorPanel"));
    setMinimumWidth(320);
    setMaximumWidth(640);

    auto* outerLay = new QVBoxLayout(this);
    outerLay->setContentsMargins(0, 0, 0, 0);
    outerLay->setSpacing(0);

    sheetHeader_ = new AurrySheetHeader(IconId::Hierarchy, QStringLiteral("管理维度层级"), {}, this);
    sheetHeader_->setCompactDrawerMode(true); // 40px 锁死 Datum H1 = 90.5px
    outerLay->addWidget(sheetHeader_);

    bodyScroll_ = new QScrollArea(this);
    bodyScroll_->setObjectName(QStringLiteral("hierarchyBodyScroll"));
    bodyScroll_->setWidgetResizable(true);
    bodyScroll_->setFrameShape(QFrame::NoFrame);
    bodyScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* bodyHost = new QWidget(bodyScroll_);
    bodyHost->setObjectName(QStringLiteral("hierarchyBodyHost"));
    auto* body = new QVBoxLayout(bodyHost);
    body->setContentsMargins(16, 10, 16, 14);
    body->setSpacing(12);

    subtitleLabel_ = new QLabel(
        QStringLiteral("定义多列钻取路径或日期自动层级，在分析表中逐级下钻与上卷"), bodyHost);
    subtitleLabel_->setWordWrap(true);
    subtitleLabel_->setFont(ThemeManager::instance().captionFont(12));
    body->addWidget(subtitleLabel_);

    // 上部：已定义层级列表 + 新建/删除操作
    auto* listHdrRow = new QHBoxLayout();
    listHdrRow->setContentsMargins(0, 0, 0, 0);
    listHdrRow->setSpacing(6);
    leftTitle_ = new QLabel(QStringLiteral("已定义层级"), bodyHost);
    leftTitle_->setFont(ThemeManager::instance().captionFont(12, true));

    addHierBtn_ = new QPushButton(QStringLiteral("新建层级"), bodyHost);
    addHierBtn_->setFixedHeight(26);
    addHierBtn_->setIconSize(QSize(12, 12));
    studio::applyButtonVariant(addHierBtn_, "outline");

    delHierBtn_ = new QPushButton(QStringLiteral("删除"), bodyHost);
    delHierBtn_->setFixedHeight(26);
    studio::applyButtonVariant(delHierBtn_, "ghost");

    listHdrRow->addWidget(leftTitle_);
    listHdrRow->addStretch(1);
    listHdrRow->addWidget(addHierBtn_);
    listHdrRow->addWidget(delHierBtn_);
    body->addLayout(listHdrRow);

    listWidget_ = new QListWidget(bodyHost);
    listWidget_->setMinimumHeight(84);
    listWidget_->setMaximumHeight(132);
    listWidget_->setFont(ThemeManager::instance().uiFont(13));
    body->addWidget(listWidget_);

    auto* hRule = new QFrame(bodyHost);
    hRule->setObjectName(QStringLiteral("hierarchyHRule"));
    hRule->setFixedHeight(1);
    body->addWidget(hRule);

    // 下部：层级详情编辑器
    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    auto* nameLbl = new QLabel(QStringLiteral("层级名称"), bodyHost);
    nameLbl->setFont(ThemeManager::instance().uiFont(13, QFont::Medium));
    nameEdit_ = new QLineEdit(bodyHost);
    nameEdit_->setFixedHeight(32);
    nameEdit_->setFont(ThemeManager::instance().uiFont(13));
    nameEdit_->setPlaceholderText(QStringLiteral("例如：地区三级层级 或 下单时间层级"));
    form->addRow(nameLbl, nameEdit_);
    body->addLayout(form);

    // 层级类型选择卡片（2张哑光无线框选卡）
    auto* kindRow = new QHBoxLayout();
    kindRow->setSpacing(8);
    colPathCard_ = new AurryRadioCard(
        QStringLiteral("自定义多列层级"),
        QStringLiteral("大区 → 省份 → 城市"),
        IconId::Hierarchy, bodyHost);
    colPathCard_->setMinimumHeight(64);
    datePartCard_ = new AurryRadioCard(
        QStringLiteral("日期自动层级"),
        QStringLiteral("年 → 季 → 月 → 日"),
        IconId::Clock, bodyHost);
    datePartCard_->setMinimumHeight(64);
    colPathCard_->setChecked(true);
    kindRow->addWidget(colPathCard_, 1);
    kindRow->addWidget(datePartCard_, 1);
    body->addLayout(kindRow);

    // 多列层级配置区
    colPathBox_ = new QWidget(bodyHost);
    auto* cpLay = new QVBoxLayout(colPathBox_);
    cpLay->setContentsMargins(0, 0, 0, 0);
    cpLay->setSpacing(8);

    levelsTable_ = new QTableWidget(0, 2, colPathBox_);
    levelsTable_->setFont(ThemeManager::instance().uiFont(13));
    levelsTable_->setHorizontalHeaderLabels({QStringLiteral("层级显示名"), QStringLiteral("绑定列名")});
    levelsTable_->horizontalHeader()->setStretchLastSection(true);
    levelsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    levelsTable_->horizontalHeader()->setMinimumSectionSize(110);
    levelsTable_->verticalHeader()->setVisible(false);
    levelsTable_->verticalHeader()->setDefaultSectionSize(34);
    levelsTable_->setMinimumHeight(140);
    cpLay->addWidget(levelsTable_, 1);

    auto* lvlBtns = new QHBoxLayout();
    lvlBtns->setSpacing(6);
    auto* addLvlBtn = new QPushButton(QStringLiteral("+ 添加下级"), colPathBox_);
    addLvlBtn->setFixedHeight(28);
    studio::applyButtonVariant(addLvlBtn, "outline");
    auto* rmLvlBtn = new QPushButton(QStringLiteral("移除选中级"), colPathBox_);
    rmLvlBtn->setFixedHeight(28);
    auto* upLvlBtn = new QPushButton(QStringLiteral("上移"), colPathBox_);
    upLvlBtn->setFixedHeight(28);
    auto* dnLvlBtn = new QPushButton(QStringLiteral("下移"), colPathBox_);
    dnLvlBtn->setFixedHeight(28);
    studio::applyButtonVariant(rmLvlBtn, "ghost");
    studio::applyButtonVariant(upLvlBtn, "ghost");
    studio::applyButtonVariant(dnLvlBtn, "ghost");
    lvlBtns->addWidget(addLvlBtn);
    lvlBtns->addWidget(rmLvlBtn);
    lvlBtns->addWidget(upLvlBtn);
    lvlBtns->addWidget(dnLvlBtn);
    lvlBtns->addStretch(1);
    cpLay->addLayout(lvlBtns);
    body->addWidget(colPathBox_, 1);

    // 日期层级配置区
    datePartBox_ = new QWidget(bodyHost);
    auto* dpLay = new QVBoxLayout(datePartBox_);
    dpLay->setContentsMargins(0, 4, 0, 0);
    dpLay->setSpacing(10);
    auto* dpForm = new QFormLayout();
    dpForm->setHorizontalSpacing(10);
    auto* dpLbl = new QLabel(QStringLiteral("源日期/时间列"), datePartBox_);
    dpLbl->setFont(ThemeManager::instance().uiFont(13, QFont::Medium));
    dateColCombo_ = new QComboBox(datePartBox_);
    dateColCombo_->setFixedHeight(32);
    dateColCombo_->setFont(ThemeManager::instance().uiFont(13));
    dpForm->addRow(dpLbl, dateColCombo_);
    dpLay->addLayout(dpForm);
    dpNote_ = new QLabel(
        QStringLiteral("自动展开 4 级下钻路径：年 (YYYY) › 季度 (YYYY-Q#) › 月 (YYYY-MM) › 日 (YYYY-MM-DD)"),
        datePartBox_);
    dpNote_->setWordWrap(true);
    dpNote_->setFont(ThemeManager::instance().captionFont(12));
    dpLay->addWidget(dpNote_);
    dpLay->addStretch(1);
    body->addWidget(datePartBox_, 1);

    bodyScroll_->setWidget(bodyHost);
    outerLay->addWidget(bodyScroll_, 1);

    sheetFooter_ = new AurrySheetFooter(QStringLiteral("保存层级"), QStringLiteral("取消"), this);
    outerLay->addWidget(sheetFooter_);

    auto appendLevelRow = [this](const QString& label, const QString& colName) {
        int r = levelsTable_->rowCount();
        levelsTable_->insertRow(r);
        levelsTable_->setItem(r, 0, new QTableWidgetItem(label));
        auto* cb = new QComboBox(levelsTable_);
        cb->setEditable(true);
        cb->setFont(ThemeManager::instance().uiFont(13));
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
        } else {
            loadSelectedIntoEditor(-1);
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
    connect(colPathCard_, &AurryRadioCard::clicked, this, [this]() {
        if (loading_) return;
        colPathCard_->setChecked(true);
        datePartCard_->setChecked(false);
        updateKindVisibility();
        saveCurrentEditorToItem();
    });
    connect(datePartCard_, &AurryRadioCard::clicked, this, [this]() {
        if (loading_) return;
        colPathCard_->setChecked(false);
        datePartCard_->setChecked(true);
        updateKindVisibility();
        saveCurrentEditorToItem();
    });
    connect(dateColCombo_, &QComboBox::currentTextChanged, this, [this](const QString&) {
        if (!loading_) saveCurrentEditorToItem();
    });
    connect(levelsTable_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem*) {
        if (!loading_) saveCurrentEditorToItem();
    });

    connect(sheetHeader_, &AurrySheetHeader::closeRequested, this, &HierarchyEditorPanel::cancelChanges);
    connect(sheetFooter_, &AurrySheetFooter::cancelRequested, this, &HierarchyEditorPanel::cancelChanges);
    connect(sheetFooter_, &AurrySheetFooter::acceptRequested, this, &HierarchyEditorPanel::applyChanges);

    applyTheme();
    loadSelectedIntoEditor(-1);
}

void HierarchyEditorPanel::configure(const QString& sourceRelation,
                                     const std::vector<ColumnSchema>& columns,
                                     const std::vector<DimensionHierarchy>& existing) {
    sourceRelation_ = sourceRelation;
    columns_ = columns;
    items_ = existing;
    currentIdx_ = -1;

    if (subtitleLabel_) {
        const QString subtitle =
            sourceRelation_.isEmpty()
                ? QStringLiteral("定义多列钻取路径或日期自动层级，在分析表中逐级下钻与上卷")
                : QStringLiteral("为数据表 %1 配置多列路径或日期自动钻取层级").arg(sourceRelation_);
        subtitleLabel_->setText(subtitle);
    }

    loading_ = true;
    if (dateColCombo_) {
        dateColCombo_->clear();
        for (const auto& c : columns_) {
            dateColCombo_->addItem(studio::toQ(c.name));
        }
    }
    loading_ = false;

    reloadList();
    if (!items_.empty()) {
        listWidget_->setCurrentRow(0);
    } else {
        loadSelectedIntoEditor(-1);
    }
}

void HierarchyEditorPanel::applyChanges() {
    saveCurrentEditorToItem();
    emit hierarchiesApplied(items_);
}

void HierarchyEditorPanel::cancelChanges() {
    emit cancelled();
}

void HierarchyEditorPanel::paintEvent(QPaintEvent*) {
    const auto& p = ThemeManager::instance().palette();
    QPainter painter(this);
    painter.fillRect(rect(), p.bg_surface);
}

void HierarchyEditorPanel::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    if (bodyScroll_) {
        bodyScroll_->setStyleSheet(
            QStringLiteral("QScrollArea#hierarchyBodyScroll { background:%1; border:none; }"
                           "QWidget#hierarchyBodyHost { background:%1; }")
                .arg(p.bg_surface.name()));
    }
    if (subtitleLabel_) {
        subtitleLabel_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
    }
    if (leftTitle_) {
        leftTitle_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
    }
    if (dpNote_) {
        dpNote_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
    }
    if (addHierBtn_) {
        addHierBtn_->setIcon(renderIcon(IconId::Plus, p.text_primary, 12, 1.75));
    }
    if (auto* hRule = findChild<QFrame*>(QStringLiteral("hierarchyHRule"))) {
        hRule->setStyleSheet(QStringLiteral("background:%1; border:none;").arg(p.border_hairline.name()));
    }
    update();
}

std::vector<DimensionHierarchy> HierarchyEditorPanel::hierarchies() const {
    return items_;
}

void HierarchyEditorPanel::addColumnPathHierarchy(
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

void HierarchyEditorPanel::addDatePartHierarchy(const QString& name, const QString& dateColumn) {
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

void HierarchyEditorPanel::reloadList() {
    loading_ = true;
    listWidget_->clear();
    for (const auto& h : items_) {
        listWidget_->addItem(studio::toQ(h.name));
    }
    if (sheetFooter_) {
        if (items_.empty()) {
            sheetFooter_->setStatusText(QStringLiteral("尚未定义维度层级"));
        } else {
            sheetFooter_->setStatusText(
                QStringLiteral("共 %1 个维度层级").arg(items_.size()));
        }
    }
    loading_ = false;
}

void HierarchyEditorPanel::loadSelectedIntoEditor(int row) {
    loading_ = true;
    currentIdx_ = row;
    const bool valid = (row >= 0 && static_cast<size_t>(row) < items_.size());
    nameEdit_->setEnabled(valid);
    colPathCard_->setEnabled(valid);
    datePartCard_->setEnabled(valid);
    colPathBox_->setEnabled(valid);
    datePartBox_->setEnabled(valid);
    delHierBtn_->setEnabled(valid);

    if (!valid) {
        nameEdit_->clear();
        levelsTable_->setRowCount(0);
        updateKindVisibility();
        loading_ = false;
        return;
    }

    const auto& h = items_[static_cast<size_t>(row)];
    nameEdit_->setText(studio::toQ(h.name));
    colPathCard_->setChecked(h.kind == HierarchyKind::ColumnPath);
    datePartCard_->setChecked(h.kind == HierarchyKind::DatePart);

    levelsTable_->setRowCount(0);
    if (h.kind == HierarchyKind::ColumnPath) {
        for (const auto& lv : h.levels) {
            int r = levelsTable_->rowCount();
            levelsTable_->insertRow(r);
            levelsTable_->setItem(r, 0, new QTableWidgetItem(studio::toQ(lv.label)));
            auto* cb = new QComboBox(levelsTable_);
            cb->setEditable(true);
            cb->setFont(ThemeManager::instance().uiFont(13));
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

void HierarchyEditorPanel::saveCurrentEditorToItem() {
    if (currentIdx_ < 0 || static_cast<size_t>(currentIdx_) >= items_.size()) return;
    auto& h = items_[static_cast<size_t>(currentIdx_)];
    h.name = studio::toStd(nameEdit_->text().trimmed());
    if (h.name.empty()) h.name = "未命名层级";
    if (datePartCard_->isChecked()) {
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

void HierarchyEditorPanel::updateKindVisibility() {
    const bool isDate = datePartCard_->isChecked();
    colPathBox_->setVisible(!isDate);
    datePartBox_->setVisible(isDate);
}

// ============================================================================
// DrillBar — 静默时 0px 隐藏，上下文激活时展开 34px 编辑部级上下文横幅
// ============================================================================

DrillBar::DrillBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("drillBar"));
    setFixedHeight(34);

    auto* mainLay = new QHBoxLayout(this);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // 1. 维度层级面包屑区（满宽平面化，零嵌套圆角盒）
    hierarchySection_ = new QWidget(this);
    hierarchySection_->setObjectName(QStringLiteral("drillHierarchySection"));
    hierarchySection_->setVisible(false);
    auto* hLay = new QHBoxLayout(hierarchySection_);
    hLay->setContentsMargins(10, 0, 10, 0);
    hLay->setSpacing(6);

    hierarchyCombo_ = new QComboBox(hierarchySection_);
    hierarchyCombo_->setMinimumWidth(122);
    hierarchyCombo_->setMaximumWidth(184);
    hierarchyCombo_->setFixedHeight(26);
    hierarchyCombo_->setFont(ThemeManager::instance().captionFont(12, true));
    hierarchyCombo_->addItem(QStringLiteral("无维度层级"), QString());

    crumbHost_ = new QWidget(hierarchySection_);
    crumbLayout_ = new QHBoxLayout(crumbHost_);
    crumbLayout_->setContentsMargins(2, 0, 2, 0);
    crumbLayout_->setSpacing(4);

    exitHierBtn_ = new QPushButton(QStringLiteral("退出下钻"), hierarchySection_);
    exitHierBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    exitHierBtn_->setIconSize(QSize(11, 11));
    exitHierBtn_->setFixedHeight(24);
    studio::applyButtonVariant(exitHierBtn_, "ghost");

    hLay->addWidget(hierarchyCombo_);
    hLay->addWidget(crumbHost_);
    hLay->addStretch(1);
    hLay->addWidget(exitHierBtn_);

    // 2. 明细穿透横幅（满宽平面化 + 2px 左侧实线，零圆角嵌套）
    drillThroughBanner_ = new QWidget(this);
    drillThroughBanner_->setVisible(false);
    auto* dtLay = new QHBoxLayout(drillThroughBanner_);
    dtLay->setContentsMargins(12, 0, 10, 0);
    dtLay->setSpacing(8);
    drillThroughIcon_ = new QLabel(drillThroughBanner_);
    drillThroughIcon_->setFixedSize(14, 14);
    drillThroughLabel_ = new QLabel(QStringLiteral("明细穿透视图"), drillThroughBanner_);
    drillThroughLabel_->setFont(ThemeManager::instance().captionFont(12, true));
    backToAggBtn_ = new QPushButton(QStringLiteral("返回汇总"), drillThroughBanner_);
    backToAggBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    backToAggBtn_->setFixedHeight(24);
    studio::applyButtonVariant(backToAggBtn_, "ghost");
    saveDetailSheetBtn_ = new QPushButton(QStringLiteral("另存为新工作表"), drillThroughBanner_);
    saveDetailSheetBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    saveDetailSheetBtn_->setFixedHeight(24);
    studio::applyButtonVariant(saveDetailSheetBtn_, "primary");
    dtLay->addWidget(drillThroughIcon_);
    dtLay->addWidget(drillThroughLabel_);
    dtLay->addStretch(1);
    dtLay->addWidget(backToAggBtn_);
    dtLay->addWidget(saveDetailSheetBtn_);

    // 3. 时间旅行横幅（满宽平面化 + 2px 左侧实线，零圆角嵌套）
    timeTravelBanner_ = new QWidget(this);
    timeTravelBanner_->setVisible(false);
    auto* ttLay = new QHBoxLayout(timeTravelBanner_);
    ttLay->setContentsMargins(12, 0, 10, 0);
    ttLay->setSpacing(8);
    timeTravelIcon_ = new QLabel(timeTravelBanner_);
    timeTravelIcon_->setFixedSize(14, 14);
    timeTravelLabel_ = new QLabel(timeTravelBanner_);
    timeTravelLabel_->setFont(ThemeManager::instance().captionFont(12, true));
    branchTimeTravelBtn_ = new QPushButton(QStringLiteral("从此步分支"), timeTravelBanner_);
    branchTimeTravelBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    branchTimeTravelBtn_->setFixedHeight(24);
    studio::applyButtonVariant(branchTimeTravelBtn_, "ghost");
    exitTimeTravelBtn_ = new QPushButton(QStringLiteral("回到末步"), timeTravelBanner_);
    exitTimeTravelBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    exitTimeTravelBtn_->setFixedHeight(24);
    studio::applyButtonVariant(exitTimeTravelBtn_, "outline");
    ttLay->addWidget(timeTravelIcon_);
    ttLay->addWidget(timeTravelLabel_);
    ttLay->addStretch(1);
    ttLay->addWidget(branchTimeTravelBtn_);
    ttLay->addWidget(exitTimeTravelBtn_);

    mainLay->addWidget(hierarchySection_, 1);
    mainLay->addWidget(drillThroughBanner_, 1);
    mainLay->addWidget(timeTravelBanner_, 1);

    connect(hierarchyCombo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (updatingCombo_) return;
        emit hierarchySelected(hierarchyCombo_->itemData(idx).toString());
    });
    connect(exitHierBtn_, &QPushButton::clicked, this, [this]() {
        emit hierarchySelected(QString());
    });
    connect(backToAggBtn_, &QPushButton::clicked, this, &DrillBar::exitDrillThroughRequested);
    connect(saveDetailSheetBtn_, &QPushButton::clicked, this,
            &DrillBar::saveDrillThroughAsSheetRequested);
    connect(branchTimeTravelBtn_, &QPushButton::clicked, this,
            &DrillBar::branchCurrentPreviewRequested);
    connect(exitTimeTravelBtn_, &QPushButton::clicked, this, &DrillBar::exitTimeTravelRequested);

    applyTheme();
    updateVisibility();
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
    updateVisibility();
}

void DrillBar::setDrillThroughBanner(bool active, const QString& summaryText) {
    drillThroughActive_ = active;
    if (active) {
        drillThroughLabel_->setText(
            summaryText.isEmpty() ? QStringLiteral("明细穿透视图")
                                  : QStringLiteral("明细穿透 · %1").arg(summaryText));
    }
    updateVisibility();
}

void DrillBar::setTimeTravelBanner(bool active, const QString& stepLabel) {
    timeTravelActive_ = active;
    if (active) {
        timeTravelLabel_->setText(QStringLiteral("时间旅行预览 · %1").arg(stepLabel));
    }
    updateVisibility();
}

int DrillBar::breadcrumbChipCount() const {
    return chipCount_;
}

bool DrillBar::isContextActive() const {
    const bool hasActiveHierarchy =
        activeHierarchy_.has_value() && drillState_.active && !activeHierarchy_->levels.empty();
    return hasActiveHierarchy || drillThroughActive_ || timeTravelActive_;
}

void DrillBar::updateVisibility() {
    const bool hasActiveHierarchy =
        activeHierarchy_.has_value() && drillState_.active && !activeHierarchy_->levels.empty();

    const bool showDrillThrough = drillThroughActive_;
    const bool showTimeTravel = !showDrillThrough && timeTravelActive_;
    const bool showHierarchy = !showDrillThrough && !showTimeTravel && hasActiveHierarchy;

    drillThroughBanner_->setVisible(showDrillThrough);
    timeTravelBanner_->setVisible(showTimeTravel);
    hierarchySection_->setVisible(showHierarchy);

    setVisible(isContextActive());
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
        sep->setFixedSize(11, 11);
        sep->setPixmap(renderIconPixmap(IconId::ChevronRight, p.text_muted, 10, 1.6));
        crumbLayout_->addWidget(sep);
    };

    auto* rootBtn = new QPushButton(QStringLiteral("全部"), crumbHost_);
    rootBtn->setProperty("chip", true);
    rootBtn->setFont(ThemeManager::instance().captionFont(12, true));
    rootBtn->setFixedHeight(24);
    rootBtn->setCheckable(true);
    rootBtn->setChecked(drillState_.current_level == 0 && drillState_.path_filters.empty());
    connect(rootBtn, &QPushButton::clicked, this, [this]() { emit rollUpRequested(0); });
    crumbLayout_->addWidget(rootBtn);
    ++chipCount_;

    for (size_t i = 0; i < drillState_.path_filters.size(); ++i) {
        addSep();
        const auto& pf = drillState_.path_filters[i];
        QString valTxt = pf.is_null ? QStringLiteral("NULL") : studio::toQ(pf.value);
        auto* btn = new QPushButton(
            QStringLiteral("%1：%2").arg(studio::toQ(pf.label), valTxt), crumbHost_);
        btn->setProperty("chip", true);
        btn->setFont(ThemeManager::instance().captionFont(12, false));
        btn->setFixedHeight(24);
        const int targetLevel = static_cast<int>(i) + 1;
        connect(btn, &QPushButton::clicked, this,
                [this, targetLevel]() { emit rollUpRequested(targetLevel); });
        crumbLayout_->addWidget(btn);
        ++chipCount_;
    }

    const int lvl = drillState_.current_level;
    if (lvl >= 0 && static_cast<size_t>(lvl) < activeHierarchy_->levels.size()) {
        addSep();
        auto* curBtn = new QPushButton(
            studio::toQ(activeHierarchy_->levels[static_cast<size_t>(lvl)].label), crumbHost_);
        curBtn->setProperty("chip", true);
        curBtn->setFont(ThemeManager::instance().captionFont(12, true));
        curBtn->setFixedHeight(24);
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
    exitHierBtn_->setIcon(renderIcon(IconId::Close, p.text_secondary, 11, 1.7));

    hierarchySection_->setStyleSheet(
        QStringLiteral("QWidget#drillHierarchySection { background:%1; border:none; border-radius:0px; }")
            .arg(p.bg_subtle.name()));

    // D3 Zero-Colored-Stripe Craft Law: calm tonal wash + monochrome/semantic glyph, ZERO 2px left stripe!
    drillThroughIcon_->setPixmap(renderIconPixmap(IconId::Table, p.accent, 13, 1.65));
    drillThroughBanner_->setObjectName(QStringLiteral("drillThroughBanner"));
    drillThroughBanner_->setStyleSheet(
        QStringLiteral("QWidget#drillThroughBanner { background:%1; border:none; border-radius:0px; }")
            .arg(p.accent_subtle.name()));
    drillThroughLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-size:12px; font-weight:600; background:transparent;")
            .arg(p.text_primary.name()));

    timeTravelIcon_->setPixmap(renderIconPixmap(IconId::History, p.semantic_changed, 13, 1.65));
    timeTravelBanner_->setObjectName(QStringLiteral("timeTravelBanner"));
    timeTravelBanner_->setStyleSheet(
        QStringLiteral("QWidget#timeTravelBanner { background:%1; border:none; border-radius:0px; }")
            .arg(p.semantic_changed_bg.name()));
    timeTravelLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-size:12px; font-weight:600; background:transparent;")
            .arg(p.semantic_changed.name()));

    rebuildBreadcrumbs();
}

} // namespace aurry::ui
