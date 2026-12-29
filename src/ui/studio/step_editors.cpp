#include "ui/studio/step_editors.hpp"

#include "core/sql_utils.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSet>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace aurry::ui {

namespace {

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
    for (const auto& c : cols) {
        cb->addItem(studio::toQ(c.name));
    }
    if (!selected.isEmpty()) {
        cb->setCurrentText(selected);
    }
    return cb;
}

QWidget* makeDialogFooter(QDialog* dlg, const QString& okText = QStringLiteral("确定并应用")) {
    auto* host = new QWidget(dlg);
    auto* lay = new QHBoxLayout(host);
    lay->setContentsMargins(0, 6, 0, 0);
    lay->setSpacing(8);
    lay->addStretch(1);
    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), host);
    studio::applyButtonVariant(cancelBtn, "ghost");
    auto* okBtn = new QPushButton(okText, host);
    studio::applyButtonVariant(okBtn, "primary");
    QObject::connect(cancelBtn, &QPushButton::clicked, dlg, &QDialog::reject);
    QObject::connect(okBtn, &QPushButton::clicked, dlg, &QDialog::accept);
    lay->addWidget(cancelBtn);
    lay->addWidget(okBtn);
    return host;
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

// ============================================================================
// 内部可视化条件行 / 条件组控件（不使用 Q_OBJECT，纯 Qt6 lambda 信号槽）
// ============================================================================

class FilterConditionRow : public QWidget {
public:
    FilterConditionRow(const std::vector<ColumnSchema>& cols,
                       const FilterNode& init,
                       std::function<void(QWidget*)> onRemove,
                       QWidget* parent)
        : QWidget(parent), columns_(cols), listValues_(init.values) {
        auto* lay = new QHBoxLayout(this);
        lay->setContentsMargins(2, 2, 2, 2);
        lay->setSpacing(5);

        colCombo_ = makeColumnCombo(cols, studio::toQ(init.column), this);
        colCombo_->setMinimumWidth(115);

        opCombo_ = new QComboBox(this);
        for (int i = 0; i <= static_cast<int>(FilterOp::NotInList); ++i) {
            auto op = static_cast<FilterOp>(i);
            opCombo_->addItem(studio::filterOpLabelZh(op), i);
        }
        opCombo_->setCurrentIndex(static_cast<int>(init.op));
        opCombo_->setMinimumWidth(128);

        compareColCheck_ = new QCheckBox(QStringLiteral("按列对比"), this);
        compareColCheck_->setChecked(init.compare_to_column);

        typeCombo_ = new QComboBox(this);
        typeCombo_->addItem(QStringLiteral("文本"), QStringLiteral("text"));
        typeCombo_->addItem(QStringLiteral("数值"), QStringLiteral("number"));
        typeCombo_->addItem(QStringLiteral("日期"), QStringLiteral("date"));
        typeCombo_->addItem(QStringLiteral("时间"), QStringLiteral("timestamp"));
        typeCombo_->addItem(QStringLiteral("布尔"), QStringLiteral("bool"));
        int tidx = typeCombo_->findData(studio::toQ(init.value_type));
        if (tidx >= 0) typeCombo_->setCurrentIndex(tidx);
        typeCombo_->setMaximumWidth(74);

        val1Edit_ = new QLineEdit(studio::toQ(init.value), this);
        val1Edit_->setPlaceholderText(QStringLiteral("筛选值"));
        val1Edit_->setMinimumWidth(100);

        rhsColCombo_ = makeColumnCombo(cols, studio::toQ(init.value), this);
        rhsColCombo_->setMinimumWidth(100);

        val2Edit_ = new QLineEdit(studio::toQ(init.value2), this);
        val2Edit_->setPlaceholderText(QStringLiteral("上限值"));
        val2Edit_->setMaximumWidth(95);

        pasteListBtn_ = new QPushButton(this);
        updateListButtonText();

        caseCheck_ = new QCheckBox(QStringLiteral("区分大小写"), this);
        caseCheck_->setChecked(init.case_sensitive);

        auto* rmBtn = new QPushButton(QStringLiteral("×"), this);
        rmBtn->setFixedWidth(26);
        studio::applyButtonVariant(rmBtn, "ghost");

        lay->addWidget(colCombo_);
        lay->addWidget(opCombo_);
        lay->addWidget(compareColCheck_);
        lay->addWidget(typeCombo_);
        lay->addWidget(val1Edit_, 1);
        lay->addWidget(rhsColCombo_, 1);
        lay->addWidget(val2Edit_);
        lay->addWidget(pasteListBtn_);
        lay->addWidget(caseCheck_);
        lay->addWidget(rmBtn);

        QObject::connect(colCombo_, &QComboBox::currentTextChanged, this, [this](const QString& col) {
            for (const auto& c : columns_) {
                if (studio::toQ(c.name) == col) {
                    int idx = typeCombo_->findData(studio::valueTypeFromCategory(c.category));
                    if (idx >= 0) typeCombo_->setCurrentIndex(idx);
                    break;
                }
            }
        });
        QObject::connect(opCombo_, &QComboBox::currentIndexChanged, this,
                         [this](int) { refreshFieldVisibility(); });
        QObject::connect(compareColCheck_, &QCheckBox::toggled, this,
                         [this](bool) { refreshFieldVisibility(); });
        QObject::connect(pasteListBtn_, &QPushButton::clicked, this, [this]() { openListEditor(); });
        QObject::connect(rmBtn, &QPushButton::clicked, this, [this, onRemove]() {
            if (onRemove) onRemove(this);
        });

        refreshFieldVisibility();
    }

    [[nodiscard]] FilterNode toNode() const {
        FilterNode n;
        n.is_group = false;
        n.column = studio::toStd(colCombo_->currentText().trimmed());
        n.op = static_cast<FilterOp>(opCombo_->currentData().toInt());
        n.compare_to_column = compareColCheck_->isChecked() && !studio::filterOpIsList(n.op) &&
                              !studio::filterOpNeedsNoValue(n.op) &&
                              !studio::filterOpNeedsTwoValues(n.op);
        n.value_type = studio::toStd(typeCombo_->currentData().toString());
        n.value = n.compare_to_column ? studio::toStd(rhsColCombo_->currentText().trimmed())
                                      : studio::toStd(val1Edit_->text());
        n.value2 = studio::toStd(val2Edit_->text());
        n.values = listValues_;
        n.case_sensitive = caseCheck_->isChecked();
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
        const bool colCmp = compareColCheck_->isChecked() && !noVal && !twoVals && !isList;

        compareColCheck_->setVisible(!noVal && !twoVals && !isList);
        typeCombo_->setVisible(!noVal && !colCmp);
        val1Edit_->setVisible(!noVal && !isList && !colCmp);
        rhsColCombo_->setVisible(colCmp);
        val2Edit_->setVisible(twoVals);
        pasteListBtn_->setVisible(isList);

        const bool isTextOp = (op == FilterOp::Contains || op == FilterOp::NotContains ||
                               op == FilterOp::StartsWith || op == FilterOp::EndsWith ||
                               op == FilterOp::Regex || op == FilterOp::NotRegex);
        caseCheck_->setVisible(isTextOp);
    }

    void openListEditor() {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("批量 IN / NOT IN 值列表（支持从表格直接多行粘贴）"));
        dlg.resize(420, 340);
        auto* lay = new QVBoxLayout(&dlg);
        auto* hint = new QLabel(
            QStringLiteral("每行输入一个值（或直接粘贴单行逗号/制表符分隔列表），完整保留前导零与长编码："),
            &dlg);
        hint->setWordWrap(true);
        lay->addWidget(hint);

        auto* edit = new QPlainTextEdit(&dlg);
        edit->setFont(ThemeManager::instance().monoFont(12));
        QStringList existing;
        for (const auto& v : listValues_) existing << studio::toQ(v);
        edit->setPlainText(existing.join(QLatin1Char('\n')));
        lay->addWidget(edit, 1);

        auto* row = new QHBoxLayout();
        auto* pasteBtn = new QPushButton(QStringLiteral("从剪贴板追加粘贴"), &dlg);
        auto* countLbl = new QLabel(QStringLiteral("当前 %1 项").arg(listValues_.size()), &dlg);
        row->addWidget(pasteBtn);
        row->addWidget(countLbl);
        row->addStretch(1);
        lay->addLayout(row);
        lay->addWidget(makeDialogFooter(&dlg, QStringLiteral("保存列表")));

        auto refreshCnt = [edit, countLbl]() {
            countLbl->setText(
                QStringLiteral("当前 %1 项").arg(parsePastedListValues(edit->toPlainText()).size()));
        };
        QObject::connect(edit, &QPlainTextEdit::textChanged, &dlg, refreshCnt);
        QObject::connect(pasteBtn, &QPushButton::clicked, &dlg, [edit]() {
            if (auto* cb = QApplication::clipboard()) {
                QString t = cb->text();
                if (!t.isEmpty()) {
                    if (!edit->toPlainText().isEmpty()) edit->appendPlainText(t);
                    else edit->setPlainText(t);
                }
            }
        });

        if (dlg.exec() == QDialog::Accepted) {
            listValues_.clear();
            for (const QString& item : parsePastedListValues(edit->toPlainText())) {
                listValues_.push_back(studio::toStd(item));
            }
            updateListButtonText();
        }
    }

    std::vector<ColumnSchema> columns_;
    std::vector<std::string> listValues_;
    QComboBox* colCombo_ = nullptr;
    QComboBox* opCombo_ = nullptr;
    QCheckBox* compareColCheck_ = nullptr;
    QComboBox* typeCombo_ = nullptr;
    QLineEdit* val1Edit_ = nullptr;
    QComboBox* rhsColCombo_ = nullptr;
    QLineEdit* val2Edit_ = nullptr;
    QPushButton* pasteListBtn_ = nullptr;
    QCheckBox* caseCheck_ = nullptr;
};

class FilterGroupWidget : public QFrame {
public:
    FilterGroupWidget(const std::vector<ColumnSchema>& cols,
                      const FilterNode& init,
                      bool isRoot,
                      std::function<void(QWidget*)> onRemoveSelf,
                      QWidget* parent)
        : QFrame(parent), columns_(cols) {
        setProperty("card", true);
        auto* mainLay = new QVBoxLayout(this);
        mainLay->setContentsMargins(8, 8, 8, 8);
        mainLay->setSpacing(6);

        auto* hdr = new QHBoxLayout();
        hdr->setSpacing(6);

        logicCombo_ = new QComboBox(this);
        logicCombo_->addItem(QStringLiteral("满足全部条件 (AND)"), static_cast<int>(LogicOp::And));
        logicCombo_->addItem(QStringLiteral("满足任一条件 (OR)"), static_cast<int>(LogicOp::Or));
        logicCombo_->setCurrentIndex(init.logic == LogicOp::Or ? 1 : 0);

        negateCheck_ = new QCheckBox(QStringLiteral("整体取反 (NOT)"), this);
        negateCheck_->setChecked(init.negate);

        auto* addCondBtn = new QPushButton(QStringLiteral("+ 添加条件"), this);
        studio::applyButtonVariant(addCondBtn, "ghost");
        auto* addGrpBtn = new QPushButton(QStringLiteral("+ 添加嵌套组"), this);
        studio::applyButtonVariant(addGrpBtn, "ghost");

        hdr->addWidget(logicCombo_);
        hdr->addWidget(negateCheck_);
        hdr->addStretch(1);
        hdr->addWidget(addCondBtn);
        hdr->addWidget(addGrpBtn);
        if (!isRoot) {
            auto* delGrpBtn = new QPushButton(QStringLiteral("删除组"), this);
            studio::applyButtonVariant(delGrpBtn, "danger");
            QObject::connect(delGrpBtn, &QPushButton::clicked, this, [this, onRemoveSelf]() {
                if (onRemoveSelf) onRemoveSelf(this);
            });
            hdr->addWidget(delGrpBtn);
        }
        mainLay->addLayout(hdr);

        childrenLay_ = new QVBoxLayout();
        childrenLay_->setContentsMargins(10, 2, 0, 2);
        childrenLay_->setSpacing(4);
        mainLay->addLayout(childrenLay_);

        QObject::connect(addCondBtn, &QPushButton::clicked, this, [this]() {
            FilterNode cond;
            cond.is_group = false;
            if (!columns_.empty()) {
                cond.column = columns_.front().name;
                cond.value_type = studio::toStd(studio::valueTypeFromCategory(columns_.front().category));
            }
            addChildNode(cond);
        });
        QObject::connect(addGrpBtn, &QPushButton::clicked, this, [this]() {
            FilterNode sub = FilterNode::make_group(LogicOp::Or, false);
            FilterNode cond;
            if (!columns_.empty()) cond.column = columns_.front().name;
            sub.children.push_back(std::move(cond));
            addChildNode(sub);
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
        };
        if (node.is_group) {
            auto* grp = new FilterGroupWidget(columns_, node, false, removeCb, this);
            childrenLay_->addWidget(grp);
            childWidgets_.push_back(grp);
        } else {
            auto* row = new FilterConditionRow(columns_, node, removeCb, this);
            childrenLay_->addWidget(row);
            childWidgets_.push_back(row);
        }
    }

    [[nodiscard]] FilterNode toNode() const {
        FilterNode g = FilterNode::make_group(
            static_cast<LogicOp>(logicCombo_->currentData().toInt()), negateCheck_->isChecked());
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

private:
    std::vector<ColumnSchema> columns_;
    QComboBox* logicCombo_ = nullptr;
    QCheckBox* negateCheck_ = nullptr;
    QVBoxLayout* childrenLay_ = nullptr;
    std::vector<QWidget*> childWidgets_;
};

void addSortRowToTable(QTableWidget* table, const std::vector<ColumnSchema>& cols,
                       const SortSpec& s) {
    int r = table->rowCount();
    table->insertRow(r);
    table->setCellWidget(r, 0, makeColumnCombo(cols, studio::toQ(s.column), table));

    auto* dirCb = new QComboBox(table);
    dirCb->addItem(QStringLiteral("升序 ASC"), true);
    dirCb->addItem(QStringLiteral("降序 DESC"), false);
    dirCb->setCurrentIndex(s.ascending ? 0 : 1);
    table->setCellWidget(r, 1, dirCb);

    auto* nullCb = new QComboBox(table);
    nullCb->addItem(QStringLiteral("NULL 排后 (LAST)"), false);
    nullCb->addItem(QStringLiteral("NULL 排前 (FIRST)"), true);
    nullCb->setCurrentIndex(s.nulls_first ? 1 : 0);
    table->setCellWidget(r, 2, nullCb);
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

} // namespace

// ============================================================================
// FilterTreeWidget
// ============================================================================

FilterTreeWidget::FilterTreeWidget(const std::vector<ColumnSchema>& columns, QWidget* parent)
    : QWidget(parent), columns_(columns) {
    outerLayout_ = new QVBoxLayout(this);
    outerLayout_->setContentsMargins(0, 0, 0, 0);
    setFilterNode(FilterNode::make_group(LogicOp::And, false));
}

void FilterTreeWidget::setFilterNode(const FilterNode& node) {
    if (rootGroupWidget_) {
        outerLayout_->removeWidget(rootGroupWidget_);
        rootGroupWidget_->deleteLater();
        rootGroupWidget_ = nullptr;
    }
    FilterNode root = node;
    if (!root.is_group) {
        FilterNode wrapped = FilterNode::make_group(LogicOp::And, false);
        if (!root.column.empty()) wrapped.children.push_back(root);
        root = std::move(wrapped);
    }
    rootGroupWidget_ = new FilterGroupWidget(columns_, root, true, nullptr, this);
    outerLayout_->addWidget(rootGroupWidget_);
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
    }
}

// ============================================================================
// (1) ColumnOpsStepDialog
// ============================================================================

ColumnOpsStepDialog::ColumnOpsStepDialog(const StepEditorContext& ctx,
                                         const PipelineStep* existing,
                                         QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 1 — 列管理与清洗"));
    resize(820, 540);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("列管理与清洗"), this);
    lblRow->addWidget(labelEdit_, 1);
    mainLay->addLayout(lblRow);

    auto* split = new QSplitter(Qt::Horizontal, this);

    // 左侧：列勾选与重排
    auto* leftBox = new QGroupBox(QStringLiteral("列选择与显示顺序"), split);
    auto* lLay = new QVBoxLayout(leftBox);
    colList_ = new QListWidget(leftBox);
    lLay->addWidget(colList_, 1);

    keepOnlySelectedCheck_ =
        new QCheckBox(QStringLiteral("按此顺序仅保留勾选列（不勾选则仅隐藏未选列）"), leftBox);
    lLay->addWidget(keepOnlySelectedCheck_);

    auto* lBtns = new QHBoxLayout();
    auto* upBtn = new QPushButton(QStringLiteral("上移"), leftBox);
    auto* dnBtn = new QPushButton(QStringLiteral("下移"), leftBox);
    auto* allBtn = new QPushButton(QStringLiteral("全选"), leftBox);
    auto* noneBtn = new QPushButton(QStringLiteral("全不选"), leftBox);
    lBtns->addWidget(upBtn);
    lBtns->addWidget(dnBtn);
    lBtns->addWidget(allBtn);
    lBtns->addWidget(noneBtn);
    lLay->addLayout(lBtns);

    // 右侧：清洗与列变换操作队列
    auto* rightBox = new QGroupBox(QStringLiteral("列清洗与变换操作"), split);
    auto* rLay = new QVBoxLayout(rightBox);

    auto* actHdr = new QHBoxLayout();
    auto* addActBtn = new QPushButton(QStringLiteral("+ 添加变换"), rightBox);
    studio::applyButtonVariant(addActBtn, "primary");
    auto* delActBtn = new QPushButton(QStringLiteral("删除选中"), rightBox);
    actHdr->addWidget(addActBtn);
    actHdr->addWidget(delActBtn);
    actHdr->addStretch(1);
    rLay->addLayout(actHdr);

    actionList_ = new QListWidget(rightBox);
    actionList_->setMaximumHeight(130);
    rLay->addWidget(actionList_);

    auto* form = new QFormLayout();
    actKindCombo_ = new QComboBox(rightBox);
    for (int i = 0; i <= static_cast<int>(ColumnActionKind::Lower); ++i) {
        actKindCombo_->addItem(studio::columnActionLabelZh(static_cast<ColumnActionKind>(i)), i);
    }
    actColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, rightBox);
    form->addRow(QStringLiteral("变换类型:"), actKindCombo_);
    form->addRow(QStringLiteral("目标列:"), actColCombo_);
    rLay->addLayout(form);

    // Rename
    renameBox_ = new QWidget(rightBox);
    auto* rnForm = new QFormLayout(renameBox_);
    rnForm->setContentsMargins(0, 0, 0, 0);
    renameEdit_ = new QLineEdit(renameBox_);
    rnForm->addRow(QStringLiteral("新列名:"), renameEdit_);
    rLay->addWidget(renameBox_);

    // Cast
    castBox_ = new QWidget(rightBox);
    auto* caForm = new QFormLayout(castBox_);
    caForm->setContentsMargins(0, 0, 0, 0);
    castTypeCombo_ = new QComboBox(castBox_);
    castTypeCombo_->setEditable(true);
    castTypeCombo_->addItems({QStringLiteral("VARCHAR"), QStringLiteral("BIGINT"),
                              QStringLiteral("INTEGER"), QStringLiteral("DECIMAL(18,2)"),
                              QStringLiteral("DOUBLE"), QStringLiteral("DATE"),
                              QStringLiteral("TIMESTAMP"), QStringLiteral("BOOLEAN")});
    safeTryCastCheck_ = new QCheckBox(QStringLiteral("使用 TRY_CAST 安全转换（解析失败置 NULL）"), castBox_);
    safeTryCastCheck_->setChecked(true);
    caForm->addRow(QStringLiteral("目标类型:"), castTypeCombo_);
    caForm->addRow(QString(), safeTryCastCheck_);
    rLay->addWidget(castBox_);

    // FillNull
    fillBox_ = new QWidget(rightBox);
    auto* fiForm = new QFormLayout(fillBox_);
    fiForm->setContentsMargins(0, 0, 0, 0);
    fillValEdit_ = new QLineEdit(fillBox_);
    fillTypeCombo_ = new QComboBox(fillBox_);
    fillTypeCombo_->addItem(QStringLiteral("文本"), QStringLiteral("text"));
    fillTypeCombo_->addItem(QStringLiteral("数值"), QStringLiteral("number"));
    fillTypeCombo_->addItem(QStringLiteral("日期"), QStringLiteral("date"));
    fillTypeCombo_->addItem(QStringLiteral("布尔"), QStringLiteral("bool"));
    fiForm->addRow(QStringLiteral("填充值:"), fillValEdit_);
    fiForm->addRow(QStringLiteral("值类型:"), fillTypeCombo_);
    rLay->addWidget(fillBox_);

    // Trim
    trimBox_ = new QWidget(rightBox);
    auto* trForm = new QFormLayout(trimBox_);
    trForm->setContentsMargins(0, 0, 0, 0);
    trimModeCombo_ = new QComboBox(trimBox_);
    trimModeCombo_->addItem(QStringLiteral("去除两端空白 (both)"), QStringLiteral("both"));
    trimModeCombo_->addItem(QStringLiteral("仅去左侧空白 (left)"), QStringLiteral("left"));
    trimModeCombo_->addItem(QStringLiteral("仅去右侧空白 (right)"), QStringLiteral("right"));
    trForm->addRow(QStringLiteral("修剪模式:"), trimModeCombo_);
    rLay->addWidget(trimBox_);

    // RegexReplace
    regexBox_ = new QWidget(rightBox);
    auto* rxForm = new QFormLayout(regexBox_);
    rxForm->setContentsMargins(0, 0, 0, 0);
    regexPatEdit_ = new QLineEdit(regexBox_);
    regexRepEdit_ = new QLineEdit(regexBox_);
    regexGlobalCheck_ = new QCheckBox(QStringLiteral("全局替换所有匹配项 (g)"), regexBox_);
    regexGlobalCheck_->setChecked(true);
    rxForm->addRow(QStringLiteral("正则模式:"), regexPatEdit_);
    rxForm->addRow(QStringLiteral("替换文本:"), regexRepEdit_);
    rxForm->addRow(QString(), regexGlobalCheck_);
    rLay->addWidget(regexBox_);

    // Split
    splitBox_ = new QWidget(rightBox);
    auto* spLay = new QVBoxLayout(splitBox_);
    spLay->setContentsMargins(0, 0, 0, 0);
    auto* spRow = new QHBoxLayout();
    spRow->addWidget(new QLabel(QStringLiteral("分隔符:"), splitBox_));
    splitDelimEdit_ = new QLineEdit(QStringLiteral("-"), splitBox_);
    auto* addPartBtn = new QPushButton(QStringLiteral("+ 添加拆分段"), splitBox_);
    spRow->addWidget(splitDelimEdit_);
    spRow->addWidget(addPartBtn);
    spLay->addLayout(spRow);
    splitPartsTable_ = new QTableWidget(0, 2, splitBox_);
    splitPartsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("段序号 (1起始)"), QStringLiteral("输出列名")});
    splitPartsTable_->horizontalHeader()->setStretchLastSection(true);
    splitPartsTable_->verticalHeader()->setVisible(false);
    splitPartsTable_->setMaximumHeight(100);
    spLay->addWidget(splitPartsTable_);
    rLay->addWidget(splitBox_);

    rLay->addStretch(1);

    split->addWidget(leftBox);
    split->addWidget(rightBox);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    mainLay->addWidget(split, 1);
    mainLay->addWidget(makeDialogFooter(this));

    // 连接左侧列操作
    connect(upBtn, &QPushButton::clicked, this, [this]() {
        int r = colList_->currentRow();
        if (r > 0) {
            auto* it = colList_->takeItem(r);
            colList_->insertItem(r - 1, it);
            colList_->setCurrentRow(r - 1);
            keepOnlySelectedCheck_->setChecked(true);
        }
    });
    connect(dnBtn, &QPushButton::clicked, this, [this]() {
        int r = colList_->currentRow();
        if (r >= 0 && r + 1 < colList_->count()) {
            auto* it = colList_->takeItem(r);
            colList_->insertItem(r + 1, it);
            colList_->setCurrentRow(r + 1);
            keepOnlySelectedCheck_->setChecked(true);
        }
    });
    connect(allBtn, &QPushButton::clicked, this, [this]() {
        for (int i = 0; i < colList_->count(); ++i) colList_->item(i)->setCheckState(Qt::Checked);
    });
    connect(noneBtn, &QPushButton::clicked, this, [this]() {
        for (int i = 0; i < colList_->count(); ++i) colList_->item(i)->setCheckState(Qt::Unchecked);
    });

    // 连接右侧动作编辑
    connect(addActBtn, &QPushButton::clicked, this, [this]() {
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
    });
    connect(delActBtn, &QPushButton::clicked, this, [this]() {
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
    });
    connect(addPartBtn, &QPushButton::clicked, this, [this]() {
        int r = splitPartsTable_->rowCount();
        splitPartsTable_->insertRow(r);
        splitPartsTable_->setItem(r, 0, new QTableWidgetItem(QString::number(r + 1)));
        splitPartsTable_->setItem(r, 1, new QTableWidgetItem(QStringLiteral("part_%1").arg(r + 1)));
        saveActionEditorToSelection();
    });
    connect(actionList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!loadingAction_) {
            saveActionEditorToSelection();
            syncActionEditorFromSelection(row);
        }
    });
    auto onFieldChanged = [this]() {
        if (!loadingAction_) {
            updateActionFieldVisibility();
            saveActionEditorToSelection();
        }
    };
    connect(actKindCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
    connect(actColCombo_, &QComboBox::currentTextChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
    connect(renameEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
    connect(castTypeCombo_, &QComboBox::currentTextChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
    connect(safeTryCastCheck_, &QCheckBox::toggled, this, [onFieldChanged](bool) { onFieldChanged(); });
    connect(fillValEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
    connect(fillTypeCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
    connect(trimModeCombo_, &QComboBox::currentIndexChanged, this, [onFieldChanged](int) { onFieldChanged(); });
    connect(regexPatEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
    connect(regexRepEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });
    connect(regexGlobalCheck_, &QCheckBox::toggled, this, [onFieldChanged](bool) { onFieldChanged(); });
    connect(splitDelimEdit_, &QLineEdit::textChanged, this, [onFieldChanged](const QString&) { onFieldChanged(); });

    if (existing && std::holds_alternative<ColumnOpsSpec>(existing->spec)) {
        setSpec(std::get<ColumnOpsSpec>(existing->spec));
    } else {
        setSpec(ColumnOpsSpec{});
    }
}

void ColumnOpsStepDialog::setSpec(const ColumnOpsSpec& spec) {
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
}

void ColumnOpsStepDialog::syncActionEditorFromSelection(int row) {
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

    if (valid) {
        const auto& a = actions_[static_cast<size_t>(row)];
        actKindCombo_->setCurrentIndex(static_cast<int>(a.op));
        actColCombo_->setCurrentText(studio::toQ(a.column));
        renameEdit_->setText(studio::toQ(a.new_name));
        castTypeCombo_->setCurrentText(studio::toQ(a.target_type));
        safeTryCastCheck_->setChecked(a.safe_try_cast);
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
    }
    updateActionFieldVisibility();
    loadingAction_ = false;
}

void ColumnOpsStepDialog::saveActionEditorToSelection() {
    if (currentActionIdx_ < 0 || static_cast<size_t>(currentActionIdx_) >= actions_.size()) return;
    auto& a = actions_[static_cast<size_t>(currentActionIdx_)];
    a.op = static_cast<ColumnActionKind>(actKindCombo_->currentData().toInt());
    a.column = studio::toStd(actColCombo_->currentText().trimmed());
    a.new_name = studio::toStd(renameEdit_->text().trimmed());
    a.target_type = studio::toStd(castTypeCombo_->currentText().trimmed());
    a.safe_try_cast = safeTryCastCheck_->isChecked();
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
    if (auto* it = actionList_->item(currentActionIdx_)) {
        it->setText(
            QStringLiteral("%1 · %2").arg(studio::columnActionLabelZh(a.op), studio::toQ(a.column)));
    }
}

void ColumnOpsStepDialog::updateActionFieldVisibility() {
    const auto k = static_cast<ColumnActionKind>(actKindCombo_->currentData().toInt());
    renameBox_->setVisible(k == ColumnActionKind::Rename);
    castBox_->setVisible(k == ColumnActionKind::Cast);
    fillBox_->setVisible(k == ColumnActionKind::FillNull);
    trimBox_->setVisible(k == ColumnActionKind::Trim);
    regexBox_->setVisible(k == ColumnActionKind::RegexReplace);
    splitBox_->setVisible(k == ColumnActionKind::Split);
}

PipelineStep ColumnOpsStepDialog::buildStep() const {
    const_cast<ColumnOpsStepDialog*>(this)->saveActionEditorToSelection();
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

// ============================================================================
// (2) FilterStepDialog
// ============================================================================

FilterStepDialog::FilterStepDialog(const StepEditorContext& ctx,
                                   const PipelineStep* existing,
                                   QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 2 — 条件筛选（支持递归逻辑组与剪贴板批量 IN）"));
    resize(860, 500);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* topRow = new QHBoxLayout();
    topRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("条件筛选"), this);
    auto* pasteInBtn = new QPushButton(QStringLiteral("从剪贴板快速新建 IN 条件"), this);
    studio::applyButtonVariant(pasteInBtn, "ghost");
    topRow->addWidget(labelEdit_, 1);
    topRow->addWidget(pasteInBtn);
    mainLay->addLayout(topRow);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    treeWidget_ = new FilterTreeWidget(ctx_.inputColumns, scroll);
    scroll->setWidget(treeWidget_);
    mainLay->addWidget(scroll, 1);

    mainLay->addWidget(makeDialogFooter(this));

    connect(pasteInBtn, &QPushButton::clicked, this, [this]() {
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
    });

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
}

void FilterStepDialog::setSpec(const FilterSpec& spec) {
    treeWidget_->setFilterNode(spec.root);
}

PipelineStep FilterStepDialog::buildStep() const {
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

// ============================================================================
// (3) ComputeWindowStepDialog
// ============================================================================

ComputeWindowStepDialog::ComputeWindowStepDialog(const StepEditorContext& ctx,
                                                 const PipelineStep* existing,
                                                 QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 3 — 派生计算与可视化窗口函数"));
    resize(880, 580);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("派生与窗口计算"), this);
    lblRow->addWidget(labelEdit_, 1);
    mainLay->addLayout(lblRow);

    auto* split = new QSplitter(Qt::Horizontal, this);

    // 左侧：派生列列表
    auto* leftWidget = new QWidget(split);
    auto* lLay = new QVBoxLayout(leftWidget);
    lLay->setContentsMargins(0, 0, 0, 0);
    itemList_ = new QListWidget(leftWidget);
    lLay->addWidget(itemList_, 1);
    auto* lBtns = new QHBoxLayout();
    auto* addItemBtn = new QPushButton(QStringLiteral("+ 新增派生列"), leftWidget);
    studio::applyButtonVariant(addItemBtn, "primary");
    auto* delItemBtn = new QPushButton(QStringLiteral("删除"), leftWidget);
    lBtns->addWidget(addItemBtn);
    lBtns->addWidget(delItemBtn);
    lLay->addLayout(lBtns);

    // 右侧：单个派生列详情
    auto* rightWidget = new QWidget(split);
    auto* rLay = new QVBoxLayout(rightWidget);
    rLay->setContentsMargins(6, 0, 0, 0);
    rLay->setSpacing(8);

    auto* outRow = new QHBoxLayout();
    outColEdit_ = new QLineEdit(rightWidget);
    outColEdit_->setPlaceholderText(QStringLiteral("例如：净额 / 组内占比 / 累计金额"));
    overwriteCheck_ = new QCheckBox(QStringLiteral("覆盖同名原列"), rightWidget);
    outRow->addWidget(new QLabel(QStringLiteral("输出列名:"), rightWidget));
    outRow->addWidget(outColEdit_, 1);
    outRow->addWidget(overwriteCheck_);
    rLay->addLayout(outRow);

    modeTabs_ = new QTabWidget(rightWidget);

    // Tab 0: 公式表达式 + 可点击列名芯片
    auto* exprPage = new QWidget(modeTabs_);
    auto* eLay = new QVBoxLayout(exprPage);
    eLay->addWidget(new QLabel(QStringLiteral("点击下方列名芯片快速插入 DuckDB 公式表达式："), exprPage));

    auto* chipScroll = new QScrollArea(exprPage);
    chipScroll->setWidgetResizable(true);
    chipScroll->setMaximumHeight(68);
    chipScroll->setFrameShape(QFrame::NoFrame);
    auto* chipHost = new QWidget(chipScroll);
    auto* chipRow = new QHBoxLayout(chipHost);
    chipRow->setContentsMargins(2, 2, 2, 2);
    chipRow->setSpacing(4);
    for (const auto& col : ctx_.inputColumns) {
        auto* chip = new QPushButton(studio::toQ(col.name), chipHost);
        chip->setProperty("chip", true);
        connect(chip, &QPushButton::clicked, this, [this, colName = col.name]() {
            if (exprEdit_) exprEdit_->insertPlainText(studio::toQ(quote_ident(colName)));
        });
        chipRow->addWidget(chip);
    }
    chipRow->addStretch(1);
    chipScroll->setWidget(chipHost);
    eLay->addWidget(chipScroll);

    exprEdit_ = new QPlainTextEdit(exprPage);
    exprEdit_->setFont(ThemeManager::instance().monoFont(13));
    exprEdit_->setPlaceholderText(QStringLiteral("例如: \"amount\" - \"discount\" 或 ROUND(\"amount\" / NULLIF(\"qty\", 0), 2)"));
    eLay->addWidget(exprEdit_, 1);
    modeTabs_->addTab(exprPage, QStringLiteral("公式表达式"));

    // Tab 1: CASE WHEN 分支
    auto* casePage = new QWidget(modeTabs_);
    auto* cLay = new QVBoxLayout(casePage);
    auto* cHdr = new QHBoxLayout();
    auto* addBranchBtn = new QPushButton(QStringLiteral("+ 添加 WHEN 分支"), casePage);
    auto* editBranchBtn = new QPushButton(QStringLiteral("编辑选中分支条件…"), casePage);
    auto* delBranchBtn = new QPushButton(QStringLiteral("删除分支"), casePage);
    cHdr->addWidget(addBranchBtn);
    cHdr->addWidget(editBranchBtn);
    cHdr->addWidget(delBranchBtn);
    cHdr->addStretch(1);
    cLay->addLayout(cHdr);

    caseTable_ = new QTableWidget(0, 2, casePage);
    caseTable_->setHorizontalHeaderLabels(
        {QStringLiteral("WHEN 条件摘要"), QStringLiteral("THEN 返回表达式（如 '高' 或 \"amount\"）")});
    caseTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    caseTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    caseTable_->verticalHeader()->setVisible(false);
    cLay->addWidget(caseTable_, 1);

    auto* elseRow = new QHBoxLayout();
    elseRow->addWidget(new QLabel(QStringLiteral("ELSE 默认值表达式:"), casePage));
    elseExprEdit_ = new QLineEdit(QStringLiteral("NULL"), casePage);
    elseRow->addWidget(elseExprEdit_, 1);
    cLay->addLayout(elseRow);
    modeTabs_->addTab(casePage, QStringLiteral("条件分支 (CASE WHEN)"));

    // Tab 2: 可视化窗口函数（全部 15 个函数）
    auto* winPage = new QWidget(modeTabs_);
    auto* wLay = new QVBoxLayout(winPage);
    auto* wForm = new QFormLayout();

    winFuncCombo_ = new QComboBox(winPage);
    for (int i = 0; i <= static_cast<int>(WindowFunc::LastValue); ++i) {
        winFuncCombo_->addItem(studio::windowFuncLabelZh(static_cast<WindowFunc>(i)), i);
    }
    winTargetCombo_ = makeColumnCombo(ctx_.inputColumns, {}, winPage);

    auto* paramRow = new QHBoxLayout();
    ntileSpin_ = new QSpinBox(winPage);
    ntileSpin_->setRange(2, 1000);
    ntileSpin_->setValue(4);
    offsetSpin_ = new QSpinBox(winPage);
    offsetSpin_->setRange(1, 1000);
    offsetSpin_->setValue(1);
    defaultExprEdit_ = new QLineEdit(winPage);
    defaultExprEdit_->setPlaceholderText(QStringLiteral("LAG/LEAD 缺省值，如 0"));
    frameCombo_ = new QComboBox(winPage);
    frameCombo_->addItem(QStringLiteral("自动窗口帧"), static_cast<int>(WindowFrameMode::Auto));
    frameCombo_->addItem(QStringLiteral("首行至当前行 (UNBOUNDED PRECEDING TO CURRENT)"),
                         static_cast<int>(WindowFrameMode::UnboundedPrecedingToCurrent));
    frameCombo_->addItem(QStringLiteral("全分区范围 (UNBOUNDED PRECEDING TO FOLLOWING)"),
                         static_cast<int>(WindowFrameMode::UnboundedPrecedingToUnboundedFollowing));
    paramRow->addWidget(new QLabel(QStringLiteral("NTILE 桶数:"), winPage));
    paramRow->addWidget(ntileSpin_);
    paramRow->addWidget(new QLabel(QStringLiteral("偏移:"), winPage));
    paramRow->addWidget(offsetSpin_);
    paramRow->addWidget(defaultExprEdit_, 1);

    wForm->addRow(QStringLiteral("窗口函数:"), winFuncCombo_);
    wForm->addRow(QStringLiteral("统计/目标列:"), winTargetCombo_);
    wForm->addRow(QStringLiteral("函数参数:"), paramRow);
    wForm->addRow(QStringLiteral("窗口帧:"), frameCombo_);
    wLay->addLayout(wForm);

    auto* poRow = new QHBoxLayout();
    auto* pCol = new QVBoxLayout();
    pCol->addWidget(new QLabel(QStringLiteral("PARTITION BY 分区列:"), winPage));
    partitionList_ = new QListWidget(winPage);
    pCol->addWidget(partitionList_, 1);

    auto* oCol = new QVBoxLayout();
    auto* oHdr = new QHBoxLayout();
    oHdr->addWidget(new QLabel(QStringLiteral("ORDER BY 排序列:"), winPage));
    auto* addOrdBtn = new QPushButton(QStringLiteral("+ 添加"), winPage);
    auto* rmOrdBtn = new QPushButton(QStringLiteral("移除"), winPage);
    oHdr->addStretch(1);
    oHdr->addWidget(addOrdBtn);
    oHdr->addWidget(rmOrdBtn);
    oCol->addLayout(oHdr);

    orderByTable_ = new QTableWidget(0, 3, winPage);
    orderByTable_->setHorizontalHeaderLabels(
        {QStringLiteral("排序列"), QStringLiteral("方向"), QStringLiteral("NULL 位置")});
    orderByTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    orderByTable_->verticalHeader()->setVisible(false);
    oCol->addWidget(orderByTable_, 1);

    poRow->addLayout(pCol, 2);
    poRow->addLayout(oCol, 3);
    wLay->addLayout(poRow, 1);

    modeTabs_->addTab(winPage, QStringLiteral("可视化窗口函数"));
    rLay->addWidget(modeTabs_, 1);

    split->addWidget(leftWidget);
    split->addWidget(rightWidget);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 3);
    mainLay->addWidget(split, 1);
    mainLay->addWidget(makeDialogFooter(this));

    connect(addItemBtn, &QPushButton::clicked, this, [this]() {
        saveEditorToItem();
        ComputeItem it;
        it.output_column = studio::toStd(QStringLiteral("派生列_%1").arg(items_.size() + 1));
        it.mode = ComputeMode::Expression;
        items_.push_back(std::move(it));
        reloadItemList();
        itemList_->setCurrentRow(static_cast<int>(items_.size()) - 1);
    });
    connect(delItemBtn, &QPushButton::clicked, this, [this]() {
        int r = itemList_->currentRow();
        if (r < 0 || static_cast<size_t>(r) >= items_.size()) return;
        items_.erase(items_.begin() + r);
        currentIdx_ = -1;
        reloadItemList();
        if (!items_.empty()) {
            itemList_->setCurrentRow(std::min(r, static_cast<int>(items_.size()) - 1));
        }
    });
    connect(itemList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!loading_) {
            saveEditorToItem();
            loadItemIntoEditor(row);
        }
    });
    connect(outColEdit_, &QLineEdit::textChanged, this, [this](const QString& txt) {
        if (loading_ || currentIdx_ < 0) return;
        if (auto* it = itemList_->item(currentIdx_)) {
            it->setText(txt.isEmpty() ? QStringLiteral("(未命名列)") : txt);
        }
    });

    connect(addBranchBtn, &QPushButton::clicked, this, [this]() {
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
    });
    connect(editBranchBtn, &QPushButton::clicked, this, [this]() {
        if (currentIdx_ < 0) return;
        int r = caseTable_->currentRow();
        auto& branches = items_[static_cast<size_t>(currentIdx_)].case_branches;
        if (r < 0 || static_cast<size_t>(r) >= branches.size()) return;
        QDialog sub(this);
        sub.setWindowTitle(QStringLiteral("编辑 CASE WHEN 条件"));
        sub.resize(780, 400);
        auto* sl = new QVBoxLayout(&sub);
        auto* ft = new FilterTreeWidget(ctx_.inputColumns, &sub);
        ft->setFilterNode(branches[static_cast<size_t>(r)].when);
        sl->addWidget(ft, 1);
        sl->addWidget(makeDialogFooter(&sub, QStringLiteral("保存条件")));
        if (sub.exec() == QDialog::Accepted) {
            branches[static_cast<size_t>(r)].when = ft->filterNode();
            rebuildCaseTable();
        }
    });
    connect(delBranchBtn, &QPushButton::clicked, this, [this]() {
        if (currentIdx_ < 0) return;
        int r = caseTable_->currentRow();
        auto& branches = items_[static_cast<size_t>(currentIdx_)].case_branches;
        if (r >= 0 && static_cast<size_t>(r) < branches.size()) {
            branches.erase(branches.begin() + r);
            rebuildCaseTable();
        }
    });

    connect(addOrdBtn, &QPushButton::clicked, this, [this]() {
        SortSpec sp;
        if (!ctx_.inputColumns.empty()) sp.column = ctx_.inputColumns.front().name;
        addSortRowToTable(orderByTable_, ctx_.inputColumns, sp);
    });
    connect(rmOrdBtn, &QPushButton::clicked, this, [this]() {
        int r = orderByTable_->currentRow();
        if (r >= 0) orderByTable_->removeRow(r);
    });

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
}

void ComputeWindowStepDialog::setSpec(const ComputeWindowSpec& spec) {
    items_ = spec.items;
    if (items_.empty()) {
        ComputeItem it;
        it.output_column = "派生列_1";
        items_.push_back(std::move(it));
    }
    reloadItemList();
    itemList_->setCurrentRow(0);
    loadItemIntoEditor(0);
}

void ComputeWindowStepDialog::reloadItemList() {
    loading_ = true;
    itemList_->clear();
    for (const auto& it : items_) {
        itemList_->addItem(studio::toQ(it.output_column));
    }
    loading_ = false;
}

void ComputeWindowStepDialog::loadItemIntoEditor(int idx) {
    loading_ = true;
    currentIdx_ = idx;
    const bool valid = (idx >= 0 && static_cast<size_t>(idx) < items_.size());
    outColEdit_->setEnabled(valid);
    modeTabs_->setEnabled(valid);
    if (!valid) {
        loading_ = false;
        return;
    }

    const auto& it = items_[static_cast<size_t>(idx)];
    outColEdit_->setText(studio::toQ(it.output_column));
    overwriteCheck_->setChecked(it.overwrite);
    modeTabs_->setCurrentIndex(static_cast<int>(it.mode));

    exprEdit_->setPlainText(studio::toQ(it.expression));
    elseExprEdit_->setText(studio::toQ(it.else_expr));
    rebuildCaseTable();

    winFuncCombo_->setCurrentIndex(static_cast<int>(it.window_func));
    winTargetCombo_->setCurrentText(studio::toQ(it.target_column));
    ntileSpin_->setValue(it.ntile_n);
    offsetSpin_->setValue(it.offset);
    defaultExprEdit_->setText(studio::toQ(it.default_expr));
    frameCombo_->setCurrentIndex(static_cast<int>(it.frame));

    populateCheckableColumnList(partitionList_, ctx_.inputColumns, it.partition_by);
    orderByTable_->setRowCount(0);
    for (const auto& s : it.order_by) {
        addSortRowToTable(orderByTable_, ctx_.inputColumns, s);
    }
    loading_ = false;
}

void ComputeWindowStepDialog::rebuildCaseTable() {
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

void ComputeWindowStepDialog::saveEditorToItem() {
    if (currentIdx_ < 0 || static_cast<size_t>(currentIdx_) >= items_.size()) return;
    auto& it = items_[static_cast<size_t>(currentIdx_)];
    it.output_column = studio::toStd(outColEdit_->text().trimmed());
    if (it.output_column.empty()) it.output_column = "派生列";
    it.overwrite = overwriteCheck_->isChecked();
    it.mode = static_cast<ComputeMode>(modeTabs_->currentIndex());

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
}

PipelineStep ComputeWindowStepDialog::buildStep() const {
    const_cast<ComputeWindowStepDialog*>(this)->saveEditorToItem();
    ComputeWindowSpec spec;
    spec.items = items_;

    PipelineStep step;
    step.id = stepId_;
    step.kind = StepKind::ComputeWindow;
    step.label = studio::toStd(labelEdit_->text().trimmed());
    if (step.label.empty()) step.label = "派生与窗口计算";
    step.enabled = true;
    step.spec = std::move(spec);
    return step;
}

// ============================================================================
// (4) AggregatePivotStepDialog
// ============================================================================

AggregatePivotStepDialog::AggregatePivotStepDialog(const StepEditorContext& ctx,
                                                   const PipelineStep* existing,
                                                   QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 4 — 分组汇总与透视 / 逆透视"));
    resize(880, 560);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("分组汇总与透视"), this);
    lblRow->addWidget(labelEdit_, 1);
    mainLay->addLayout(lblRow);

    modeTabs_ = new QTabWidget(this);

    // Tab 0: 分组汇总 GROUP BY
    auto* grpPage = new QWidget(modeTabs_);
    auto* gLay = new QHBoxLayout(grpPage);

    auto* gLeft = new QVBoxLayout();
    gLeft->addWidget(new QLabel(QStringLiteral("分组维度列 (GROUP BY):"), grpPage));
    groupByList_ = new QListWidget(grpPage);
    gLeft->addWidget(groupByList_, 1);
    rollupCheck_ = new QCheckBox(QStringLiteral("启用 ROLLUP 自动小计与总计"), grpPage);
    gLeft->addWidget(rollupCheck_);

    auto* gRight = new QVBoxLayout();
    auto* aggHdr = new QHBoxLayout();
    aggHdr->addWidget(new QLabel(QStringLiteral("聚合统计指标:"), grpPage));
    auto* addAggBtn = new QPushButton(QStringLiteral("+ 添加指标"), grpPage);
    studio::applyButtonVariant(addAggBtn, "primary");
    auto* rmAggBtn = new QPushButton(QStringLiteral("删除"), grpPage);
    aggHdr->addStretch(1);
    aggHdr->addWidget(addAggBtn);
    aggHdr->addWidget(rmAggBtn);
    gRight->addLayout(aggHdr);

    aggTable_ = new QTableWidget(0, 5, grpPage);
    aggTable_->setHorizontalHeaderLabels(
        {QStringLiteral("聚合函数"), QStringLiteral("目标列"), QStringLiteral("输出别名"),
         QStringLiteral("分位/分隔符"), QStringLiteral("去重")});
    aggTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    aggTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    aggTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    aggTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    aggTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    aggTable_->verticalHeader()->setVisible(false);
    gRight->addWidget(aggTable_, 1);

    auto* havRow = new QHBoxLayout();
    havingBtn_ = new QPushButton(QStringLiteral("设置聚合后筛选 (HAVING)…"), grpPage);
    clearHavingBtn_ = new QPushButton(QStringLiteral("清除 HAVING"), grpPage);
    havRow->addWidget(havingBtn_);
    havRow->addWidget(clearHavingBtn_);
    havRow->addStretch(1);
    gRight->addLayout(havRow);

    gLay->addLayout(gLeft, 2);
    gLay->addLayout(gRight, 4);
    modeTabs_->addTab(grpPage, QStringLiteral("分组汇总 (GROUP BY)"));

    // Tab 1: 透视 PIVOT
    auto* pivPage = new QWidget(modeTabs_);
    auto* pLay = new QHBoxLayout(pivPage);
    auto* pLeft = new QVBoxLayout();
    pLeft->addWidget(new QLabel(QStringLiteral("行键列 (GROUP BY):"), pivPage));
    pivotRowKeysList_ = new QListWidget(pivPage);
    pLeft->addWidget(pivotRowKeysList_, 1);

    auto* pForm = new QFormLayout();
    pivotColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, pivPage);
    pivotValCombo_ = makeColumnCombo(ctx_.inputColumns, {}, pivPage);
    pivotAggCombo_ = new QComboBox(pivPage);
    for (int i = 0; i <= static_cast<int>(AggFunc::StringAgg); ++i) {
        pivotAggCombo_->addItem(studio::aggFuncLabelZh(static_cast<AggFunc>(i)), i);
    }
    pivotAggCombo_->setCurrentIndex(static_cast<int>(AggFunc::Sum));
    pivotInValuesEdit_ = new QLineEdit(pivPage);
    pivotInValuesEdit_->setPlaceholderText(QStringLiteral("可选，如 Q1, Q2, Q3, Q4（留空自动推断）"));
    pForm->addRow(QStringLiteral("透视展开列 (ON):"), pivotColCombo_);
    pForm->addRow(QStringLiteral("统计值列 (USING):"), pivotValCombo_);
    pForm->addRow(QStringLiteral("聚合函数:"), pivotAggCombo_);
    pForm->addRow(QStringLiteral("限定展开值 IN:"), pivotInValuesEdit_);

    pLay->addLayout(pLeft, 2);
    pLay->addLayout(pForm, 3);
    modeTabs_->addTab(pivPage, QStringLiteral("透视表 (PIVOT)"));

    // Tab 2: 逆透视 UNPIVOT
    auto* unpivPage = new QWidget(modeTabs_);
    auto* uLay = new QHBoxLayout(unpivPage);
    auto* uLeft = new QVBoxLayout();
    uLeft->addWidget(new QLabel(QStringLiteral("选择需要转为行的宽表列:"), unpivPage));
    unpivotColsList_ = new QListWidget(unpivPage);
    uLeft->addWidget(unpivotColsList_, 1);

    auto* uForm = new QFormLayout();
    unpivotNameEdit_ = new QLineEdit(QStringLiteral("指标名称"), unpivPage);
    unpivotValEdit_ = new QLineEdit(QStringLiteral("指标值"), unpivPage);
    unpivotNullsCheck_ = new QCheckBox(QStringLiteral("保留空值行 (INCLUDE NULLS)"), unpivPage);
    uForm->addRow(QStringLiteral("名称列 (NAME):"), unpivotNameEdit_);
    uForm->addRow(QStringLiteral("数值列 (VALUE):"), unpivotValEdit_);
    uForm->addRow(QString(), unpivotNullsCheck_);

    uLay->addLayout(uLeft, 2);
    uLay->addLayout(uForm, 3);
    modeTabs_->addTab(unpivPage, QStringLiteral("逆透视 (UNPIVOT)"));

    mainLay->addWidget(modeTabs_, 1);
    mainLay->addWidget(makeDialogFooter(this));

    connect(addAggBtn, &QPushButton::clicked, this, [this]() {
        AggSpec a;
        a.func = AggFunc::Sum;
        if (!ctx_.inputColumns.empty()) a.column = ctx_.inputColumns.front().name;
        a.alias = studio::toStd(QStringLiteral("指标_%1").arg(aggTable_->rowCount() + 1));
        addAggRow(a);
    });
    connect(rmAggBtn, &QPushButton::clicked, this, [this]() {
        int r = aggTable_->currentRow();
        if (r >= 0) aggTable_->removeRow(r);
    });
    connect(havingBtn_, &QPushButton::clicked, this, [this]() {
        // 构造聚合输出列清单供 HAVING 选择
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
        QDialog sub(this);
        sub.setWindowTitle(QStringLiteral("设置聚合后筛选条件 (HAVING)"));
        sub.resize(780, 400);
        auto* sl = new QVBoxLayout(&sub);
        auto* ft = new FilterTreeWidget(havCols.empty() ? ctx_.inputColumns : havCols, &sub);
        if (havingFilter_.has_value()) ft->setFilterNode(*havingFilter_);
        sl->addWidget(ft, 1);
        sl->addWidget(makeDialogFooter(&sub, QStringLiteral("保存 HAVING")));
        if (sub.exec() == QDialog::Accepted) {
            FilterNode fn = ft->filterNode();
            havingFilter_ = fn.children.empty() ? std::nullopt : std::make_optional(fn);
            updateHavingButton();
        }
    });
    connect(clearHavingBtn_, &QPushButton::clicked, this, [this]() {
        havingFilter_.reset();
        updateHavingButton();
    });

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
}

void AggregatePivotStepDialog::setSpec(const AggregatePivotSpec& spec) {
    modeTabs_->setCurrentIndex(static_cast<int>(spec.mode));
    populateCheckableColumnList(groupByList_, ctx_.inputColumns, spec.group_by);
    rollupCheck_->setChecked(spec.rollup);

    aggTable_->setRowCount(0);
    for (const auto& a : spec.aggregations) {
        addAggRow(a);
    }
    havingFilter_ = spec.having;
    updateHavingButton();

    populateCheckableColumnList(pivotRowKeysList_, ctx_.inputColumns, spec.pivot.row_keys);
    if (!spec.pivot.pivot_column.empty()) {
        pivotColCombo_->setCurrentText(studio::toQ(spec.pivot.pivot_column));
    }
    if (!spec.pivot.value_column.empty()) {
        pivotValCombo_->setCurrentText(studio::toQ(spec.pivot.value_column));
    }
    pivotAggCombo_->setCurrentIndex(static_cast<int>(spec.pivot.agg_func));
    QStringList inVals;
    for (const auto& v : spec.pivot.in_values) inVals << studio::toQ(v);
    pivotInValuesEdit_->setText(inVals.join(QStringLiteral(", ")));

    populateCheckableColumnList(unpivotColsList_, ctx_.inputColumns, spec.unpivot.unpivot_columns);
    unpivotNameEdit_->setText(studio::toQ(spec.unpivot.name_column));
    unpivotValEdit_->setText(studio::toQ(spec.unpivot.value_column));
    unpivotNullsCheck_->setChecked(spec.unpivot.include_nulls);
}

void AggregatePivotStepDialog::addAggRow(const AggSpec& a) {
    int r = aggTable_->rowCount();
    aggTable_->insertRow(r);

    auto* funcCb = new QComboBox(aggTable_);
    for (int i = 0; i <= static_cast<int>(AggFunc::StringAgg); ++i) {
        funcCb->addItem(studio::aggFuncLabelZh(static_cast<AggFunc>(i)), i);
    }
    funcCb->setCurrentIndex(static_cast<int>(a.func));
    aggTable_->setCellWidget(r, 0, funcCb);

    auto* colCb = makeColumnCombo(ctx_.inputColumns, studio::toQ(a.column), aggTable_);
    colCb->setEnabled(a.func != AggFunc::CountAll);
    aggTable_->setCellWidget(r, 1, colCb);
    connect(funcCb, &QComboBox::currentIndexChanged, this, [funcCb, colCb](int) {
        colCb->setEnabled(static_cast<AggFunc>(funcCb->currentData().toInt()) != AggFunc::CountAll);
    });

    aggTable_->setItem(r, 2, new QTableWidgetItem(studio::toQ(a.alias)));
    QString extra = (a.func == AggFunc::Quantile)
                        ? QString::number(a.quantile, 'f', 2)
                        : studio::toQ(a.separator);
    aggTable_->setItem(r, 3, new QTableWidgetItem(extra));

    auto* distChk = new QCheckBox(aggTable_);
    distChk->setChecked(a.distinct);
    aggTable_->setCellWidget(r, 4, distChk);
}

void AggregatePivotStepDialog::updateHavingButton() {
    const bool has = havingFilter_.has_value() && !havingFilter_->children.empty();
    havingBtn_->setText(has ? QStringLiteral("已配置 HAVING (%1 项)…")
                                  .arg(havingFilter_->children.size())
                            : QStringLiteral("设置聚合后筛选 (HAVING)…"));
    clearHavingBtn_->setVisible(has);
}

PipelineStep AggregatePivotStepDialog::buildStep() const {
    AggregatePivotSpec spec;
    spec.mode = static_cast<AggregateMode>(modeTabs_->currentIndex());
    spec.group_by = checkedItemsFromList(groupByList_);
    spec.rollup = rollupCheck_->isChecked();
    spec.having = havingFilter_;

    for (int r = 0; r < aggTable_->rowCount(); ++r) {
        auto* funcCb = qobject_cast<QComboBox*>(aggTable_->cellWidget(r, 0));
        auto* colCb = qobject_cast<QComboBox*>(aggTable_->cellWidget(r, 1));
        auto* distChk = qobject_cast<QCheckBox*>(aggTable_->cellWidget(r, 4));
        if (!funcCb) continue;
        AggSpec a;
        a.func = static_cast<AggFunc>(funcCb->currentData().toInt());
        a.column = (a.func == AggFunc::CountAll || !colCb) ? "" : studio::toStd(colCb->currentText().trimmed());
        a.alias = aggTable_->item(r, 2) ? studio::toStd(aggTable_->item(r, 2)->text().trimmed()) : "";
        if (a.alias.empty()) {
            a.alias = studio::toStd(QStringLiteral("聚合_%1").arg(r + 1));
        }
        QString extra = aggTable_->item(r, 3) ? aggTable_->item(r, 3)->text().trimmed() : QString();
        if (a.func == AggFunc::Quantile) {
            bool ok = false;
            double q = extra.toDouble(&ok);
            a.quantile = (ok && q >= 0.0 && q <= 1.0) ? q : 0.95;
        } else if (a.func == AggFunc::StringAgg) {
            a.separator = extra.isEmpty() ? "," : studio::toStd(extra);
        }
        a.distinct = distChk && distChk->isChecked();
        spec.aggregations.push_back(std::move(a));
    }

    spec.pivot.row_keys = checkedItemsFromList(pivotRowKeysList_);
    spec.pivot.pivot_column = studio::toStd(pivotColCombo_->currentText().trimmed());
    spec.pivot.value_column = studio::toStd(pivotValCombo_->currentText().trimmed());
    spec.pivot.agg_func = static_cast<AggFunc>(pivotAggCombo_->currentData().toInt());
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
    step.label = studio::toStd(labelEdit_->text().trimmed());
    if (step.label.empty()) step.label = "分组汇总与透视";
    step.enabled = true;
    step.spec = std::move(spec);
    return step;
}

// ============================================================================
// (5) JoinSetOpStepDialog (含实时异步关联匹配率与扇出膨胀预检卡片)
// ============================================================================

JoinSetOpStepDialog::JoinSetOpStepDialog(const StepEditorContext& ctx,
                                         const PipelineStep* existing,
                                         QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 5 — 多表关联与集合运算（含实时匹配率与扇出膨胀预警）"));
    resize(880, 620);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("多表关联与集合"), this);
    lblRow->addWidget(labelEdit_, 1);
    mainLay->addLayout(lblRow);

    modeTabs_ = new QTabWidget(this);

    // Tab 0: 多表关联 JOIN
    auto* joinPage = new QWidget(modeTabs_);
    auto* jLay = new QVBoxLayout(joinPage);
    jLay->setSpacing(8);

    auto* topGrid = new QHBoxLayout();
    joinRightCombo_ = new QComboBox(joinPage);
    joinRightCombo_->setEditable(true);
    for (const auto& r : ctx_.catalogRelations) {
        joinRightCombo_->addItem(studio::toQ(r.name));
    }
    joinTypeCombo_ = new QComboBox(joinPage);
    for (int i = 0; i <= static_cast<int>(JoinType::Anti); ++i) {
        joinTypeCombo_->addItem(studio::joinTypeLabelZh(static_cast<JoinType>(i)), i);
    }
    joinTypeCombo_->setCurrentIndex(static_cast<int>(JoinType::Left));

    rightPrefixEdit_ = new QLineEdit(QStringLiteral("右_"), joinPage);
    rightPrefixEdit_->setMaximumWidth(90);

    topGrid->addWidget(new QLabel(QStringLiteral("右表/视图:"), joinPage));
    topGrid->addWidget(joinRightCombo_, 1);
    topGrid->addWidget(new QLabel(QStringLiteral("关联方式:"), joinPage));
    topGrid->addWidget(joinTypeCombo_, 1);
    topGrid->addWidget(new QLabel(QStringLiteral("右表列前缀:"), joinPage));
    topGrid->addWidget(rightPrefixEdit_);
    jLay->addLayout(topGrid);

    // 实时关联预检横幅卡片
    preflightCard_ = new QFrame(joinPage);
    preflightCard_->setProperty("card", true);
    auto* pfLay = new QVBoxLayout(preflightCard_);
    pfLay->setContentsMargins(10, 8, 10, 8);
    pfLay->setSpacing(4);

    auto* pfHdr = new QHBoxLayout();
    preflightTitle_ = new QLabel(QStringLiteral("实时关联预检（匹配率与扇出分析）"), preflightCard_);
    preflightTitle_->setFont(ThemeManager::instance().uiFont(12, true));
    preflightRefreshBtn_ = new QPushButton(QStringLiteral("立即预检"), preflightCard_);
    studio::applyButtonVariant(preflightRefreshBtn_, "ghost");
    pfHdr->addWidget(preflightTitle_);
    pfHdr->addStretch(1);
    pfHdr->addWidget(preflightRefreshBtn_);
    pfLay->addLayout(pfHdr);

    preflightStats_ = new QLabel(QStringLiteral("选择右表并配置至少一对关联键后自动分析匹配率与预计输出行数。"),
                                 preflightCard_);
    preflightStats_->setWordWrap(true);
    preflightWarning_ = new QLabel(preflightCard_);
    preflightWarning_->setWordWrap(true);
    preflightWarning_->setVisible(false);
    pfLay->addWidget(preflightStats_);
    pfLay->addWidget(preflightWarning_);
    jLay->addWidget(preflightCard_);

    // 关联键对表格 + 可选右表保留列
    auto* bodySplit = new QSplitter(Qt::Horizontal, joinPage);

    auto* keysHost = new QWidget(bodySplit);
    auto* kLay = new QVBoxLayout(keysHost);
    kLay->setContentsMargins(0, 0, 0, 0);
    auto* kHdr = new QHBoxLayout();
    kHdr->addWidget(new QLabel(QStringLiteral("关联键对 (ON):"), keysHost));
    auto* addKeyBtn = new QPushButton(QStringLiteral("+ 添加键对"), keysHost);
    auto* rmKeyBtn = new QPushButton(QStringLiteral("移除"), keysHost);
    kHdr->addStretch(1);
    kHdr->addWidget(addKeyBtn);
    kHdr->addWidget(rmKeyBtn);
    kLay->addLayout(kHdr);

    keysTable_ = new QTableWidget(0, 3, keysHost);
    keysTable_->setHorizontalHeaderLabels(
        {QStringLiteral("左表键列"), QStringLiteral("右表键列"), QStringLiteral("NULL 安全相等")});
    keysTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    keysTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    keysTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    keysTable_->verticalHeader()->setVisible(false);
    kLay->addWidget(keysTable_, 1);

    auto* rColsHost = new QWidget(bodySplit);
    auto* rcLay = new QVBoxLayout(rColsHost);
    rcLay->setContentsMargins(0, 0, 0, 0);
    rcLay->addWidget(new QLabel(QStringLiteral("保留右表列（不勾选任何项表示保留全部）:"), rColsHost));
    rightColsList_ = new QListWidget(rColsHost);
    rcLay->addWidget(rightColsList_, 1);

    bodySplit->addWidget(keysHost);
    bodySplit->addWidget(rColsHost);
    bodySplit->setStretchFactor(0, 3);
    bodySplit->setStretchFactor(1, 2);
    jLay->addWidget(bodySplit, 1);

    modeTabs_->addTab(joinPage, QStringLiteral("多表关联 (JOIN)"));

    // Tab 1: 集合运算 SET OP
    auto* setPage = new QWidget(modeTabs_);
    auto* sForm = new QFormLayout(setPage);
    setRightCombo_ = new QComboBox(setPage);
    setRightCombo_->setEditable(true);
    for (const auto& r : ctx_.catalogRelations) {
        setRightCombo_->addItem(studio::toQ(r.name));
    }
    setOpCombo_ = new QComboBox(setPage);
    for (int i = 0; i <= static_cast<int>(SetOpType::Except); ++i) {
        setOpCombo_->addItem(studio::setOpLabelZh(static_cast<SetOpType>(i)), i);
    }
    byNameCheck_ = new QCheckBox(QStringLiteral("按列名自动对齐合并 (BY NAME)"), setPage);
    byNameCheck_->setChecked(true);
    sForm->addRow(QStringLiteral("合并对象表/视图:"), setRightCombo_);
    sForm->addRow(QStringLiteral("集合运算类型:"), setOpCombo_);
    sForm->addRow(QString(), byNameCheck_);
    modeTabs_->addTab(setPage, QStringLiteral("集合运算 (UNION / INTERSECT / EXCEPT)"));

    mainLay->addWidget(modeTabs_, 1);
    mainLay->addWidget(makeDialogFooter(this));

    preflightTimer_ = new QTimer(this);
    preflightTimer_->setSingleShot(true);
    preflightTimer_->setInterval(250);
    connect(preflightTimer_, &QTimer::timeout, this, &JoinSetOpStepDialog::runPreflightAsync);
    connect(preflightRefreshBtn_, &QPushButton::clicked, this,
            &JoinSetOpStepDialog::triggerPreflightNow);

    connect(joinRightCombo_, &QComboBox::currentTextChanged, this, [this](const QString&) {
        reloadRightSchema();
        schedulePreflight();
    });
    connect(addKeyBtn, &QPushButton::clicked, this, [this]() {
        JoinKeyPair kp;
        if (!ctx_.inputColumns.empty()) kp.left_column = ctx_.inputColumns.front().name;
        if (!rightCols_.empty()) kp.right_column = rightCols_.front().name;
        addKeyRow(kp);
        schedulePreflight();
    });
    connect(rmKeyBtn, &QPushButton::clicked, this, [this]() {
        int r = keysTable_->currentRow();
        if (r >= 0) {
            keysTable_->removeRow(r);
            schedulePreflight();
        }
    });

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
}

JoinSetOpStepDialog::~JoinSetOpStepDialog() {
    preflightGen_.fetch_add(1);
    joinPreflightThread();
}

void JoinSetOpStepDialog::joinPreflightThread() {
    if (preflightWorker_.joinable()) {
        preflightWorker_.join();
    }
}

void JoinSetOpStepDialog::setSpec(const JoinSetOpSpec& spec) {
    modeTabs_->setCurrentIndex(static_cast<int>(spec.mode));
    if (!spec.right_source.empty()) {
        joinRightCombo_->setCurrentText(studio::toQ(spec.right_source));
        setRightCombo_->setCurrentText(studio::toQ(spec.right_source));
    }
    reloadRightSchema();
    joinTypeCombo_->setCurrentIndex(static_cast<int>(spec.join_type));
    rightPrefixEdit_->setText(studio::toQ(spec.right_prefix));

    keysTable_->setRowCount(0);
    for (const auto& kp : spec.keys) addKeyRow(kp);
    populateCheckableColumnList(rightColsList_, rightCols_, spec.select_right_columns);

    setOpCombo_->setCurrentIndex(static_cast<int>(spec.set_op));
    byNameCheck_->setChecked(spec.by_name);
    schedulePreflight();
}

void JoinSetOpStepDialog::reloadRightSchema() {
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
    // 同步刷新关联键表中右表下拉候选
    for (int r = 0; r < keysTable_->rowCount(); ++r) {
        if (auto* cb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 1))) {
            const QString cur = cb->currentText();
            cb->clear();
            for (const auto& c : rightCols_) cb->addItem(studio::toQ(c.name));
            cb->setCurrentText(cur);
        }
    }
}

void JoinSetOpStepDialog::addKeyRow(const JoinKeyPair& kp) {
    int r = keysTable_->rowCount();
    keysTable_->insertRow(r);
    auto* lCb = makeColumnCombo(ctx_.inputColumns, studio::toQ(kp.left_column), keysTable_);
    auto* rCb = makeColumnCombo(rightCols_, studio::toQ(kp.right_column), keysTable_);
    auto* nsChk = new QCheckBox(keysTable_);
    nsChk->setChecked(kp.null_safe);

    connect(lCb, &QComboBox::currentTextChanged, this, [this](const QString&) { schedulePreflight(); });
    connect(rCb, &QComboBox::currentTextChanged, this, [this](const QString&) { schedulePreflight(); });
    connect(nsChk, &QCheckBox::toggled, this, [this](bool) { schedulePreflight(); });

    keysTable_->setCellWidget(r, 0, lCb);
    keysTable_->setCellWidget(r, 1, rCb);
    keysTable_->setCellWidget(r, 2, nsChk);
}

void JoinSetOpStepDialog::schedulePreflight() {
    if (preflightTimer_) preflightTimer_->start();
}

void JoinSetOpStepDialog::triggerPreflightNow() {
    if (preflightTimer_) preflightTimer_->stop();
    runPreflightAsync();
}

QString JoinSetOpStepDialog::preflightSummaryText() const {
    return preflightStats_->text() + QLatin1Char(' ') + preflightWarning_->text();
}

void JoinSetOpStepDialog::runPreflightAsync() {
    if (!ctx_.engine || ctx_.prevStepSql.trimmed().isEmpty()) return;
    const QString rightRel = joinRightCombo_->currentText().trimmed();
    if (rightRel.isEmpty()) return;

    std::vector<JoinKeyPair> keys;
    for (int r = 0; r < keysTable_->rowCount(); ++r) {
        auto* lCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 0));
        auto* rCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 1));
        auto* nsChk = qobject_cast<QCheckBox*>(keysTable_->cellWidget(r, 2));
        if (!lCb || !rCb) continue;
        std::string lc = studio::toStd(lCb->currentText().trimmed());
        std::string rc = studio::toStd(rCb->currentText().trimmed());
        if (!lc.empty() && !rc.empty()) {
            keys.push_back(JoinKeyPair{std::move(lc), std::move(rc), nsChk && nsChk->isChecked()});
        }
    }
    if (keys.empty()) {
        preflightStats_->setText(QStringLiteral("请添加至少一对关联键以执行实时匹配率预检。"));
        preflightWarning_->setVisible(false);
        return;
    }

    const uint64_t gen = preflightGen_.fetch_add(1) + 1;
    joinPreflightThread();
    preflightStats_->setText(QStringLiteral("正在分析左/右表关联匹配率与扇出倍数…"));
    preflightWarning_->setVisible(false);

    const std::string leftSql = studio::toStd(ctx_.prevStepSql);
    const std::string rightStd = studio::toStd(rightRel);

    preflightWorker_ = std::thread([this, gen, leftSql, rightStd, keys = std::move(keys)]() {
        auto res = ctx_.engine->analyze_join(leftSql, rightStd, keys);
        QMetaObject::invokeMethod(
            this,
            [this, gen, res = std::move(res)]() mutable {
                if (preflightGen_.load() != gen) return;
                if (!res.has_value()) {
                    preflightStats_->setText(
                        QStringLiteral("预检暂不可用: %1").arg(studio::toQ(res.error().message)));
                    preflightWarning_->setVisible(false);
                    return;
                }
                displayPreflightReport(res.value());
            },
            Qt::QueuedConnection);
    });
}

void JoinSetOpStepDialog::displayPreflightReport(const JoinPreflightReport& rep) {
    const auto& p = ThemeManager::instance().palette();
    preflightStats_->setText(
        QStringLiteral("左表 %1 行 · 右表 %2 行 ｜ 左匹配率 %3%（%4 行） · 右匹配率 %5%（%6 行） ｜ 预计输出 %7 行（扇出 %8×）")
            .arg(studio::formatGroupedInt(rep.left_rows))
            .arg(studio::formatGroupedInt(rep.right_rows))
            .arg(rep.left_match_rate * 100.0, 0, 'f', 1)
            .arg(studio::formatGroupedInt(rep.left_matched_rows))
            .arg(rep.right_match_rate * 100.0, 0, 'f', 1)
            .arg(studio::formatGroupedInt(rep.right_matched_rows))
            .arg(studio::formatGroupedInt(rep.estimated_output_rows))
            .arg(rep.fanout_ratio, 0, 'f', 2));

    if (rep.has_fanout_warning) {
        preflightCard_->setStyleSheet(
            QStringLiteral("QFrame { background:%1; border:1.5px solid %2; border-radius:7px; }")
                .arg(p.semantic_changed_bg.name(), p.semantic_changed.name()));
        preflightWarning_->setVisible(true);
        preflightWarning_->setStyleSheet(
            QStringLiteral("color:%1; font-weight:600; background:transparent;")
                .arg(p.semantic_changed.name()));
        const QString warn = rep.warning_text.empty()
                                 ? QStringLiteral("检测到关联键存在重复，结果集可能产生 1:N / M:N 扇出膨胀！")
                                 : studio::toQ(rep.warning_text);
        preflightWarning_->setText(QStringLiteral("⚠ 扇出膨胀警示：%1").arg(warn));
    } else {
        preflightCard_->setStyleSheet(
            QStringLiteral("QFrame { background:%1; border:1px solid %2; border-radius:7px; }")
                .arg(p.semantic_added_bg.name(), p.semantic_added.name()));
        preflightWarning_->setVisible(true);
        preflightWarning_->setStyleSheet(
            QStringLiteral("color:%1; font-weight:600; background:transparent;")
                .arg(p.semantic_added.name()));
        preflightWarning_->setText(QStringLiteral("✓ 未检测到扇出膨胀风险（1:1 / N:1 精准关联）"));
    }
}

PipelineStep JoinSetOpStepDialog::buildStep() const {
    JoinSetOpSpec spec;
    spec.mode = static_cast<JoinSetMode>(modeTabs_->currentIndex());
    if (spec.mode == JoinSetMode::Join) {
        spec.right_source = studio::toStd(joinRightCombo_->currentText().trimmed());
        spec.join_type = static_cast<JoinType>(joinTypeCombo_->currentData().toInt());
        spec.right_prefix = studio::toStd(rightPrefixEdit_->text());
        for (int r = 0; r < keysTable_->rowCount(); ++r) {
            auto* lCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 0));
            auto* rCb = qobject_cast<QComboBox*>(keysTable_->cellWidget(r, 1));
            auto* nsChk = qobject_cast<QCheckBox*>(keysTable_->cellWidget(r, 2));
            if (!lCb || !rCb) continue;
            std::string lc = studio::toStd(lCb->currentText().trimmed());
            std::string rc = studio::toStd(rCb->currentText().trimmed());
            if (!lc.empty() && !rc.empty()) {
                spec.keys.push_back(
                    JoinKeyPair{std::move(lc), std::move(rc), nsChk && nsChk->isChecked()});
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
    step.label = studio::toStd(labelEdit_->text().trimmed());
    if (step.label.empty()) step.label = "多表关联与集合";
    step.enabled = true;
    step.spec = std::move(spec);
    return step;
}

// ============================================================================
// (6) DedupeSampleStepDialog
// ============================================================================

DedupeSampleStepDialog::DedupeSampleStepDialog(const StepEditorContext& ctx,
                                               const PipelineStep* existing,
                                               QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 6 — 去重、查重与可复现抽样"));
    resize(820, 520);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("去重查重与抽样"), this);
    lblRow->addWidget(labelEdit_, 1);
    mainLay->addLayout(lblRow);

    modeTabs_ = new QTabWidget(this);

    // Tab 0: 去重 Deduplicate
    auto* ddPage = new QWidget(modeTabs_);
    auto* ddLay = new QHBoxLayout(ddPage);
    auto* ddLeft = new QVBoxLayout();
    ddLeft->addWidget(new QLabel(QStringLiteral("去重判定键列:"), ddPage));
    dedupeKeysList_ = new QListWidget(ddPage);
    ddLeft->addWidget(dedupeKeysList_, 1);

    auto* ddRight = new QVBoxLayout();
    auto* keepRow = new QHBoxLayout();
    keepFirstRadio_ = new QRadioButton(QStringLiteral("保留首条记录 (FIRST)"), ddPage);
    keepLastRadio_ = new QRadioButton(QStringLiteral("保留末条记录 (LAST)"), ddPage);
    keepFirstRadio_->setChecked(true);
    keepRow->addWidget(new QLabel(QStringLiteral("保留策略:"), ddPage));
    keepRow->addWidget(keepFirstRadio_);
    keepRow->addWidget(keepLastRadio_);
    keepRow->addStretch(1);
    ddRight->addLayout(keepRow);

    auto* ordHdr = new QHBoxLayout();
    ordHdr->addWidget(new QLabel(QStringLiteral("组内先后排序依据 (ORDER BY):"), ddPage));
    auto* addOrdBtn = new QPushButton(QStringLiteral("+ 添加"), ddPage);
    auto* rmOrdBtn = new QPushButton(QStringLiteral("移除"), ddPage);
    ordHdr->addStretch(1);
    ordHdr->addWidget(addOrdBtn);
    ordHdr->addWidget(rmOrdBtn);
    ddRight->addLayout(ordHdr);

    dedupeOrderTable_ = new QTableWidget(0, 3, ddPage);
    dedupeOrderTable_->setHorizontalHeaderLabels(
        {QStringLiteral("排序列"), QStringLiteral("方向"), QStringLiteral("NULL 位置")});
    dedupeOrderTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    dedupeOrderTable_->verticalHeader()->setVisible(false);
    ddRight->addWidget(dedupeOrderTable_, 1);

    ddLay->addLayout(ddLeft, 2);
    ddLay->addLayout(ddRight, 3);
    modeTabs_->addTab(ddPage, QStringLiteral("去重 (Deduplicate)"));

    // Tab 1: 查重 Find Duplicates
    auto* fdPage = new QWidget(modeTabs_);
    auto* fdLay = new QHBoxLayout(fdPage);
    auto* fdLeft = new QVBoxLayout();
    fdLeft->addWidget(new QLabel(QStringLiteral("查重判定键列:"), fdPage));
    dupKeysList_ = new QListWidget(fdPage);
    fdLeft->addWidget(dupKeysList_, 1);

    auto* fdForm = new QFormLayout();
    dupIsolateRadio_ = new QRadioButton(QStringLiteral("仅筛出重复记录（附加 _dup_count / _dup_group_id）"), fdPage);
    dupFlagRadio_ = new QRadioButton(QStringLiteral("保留全部行并附加 _is_duplicate 标记列"), fdPage);
    dupIsolateRadio_->setChecked(true);
    minDupSpin_ = new QSpinBox(fdPage);
    minDupSpin_->setRange(2, 1000000);
    minDupSpin_->setValue(2);
    fdForm->addRow(QStringLiteral("输出模式:"), dupIsolateRadio_);
    fdForm->addRow(QString(), dupFlagRadio_);
    fdForm->addRow(QStringLiteral("最小重复次数 (>=):"), minDupSpin_);

    fdLay->addLayout(fdLeft, 2);
    fdLay->addLayout(fdForm, 3);
    modeTabs_->addTab(fdPage, QStringLiteral("查重 (Find Duplicates)"));

    // Tab 2: 可复现抽样 Sample
    auto* spPage = new QWidget(modeTabs_);
    auto* spLay = new QHBoxLayout(spPage);
    auto* spForm = new QFormLayout();

    sampleMethodCombo_ = new QComboBox(spPage);
    sampleMethodCombo_->addItem(QStringLiteral("随机抽样 (Random / Reservoir)"),
                                static_cast<int>(SampleMethod::Random));
    sampleMethodCombo_->addItem(QStringLiteral("系统等距抽样 (Systematic)"),
                                static_cast<int>(SampleMethod::Systematic));
    sampleMethodCombo_->addItem(QStringLiteral("分层抽样 (Stratified)"),
                                static_cast<int>(SampleMethod::Stratified));

    sampleSizeModeCombo_ = new QComboBox(spPage);
    sampleSizeModeCombo_->addItem(QStringLiteral("固定行数 (Count)"),
                                  static_cast<int>(SampleSizeMode::Count));
    sampleSizeModeCombo_->addItem(QStringLiteral("百分比 (Percent %)"),
                                  static_cast<int>(SampleSizeMode::Percent));

    sampleValueSpin_ = new QDoubleSpinBox(spPage);
    sampleValueSpin_->setRange(0.01, 100000000.0);
    sampleValueSpin_->setDecimals(2);
    sampleValueSpin_->setValue(100.0);

    seedSpin_ = new QSpinBox(spPage);
    seedSpin_->setRange(0, 2000000000);
    seedSpin_->setValue(42);
    seedSpin_->setToolTip(QStringLiteral("固定随机种子，确保任何时间复跑都能抽到完全一致的样本行"));

    spForm->addRow(QStringLiteral("抽样方法:"), sampleMethodCombo_);
    spForm->addRow(QStringLiteral("抽样规模:"), sampleSizeModeCombo_);
    spForm->addRow(QStringLiteral("抽样数值:"), sampleValueSpin_);
    spForm->addRow(QStringLiteral("固定随机种子 (Seed):"), seedSpin_);

    auto* stratCol = new QVBoxLayout();
    stratCol->addWidget(new QLabel(QStringLiteral("分层依据列（仅分层抽样生效）:"), spPage));
    stratifyColsList_ = new QListWidget(spPage);
    stratCol->addWidget(stratifyColsList_, 1);

    spLay->addLayout(spForm, 3);
    spLay->addLayout(stratCol, 2);
    modeTabs_->addTab(spPage, QStringLiteral("可复现抽样 (Sample)"));

    mainLay->addWidget(modeTabs_, 1);
    mainLay->addWidget(makeDialogFooter(this));

    connect(addOrdBtn, &QPushButton::clicked, this, [this]() {
        SortSpec sp;
        if (!ctx_.inputColumns.empty()) sp.column = ctx_.inputColumns.front().name;
        addDedupeOrderRow(sp);
    });
    connect(rmOrdBtn, &QPushButton::clicked, this, [this]() {
        int r = dedupeOrderTable_->currentRow();
        if (r >= 0) dedupeOrderTable_->removeRow(r);
    });
    connect(sampleMethodCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        stratifyColsList_->setEnabled(
            static_cast<SampleMethod>(sampleMethodCombo_->currentData().toInt()) ==
            SampleMethod::Stratified);
    });

    if (existing && std::holds_alternative<DedupeSampleSpec>(existing->spec)) {
        setSpec(std::get<DedupeSampleSpec>(existing->spec));
    } else {
        setSpec(DedupeSampleSpec{});
    }
}

void DedupeSampleStepDialog::addDedupeOrderRow(const SortSpec& s) {
    addSortRowToTable(dedupeOrderTable_, ctx_.inputColumns, s);
}

void DedupeSampleStepDialog::setSpec(const DedupeSampleSpec& spec) {
    modeTabs_->setCurrentIndex(static_cast<int>(spec.mode));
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
}

PipelineStep DedupeSampleStepDialog::buildStep() const {
    DedupeSampleSpec spec;
    spec.mode = static_cast<DedupeSampleMode>(modeTabs_->currentIndex());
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
    step.label = studio::toStd(labelEdit_->text().trimmed());
    if (step.label.empty()) step.label = "去重查重与抽样";
    step.enabled = true;
    step.spec = std::move(spec);
    return step;
}

// ============================================================================
// (7) SortSliceStepDialog
// ============================================================================

SortSliceStepDialog::SortSliceStepDialog(const StepEditorContext& ctx,
                                         const PipelineStep* existing,
                                         QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 7 — 排序与切片 (LIMIT / Top-N / Bottom-N)"));
    resize(720, 480);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("排序与切片"), this);
    lblRow->addWidget(labelEdit_, 1);
    mainLay->addLayout(lblRow);

    auto* sortHdr = new QHBoxLayout();
    sortHdr->addWidget(new QLabel(QStringLiteral("多键排序规则 (ORDER BY):"), this));
    auto* addBtn = new QPushButton(QStringLiteral("+ 添加排序键"), this);
    studio::applyButtonVariant(addBtn, "primary");
    auto* rmBtn = new QPushButton(QStringLiteral("删除选中"), this);
    sortHdr->addStretch(1);
    sortHdr->addWidget(addBtn);
    sortHdr->addWidget(rmBtn);
    mainLay->addLayout(sortHdr);

    sortTable_ = new QTableWidget(0, 3, this);
    sortTable_->setHorizontalHeaderLabels(
        {QStringLiteral("排序列"), QStringLiteral("排序方向"), QStringLiteral("空值位置")});
    sortTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    sortTable_->verticalHeader()->setVisible(false);
    mainLay->addWidget(sortTable_, 1);

    auto* sliceGrp = new QGroupBox(QStringLiteral("行数切片配置"), this);
    auto* sgLay = new QVBoxLayout(sliceGrp);

    auto* radioRow = new QHBoxLayout();
    sliceNoneRadio_ = new QRadioButton(QStringLiteral("不切片（保留全部行）"), sliceGrp);
    sliceLimitRadio_ = new QRadioButton(QStringLiteral("分页切片 (LIMIT / OFFSET)"), sliceGrp);
    sliceTopNRadio_ = new QRadioButton(QStringLiteral("取最大 Top-N"), sliceGrp);
    sliceBottomNRadio_ = new QRadioButton(QStringLiteral("取最小 Bottom-N"), sliceGrp);
    sliceNoneRadio_->setChecked(true);
    radioRow->addWidget(sliceNoneRadio_);
    radioRow->addWidget(sliceLimitRadio_);
    radioRow->addWidget(sliceTopNRadio_);
    radioRow->addWidget(sliceBottomNRadio_);
    sgLay->addLayout(radioRow);

    auto* paramRow = new QHBoxLayout();
    limitSpin_ = new QSpinBox(sliceGrp);
    limitSpin_->setRange(1, 100000000);
    limitSpin_->setValue(100);
    offsetSpin_ = new QSpinBox(sliceGrp);
    offsetSpin_->setRange(0, 100000000);
    offsetSpin_->setValue(0);
    rankColCombo_ = makeColumnCombo(ctx_.inputColumns, {}, sliceGrp);
    paramRow->addWidget(new QLabel(QStringLiteral("保留行数 (N):"), sliceGrp));
    paramRow->addWidget(limitSpin_);
    paramRow->addWidget(new QLabel(QStringLiteral("起始偏移 (OFFSET):"), sliceGrp));
    paramRow->addWidget(offsetSpin_);
    paramRow->addWidget(new QLabel(QStringLiteral("Top/Bottom 基准列:"), sliceGrp));
    paramRow->addWidget(rankColCombo_, 1);
    sgLay->addLayout(paramRow);

    mainLay->addWidget(sliceGrp);
    mainLay->addWidget(makeDialogFooter(this));

    connect(addBtn, &QPushButton::clicked, this, [this]() {
        SortSpec sp;
        if (!ctx_.inputColumns.empty()) sp.column = ctx_.inputColumns.front().name;
        addSortKeyRow(sp);
    });
    connect(rmBtn, &QPushButton::clicked, this, [this]() {
        int r = sortTable_->currentRow();
        if (r >= 0) sortTable_->removeRow(r);
    });
    connect(sliceNoneRadio_, &QRadioButton::toggled, this, [this](bool) { updateSliceControls(); });
    connect(sliceLimitRadio_, &QRadioButton::toggled, this, [this](bool) { updateSliceControls(); });
    connect(sliceTopNRadio_, &QRadioButton::toggled, this, [this](bool) { updateSliceControls(); });
    connect(sliceBottomNRadio_, &QRadioButton::toggled, this,
            [this](bool) { updateSliceControls(); });

    if (existing && std::holds_alternative<SortSliceSpec>(existing->spec)) {
        setSpec(std::get<SortSliceSpec>(existing->spec));
    } else {
        SortSliceSpec def;
        if (!ctx_.inputColumns.empty()) {
            def.sort_keys.push_back(SortSpec{ctx_.inputColumns.front().name, false, false});
        }
        setSpec(def);
    }
}

void SortSliceStepDialog::addSortKeyRow(const SortSpec& s) {
    addSortRowToTable(sortTable_, ctx_.inputColumns, s);
}

void SortSliceStepDialog::setSpec(const SortSliceSpec& spec) {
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
    updateSliceControls();
}

void SortSliceStepDialog::updateSliceControls() {
    const bool isNone = sliceNoneRadio_->isChecked();
    const bool isLimit = sliceLimitRadio_->isChecked();
    const bool isTopBot = sliceTopNRadio_->isChecked() || sliceBottomNRadio_->isChecked();
    limitSpin_->setEnabled(!isNone);
    offsetSpin_->setEnabled(isLimit);
    rankColCombo_->setEnabled(isTopBot);
}

PipelineStep SortSliceStepDialog::buildStep() const {
    SortSliceSpec spec;
    spec.sort_keys = readSortRowsFromTable(sortTable_);
    if (sliceLimitRadio_->isChecked()) spec.slice_mode = SliceMode::LimitOffset;
    else if (sliceTopNRadio_->isChecked()) spec.slice_mode = SliceMode::TopN;
    else if (sliceBottomNRadio_->isChecked()) spec.slice_mode = SliceMode::BottomN;
    else spec.slice_mode = SliceMode::None;
    spec.limit = limitSpin_->value();
    spec.offset = offsetSpin_->value();
    spec.rank_column = studio::toStd(rankColCombo_->currentText().trimmed());

    PipelineStep step;
    step.id = stepId_;
    step.kind = StepKind::SortSlice;
    step.label = studio::toStd(labelEdit_->text().trimmed());
    if (step.label.empty()) step.label = "排序与切片";
    step.enabled = true;
    step.spec = std::move(spec);
    return step;
}

// ============================================================================
// (8) RawSqlStepDialog
// ============================================================================

RawSqlStepDialog::RawSqlStepDialog(const StepEditorContext& ctx,
                                   const PipelineStep* existing,
                                   QWidget* parent)
    : QDialog(parent), ctx_(ctx) {
    stepId_ = existing ? existing->id : generate_id("stp");
    setWindowTitle(QStringLiteral("步骤 8 — 内联原生 SQL 节点"));
    resize(760, 480);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* lblRow = new QHBoxLayout();
    lblRow->addWidget(new QLabel(QStringLiteral("步骤名称:"), this));
    labelEdit_ = new QLineEdit(
        existing ? studio::toQ(existing->label) : QStringLiteral("原生 SQL 节点"), this);
    auto* fmtBtn = new QPushButton(QStringLiteral("格式化 SQL"), this);
    studio::applyButtonVariant(fmtBtn, "ghost");
    lblRow->addWidget(labelEdit_, 1);
    lblRow->addWidget(fmtBtn);
    mainLay->addLayout(lblRow);

    const auto& p = ThemeManager::instance().palette();
    auto* banner = new QLabel(
        QStringLiteral("提示：在 SQL 中使用 _prev 代表上一步流水线的输出表（例如 SELECT * FROM _prev WHERE ...），也可自由 JOIN 目录中任意表或视图。"),
        this);
    banner->setWordWrap(true);
    banner->setStyleSheet(
        QStringLiteral("background:%1; color:%2; border:1px solid %3; border-radius:6px; padding:8px;")
            .arg(p.accent_subtle.name(), p.accent.name(), p.accent.name()));
    mainLay->addWidget(banner);

    // 可点击列名芯片条
    if (!ctx_.inputColumns.empty()) {
        auto* chipScroll = new QScrollArea(this);
        chipScroll->setWidgetResizable(true);
        chipScroll->setMaximumHeight(44);
        chipScroll->setFrameShape(QFrame::NoFrame);
        auto* host = new QWidget(chipScroll);
        auto* row = new QHBoxLayout(host);
        row->setContentsMargins(0, 2, 0, 2);
        row->setSpacing(4);
        for (const auto& c : ctx_.inputColumns) {
            auto* chip = new QPushButton(studio::toQ(c.name), host);
            chip->setProperty("chip", true);
            connect(chip, &QPushButton::clicked, this, [this, cn = c.name]() {
                sqlEdit_->insertPlainText(studio::toQ(quote_ident(cn)));
            });
            row->addWidget(chip);
        }
        row->addStretch(1);
        chipScroll->setWidget(host);
        mainLay->addWidget(chipScroll);
    }

    sqlEdit_ = new QPlainTextEdit(this);
    sqlEdit_->setFont(ThemeManager::instance().monoFont(13));
    highlighter_ = new DuckDbSqlHighlighter(sqlEdit_->document());
    mainLay->addWidget(sqlEdit_, 1);
    mainLay->addWidget(makeDialogFooter(this));

    connect(fmtBtn, &QPushButton::clicked, this, [this]() {
        if (ctx_.compiler) {
            sqlEdit_->setPlainText(
                studio::toQ(ctx_.compiler->format_sql(studio::toStd(sqlEdit_->toPlainText()))));
        }
    });

    if (existing && std::holds_alternative<RawSqlSpec>(existing->spec)) {
        setSpec(std::get<RawSqlSpec>(existing->spec));
    } else {
        setSpec(RawSqlSpec{"SELECT *\nFROM _prev"});
    }
}

void RawSqlStepDialog::setSpec(const RawSqlSpec& spec) {
    sqlEdit_->setPlainText(studio::toQ(spec.sql));
}

PipelineStep RawSqlStepDialog::buildStep() const {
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

// ============================================================================
// editStepDialog 统一调度入口
// ============================================================================

std::optional<PipelineStep> editStepDialog(StepKind kind,
                                           const PipelineStep* existing,
                                           const StepEditorContext& ctx,
                                           QWidget* parent) {
    switch (kind) {
        case StepKind::ColumnOps: {
            ColumnOpsStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::Filter: {
            FilterStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::ComputeWindow: {
            ComputeWindowStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::AggregatePivot: {
            AggregatePivotStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::JoinSetOp: {
            JoinSetOpStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::DedupeSample: {
            DedupeSampleStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::SortSlice: {
            SortSliceStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
        case StepKind::RawSql: {
            RawSqlStepDialog dlg(ctx, existing, parent);
            return dlg.exec() == QDialog::Accepted ? std::make_optional(dlg.buildStep())
                                                   : std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace aurry::ui
