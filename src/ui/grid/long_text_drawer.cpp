#include "ui/grid/long_text_drawer.hpp"

#include "core/json.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

namespace aurry::ui {

LongTextDrawer::LongTextDrawer(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(320);
    setMaximumWidth(460);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 顶部标题栏
    auto* headerFrame = new QFrame(this);
    headerFrame->setObjectName(QStringLiteral("longTextHeader"));
    auto* headerLayout = new QHBoxLayout(headerFrame);
    headerLayout->setContentsMargins(12, 10, 8, 10);
    headerLayout->setSpacing(8);

    auto* titleCol = new QVBoxLayout();
    titleCol->setContentsMargins(0, 0, 0, 0);
    titleCol->setSpacing(2);

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);

    title_label_ = new QLabel(QStringLiteral("长文本查看器"), headerFrame);
    title_label_->setFont(ThemeManager::instance().uiFont(13, true));
    titleRow->addWidget(title_label_);

    json_badge_ = new QLabel(QStringLiteral("JSON"), headerFrame);
    json_badge_->setObjectName(QStringLiteral("jsonValidBadge"));
    json_badge_->setFont(ThemeManager::instance().monoFont(10.0, true));
    json_badge_->hide();
    titleRow->addWidget(json_badge_);
    titleRow->addStretch(1);

    titleCol->addLayout(titleRow);

    meta_label_ = new QLabel(QStringLiteral("字符数 0 · 0 字节"), headerFrame);
    meta_label_->setProperty("muted", true);
    meta_label_->setFont(ThemeManager::instance().uiFont(11));
    titleCol->addWidget(meta_label_);

    headerLayout->addLayout(titleCol, 1);

    auto* closeBtn = new QPushButton(headerFrame);
    closeBtn->setProperty("variant", QStringLiteral("ghost"));
    closeBtn->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_secondary, 14));
    closeBtn->setIconSize(QSize(14, 14));
    closeBtn->setFixedSize(26, 26);
    closeBtn->setToolTip(QStringLiteral("关闭长文本查看器"));
    connect(closeBtn, &QPushButton::clicked, this, &LongTextDrawer::closeRequested);
    headerLayout->addWidget(closeBtn, 0, Qt::AlignTop);

    rootLayout->addWidget(headerFrame);

    // 操作栏
    auto* toolRow = new QHBoxLayout();
    toolRow->setContentsMargins(10, 8, 10, 6);
    toolRow->setSpacing(6);

    pretty_btn_ = new QPushButton(QStringLiteral("格式化 JSON"), this);
    pretty_btn_->setCheckable(true);
    pretty_btn_->setEnabled(false);
    connect(pretty_btn_, &QPushButton::toggled, this, [this](bool checked) {
        pretty_json_active_ = checked && is_valid_json_;
        updateDisplayedText();
    });
    toolRow->addWidget(pretty_btn_);

    wrap_btn_ = new QPushButton(QStringLiteral("自动换行"), this);
    wrap_btn_->setCheckable(true);
    wrap_btn_->setChecked(true);
    connect(wrap_btn_, &QPushButton::toggled, this, [this](bool checked) {
        editor_->setLineWrapMode(checked ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    });
    toolRow->addWidget(wrap_btn_);

    toolRow->addStretch(1);

    copy_btn_ = new QPushButton(QStringLiteral("复制全部"), this);
    copy_btn_->setProperty("variant", QStringLiteral("primary"));
    connect(copy_btn_, &QPushButton::clicked, this, [this]() {
        if (auto* cb = QApplication::clipboard()) {
            cb->setText(displayedText());
        }
        copy_btn_->setText(QStringLiteral("已复制 ✓"));
        QTimer::singleShot(1200, this, [this]() {
            if (copy_btn_) copy_btn_->setText(QStringLiteral("复制全部"));
        });
    });
    toolRow->addWidget(copy_btn_);

    rootLayout->addLayout(toolRow);

    // 文本内查找栏
    auto* searchRow = new QHBoxLayout();
    searchRow->setContentsMargins(10, 0, 10, 8);
    searchRow->setSpacing(4);

    search_edit_ = new QLineEdit(this);
    search_edit_->setPlaceholderText(QStringLiteral("在文本中查找…"));
    search_edit_->setClearButtonEnabled(true);
    connect(search_edit_, &QLineEdit::textChanged, this, [this]() { updateSearchHighlights(); });
    connect(search_edit_, &QLineEdit::returnPressed, this, [this]() { navigateMatch(1); });
    searchRow->addWidget(search_edit_, 1);

    match_label_ = new QLabel(QStringLiteral("0/0"), this);
    match_label_->setFont(ThemeManager::instance().monoFont(11.0));
    match_label_->setProperty("muted", true);
    match_label_->setMinimumWidth(40);
    match_label_->setAlignment(Qt::AlignCenter);
    searchRow->addWidget(match_label_);

    auto* prevBtn = new QPushButton(this);
    prevBtn->setProperty("variant", QStringLiteral("ghost"));
    prevBtn->setIcon(renderIcon(IconId::ChevronUp, ThemeManager::instance().palette().text_secondary, 14));
    prevBtn->setIconSize(QSize(14, 14));
    prevBtn->setFixedSize(26, 26);
    prevBtn->setToolTip(QStringLiteral("上一个匹配"));
    connect(prevBtn, &QPushButton::clicked, this, [this]() { navigateMatch(-1); });
    searchRow->addWidget(prevBtn);

    auto* nextBtn = new QPushButton(this);
    nextBtn->setProperty("variant", QStringLiteral("ghost"));
    nextBtn->setIcon(renderIcon(IconId::ChevronDown, ThemeManager::instance().palette().text_secondary, 14));
    nextBtn->setIconSize(QSize(14, 14));
    nextBtn->setFixedSize(26, 26);
    nextBtn->setToolTip(QStringLiteral("下一个匹配"));
    connect(nextBtn, &QPushButton::clicked, this, [this]() { navigateMatch(1); });
    searchRow->addWidget(nextBtn);

    rootLayout->addLayout(searchRow);

    // 只读等宽文本域
    editor_ = new QPlainTextEdit(this);
    editor_->setReadOnly(true);
    editor_->setFont(ThemeManager::instance().monoFont(12.5));
    editor_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    editor_->setFrameShape(QFrame::NoFrame);
    rootLayout->addWidget(editor_, 1);

    applyThemeStyles();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyThemeStyles();
        updateSearchHighlights();
    });
}

void LongTextDrawer::applyThemeStyles() {
    const auto& p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral(
                      "LongTextDrawer { background-color: %1; border-left: 1px solid %2; }"
                      "#longTextHeader { background-color: %3; border-bottom: 1px solid %2; }"
                      "#jsonValidBadge { background-color: %4; color: %5; border-radius: 4px; "
                      "padding: 1px 6px; }")
                      .arg(p.bg_canvas.name(), p.border_hairline.name(), p.bg_surface.name(),
                           p.semantic_added_bg.name(), p.semantic_added.name()));
}

void LongTextDrawer::setCellContent(const QString& columnName, int rowIndex,
                                    const QString& rawText, bool isNull) {
    is_null_ = isNull;
    raw_text_ = isNull ? QString() : rawText;
    pretty_json_text_.clear();
    is_valid_json_ = false;
    pretty_json_active_ = false;

    title_label_->setText(
        QStringLiteral("%1 · 第 %2 行").arg(columnName).arg(rowIndex + 1));

    if (isNull) {
        meta_label_->setText(QStringLiteral("NULL（空值）"));
        json_badge_->hide();
        pretty_btn_->setEnabled(false);
        pretty_btn_->setChecked(false);
        updateDisplayedText();
        return;
    }

    const QByteArray utf8 = raw_text_.toUtf8();
    meta_label_->setText(
        QStringLiteral("字符数 %1 · %2 字节").arg(raw_text_.size()).arg(utf8.size()));

    // 自动检测合法 JSON 对象或数组并格式化
    const QString trimmed = raw_text_.trimmed();
    if ((trimmed.startsWith(QLatin1Char('{')) && trimmed.endsWith(QLatin1Char('}'))) ||
        (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']')))) {
        const std::string stdStr = trimmed.toStdString();
        auto parsed = aurry::Json::parse(stdStr);
        if (parsed.has_value() && (parsed->is_object() || parsed->is_array())) {
            is_valid_json_ = true;
            pretty_json_text_ = QString::fromStdString(parsed->dump(2));
            pretty_json_active_ = true;
        }
    }

    json_badge_->setVisible(is_valid_json_);
    pretty_btn_->setEnabled(is_valid_json_);
    {
        const QSignalBlocker blocker(pretty_btn_);
        pretty_btn_->setChecked(pretty_json_active_);
    }

    updateDisplayedText();
}

QString LongTextDrawer::displayedText() const {
    if (is_null_) return QStringLiteral("NULL");
    return (pretty_json_active_ && is_valid_json_) ? pretty_json_text_ : raw_text_;
}

void LongTextDrawer::updateDisplayedText() {
    editor_->setPlainText(displayedText());
    updateSearchHighlights();
}

void LongTextDrawer::updateSearchHighlights() {
    match_positions_.clear();
    current_match_idx_ = -1;

    const QString needle = search_edit_->text();
    const QString hay = editor_->toPlainText();
    if (needle.isEmpty() || hay.isEmpty()) {
        editor_->setExtraSelections({});
        match_label_->setText(QStringLiteral("0/0"));
        return;
    }

    int pos = 0;
    while (pos < hay.size()) {
        const int found = hay.indexOf(needle, pos, Qt::CaseInsensitive);
        if (found < 0) break;
        match_positions_.push_back(found);
        pos = found + std::max<int>(1, static_cast<int>(needle.size()));
        if (match_positions_.size() >= 2000) break;
    }

    if (match_positions_.empty()) {
        editor_->setExtraSelections({});
        match_label_->setText(QStringLiteral("0/0"));
        return;
    }

    current_match_idx_ = 0;
    navigateMatch(0);
}

void LongTextDrawer::navigateMatch(int delta) {
    if (match_positions_.empty()) {
        match_label_->setText(QStringLiteral("0/0"));
        return;
    }
    const int n = static_cast<int>(match_positions_.size());
    current_match_idx_ = ((current_match_idx_ + delta) % n + n) % n;

    const auto& tm = ThemeManager::instance();
    const bool isDark = (tm.mode() == ThemeMode::Dark);
    const QColor normalBg = isDark ? QColor(202, 138, 4, 95) : QColor(254, 240, 138, 180);
    const QColor activeBg = isDark ? QColor(245, 158, 11, 180) : QColor(251, 191, 36, 220);

    const int needleLen = static_cast<int>(search_edit_->text().size());
    QList<QTextEdit::ExtraSelection> extras;
    extras.reserve(n);

    for (int i = 0; i < n; ++i) {
        QTextEdit::ExtraSelection sel;
        QTextCursor cur(editor_->document());
        cur.setPosition(match_positions_[static_cast<size_t>(i)]);
        cur.setPosition(match_positions_[static_cast<size_t>(i)] + needleLen,
                        QTextCursor::KeepAnchor);
        sel.cursor = cur;
        sel.format.setBackground(i == current_match_idx_ ? activeBg : normalBg);
        extras.push_back(sel);
    }
    editor_->setExtraSelections(extras);

    QTextCursor activeCur(editor_->document());
    activeCur.setPosition(match_positions_[static_cast<size_t>(current_match_idx_)]);
    activeCur.setPosition(match_positions_[static_cast<size_t>(current_match_idx_)] + needleLen,
                          QTextCursor::KeepAnchor);
    editor_->setTextCursor(activeCur);
    editor_->centerCursor();

    match_label_->setText(QStringLiteral("%1/%2").arg(current_match_idx_ + 1).arg(n));
}

} // namespace aurry::ui
