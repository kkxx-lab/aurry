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

#include <algorithm>

namespace aurry::ui {

LongTextDrawer::LongTextDrawer(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(280);
    setMaximumWidth(460);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    header_frame_ = new QFrame(this);
    header_frame_->setObjectName(QStringLiteral("longTextHeader"));
    header_layout_ = new QHBoxLayout(header_frame_);
    header_layout_->setContentsMargins(12, 10, 8, 10);
    header_layout_->setSpacing(8);

    title_col_ = new QVBoxLayout();
    title_col_->setContentsMargins(0, 0, 0, 0);
    title_col_->setSpacing(2);

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);

    title_label_ = new QLabel(QStringLiteral("长文本查看器"), header_frame_);
    title_label_->setFont(ThemeManager::instance().uiFont(14, QFont::DemiBold));
    title_label_->setMinimumWidth(0);
    titleRow->addWidget(title_label_);

    json_badge_ = new QLabel(QStringLiteral("JSON"), header_frame_);
    json_badge_->setObjectName(QStringLiteral("jsonValidBadge"));
    json_badge_->setFont(ThemeManager::instance().monoFont(11.0, true));
    json_badge_->hide();
    titleRow->addWidget(json_badge_);
    titleRow->addStretch(1);

    title_col_->addLayout(titleRow);

    meta_label_ = new QLabel(QStringLiteral("字符数 0 · 0 字节"), header_frame_);
    meta_label_->setProperty("muted", true);
    meta_label_->setFont(ThemeManager::instance().captionFont(12, false));
    title_col_->addWidget(meta_label_);

    header_layout_->addLayout(title_col_, 1);

    close_btn_ = new QPushButton(header_frame_);
    close_btn_->setObjectName(QStringLiteral("longTextCloseBtn"));
    close_btn_->setProperty("variant", QStringLiteral("ghost"));
    close_btn_->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_secondary, 13));
    close_btn_->setIconSize(QSize(13, 13));
    close_btn_->setFixedSize(24, 24);
    close_btn_->setToolTip(QStringLiteral("关闭长文本查看器"));
    connect(close_btn_, &QPushButton::clicked, this, &LongTextDrawer::closeRequested);
    header_layout_->addWidget(close_btn_, 0, Qt::AlignTop);

    rootLayout->addWidget(header_frame_);

    // Compact header mode moves meta_label_ cleanly here so a 40px Datum-H1 header never clips
    sub_meta_bar_ = new QWidget(this);
    sub_meta_bar_->setObjectName(QStringLiteral("longTextSubMetaBar"));
    sub_meta_layout_ = new QHBoxLayout(sub_meta_bar_);
    sub_meta_layout_->setContentsMargins(12, 6, 12, 0);
    sub_meta_layout_->setSpacing(4);
    sub_meta_bar_->hide();
    rootLayout->addWidget(sub_meta_bar_);

    auto* toolRow = new QHBoxLayout();
    toolRow->setContentsMargins(10, 8, 10, 6);
    toolRow->setSpacing(6);

    pretty_btn_ = new QPushButton(QStringLiteral("格式化 JSON"), this);
    pretty_btn_->setProperty("variant", QStringLiteral("outline"));
    pretty_btn_->setCheckable(true);
    pretty_btn_->setEnabled(false);
    connect(pretty_btn_, &QPushButton::toggled, this, [this](bool checked) {
        pretty_json_active_ = checked && is_valid_json_;
        updateDisplayedText();
    });
    toolRow->addWidget(pretty_btn_);

    wrap_btn_ = new QPushButton(QStringLiteral("自动换行"), this);
    wrap_btn_->setProperty("variant", QStringLiteral("outline"));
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
        const auto& p = ThemeManager::instance().palette();
        copy_btn_->setText(QStringLiteral("✓ 已复制"));
        copy_btn_->setStyleSheet(
            QStringLiteral("QPushButton { background-color: %1; color: %2; border: 1px solid %2; }")
                .arg(p.semantic_added_bg.name(), p.semantic_added.name()));
        QTimer::singleShot(1200, this, [this]() {
            if (copy_btn_) {
                copy_btn_->setText(QStringLiteral("复制全部"));
                copy_btn_->setStyleSheet({});
            }
        });
    });
    toolRow->addWidget(copy_btn_);

    rootLayout->addLayout(toolRow);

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
    match_label_->setFont(ThemeManager::instance().monoFont(12.0));
    match_label_->setProperty("muted", true);
    match_label_->setMinimumWidth(40);
    match_label_->setAlignment(Qt::AlignCenter);
    searchRow->addWidget(match_label_);

    auto* prevBtn = new QPushButton(this);
    prevBtn->setObjectName(QStringLiteral("longTextPrevBtn"));
    prevBtn->setProperty("variant", QStringLiteral("ghost"));
    prevBtn->setIcon(renderIcon(IconId::ChevronUp, ThemeManager::instance().palette().text_secondary, 13));
    prevBtn->setIconSize(QSize(13, 13));
    prevBtn->setFixedSize(26, 26);
    prevBtn->setToolTip(QStringLiteral("上一个匹配"));
    connect(prevBtn, &QPushButton::clicked, this, [this]() { navigateMatch(-1); });
    searchRow->addWidget(prevBtn);

    auto* nextBtn = new QPushButton(this);
    nextBtn->setObjectName(QStringLiteral("longTextNextBtn"));
    nextBtn->setProperty("variant", QStringLiteral("ghost"));
    nextBtn->setIcon(renderIcon(IconId::ChevronDown, ThemeManager::instance().palette().text_secondary, 13));
    nextBtn->setIconSize(QSize(13, 13));
    nextBtn->setFixedSize(26, 26);
    nextBtn->setToolTip(QStringLiteral("下一个匹配"));
    connect(nextBtn, &QPushButton::clicked, this, [this]() { navigateMatch(1); });
    searchRow->addWidget(nextBtn);

    rootLayout->addLayout(searchRow);

    editor_ = new QPlainTextEdit(this);
    editor_->setReadOnly(true);
    editor_->setFont(ThemeManager::instance().uiFont(14, QFont::Normal));
    editor_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    editor_->setFrameShape(QFrame::NoFrame);
    rootLayout->addWidget(editor_, 1);

    applyThemeStyles();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyThemeStyles();
        updateSearchHighlights();
    });
}

void LongTextDrawer::setShowLeftBorder(bool show) {
    if (show_left_border_ == show) return;
    show_left_border_ = show;
    setMaximumWidth(show_left_border_ ? 460 : QWIDGETSIZE_MAX);
    applyThemeStyles();
}

void LongTextDrawer::setCompactHeaderHeight(int heightPx) {
    const int normalized = std::max(0, heightPx);
    if (compact_header_height_ == normalized) return;
    compact_header_height_ = normalized;
    if (!header_frame_) return;

    const bool singleLine = (compact_header_height_ > 0 && compact_header_height_ <= 46);
    if (singleLine) {
        if (title_col_ && meta_label_ && sub_meta_layout_ && sub_meta_bar_) {
            title_col_->removeWidget(meta_label_);
            meta_label_->setParent(sub_meta_bar_);
            sub_meta_layout_->addWidget(meta_label_, 1);
            meta_label_->show();
            sub_meta_bar_->show();
        }
        if (header_layout_) {
            header_layout_->setContentsMargins(12, 0, 8, 0);
            if (close_btn_) header_layout_->setAlignment(close_btn_, Qt::AlignVCenter);
        }
    } else {
        if (title_col_ && meta_label_ && sub_meta_layout_ && sub_meta_bar_) {
            sub_meta_layout_->removeWidget(meta_label_);
            meta_label_->setParent(header_frame_);
            title_col_->addWidget(meta_label_);
            meta_label_->show();
            sub_meta_bar_->hide();
        }
        if (header_layout_) {
            const int vPad = (compact_header_height_ > 0) ? 8 : 10;
            header_layout_->setContentsMargins(12, vPad, 8, vPad);
            if (close_btn_) header_layout_->setAlignment(close_btn_, Qt::AlignTop);
        }
    }

    if (compact_header_height_ > 0) {
        header_frame_->setFixedHeight(compact_header_height_);
    } else {
        header_frame_->setMinimumHeight(0);
        header_frame_->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    header_frame_->updateGeometry();
}

void LongTextDrawer::applyThemeStyles() {
    const auto& p = ThemeManager::instance().palette();
    const QString leftBorderRule =
        show_left_border_
            ? QStringLiteral("border-left: 1px solid %1;").arg(p.border_hairline.name())
            : QStringLiteral("border-left: none;");
    setStyleSheet(QStringLiteral(
                      "LongTextDrawer { background-color: %1; %5 }"
                      "#longTextHeader { background-color: %1; border-bottom: 1px solid %2; }"
                      "#longTextSubMetaBar { background-color: %1; }"
                      "#jsonValidBadge { background-color: %3; color: %4; border-radius: 5px; "
                      "padding: 1px 6px; }")
                      .arg(p.bg_chrome.name(), p.border_hairline.name(),
                           p.semantic_added_bg.name(), p.semantic_added.name(), leftBorderRule));
    if (auto* b = findChild<QPushButton*>(QStringLiteral("longTextCloseBtn"))) {
        b->setIcon(renderIcon(IconId::Close, p.text_secondary, 13));
    }
    if (auto* b = findChild<QPushButton*>(QStringLiteral("longTextPrevBtn"))) {
        b->setIcon(renderIcon(IconId::ChevronUp, p.text_secondary, 13));
    }
    if (auto* b = findChild<QPushButton*>(QStringLiteral("longTextNextBtn"))) {
        b->setIcon(renderIcon(IconId::ChevronDown, p.text_secondary, 13));
    }
}

void LongTextDrawer::setCellContent(const QString& columnName, int64_t rowIndex,
                                    const QString& rawText, bool isNull) {
    is_null_ = isNull;
    raw_text_ = isNull ? QString() : rawText;
    pretty_json_text_.clear();
    is_valid_json_ = false;
    pretty_json_active_ = false;

    title_label_->setText(
        QStringLiteral("%1 · 第 %2 行").arg(columnName).arg(static_cast<qlonglong>(rowIndex + 1)));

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
    const auto& tm = ThemeManager::instance();
    editor_->setFont((is_valid_json_ && pretty_json_active_) ? tm.codeFont(13)
                                                             : tm.uiFont(14, QFont::Normal));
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
    const auto& pal = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);
    QColor normalBg = pal.semantic_changed;
    normalBg.setAlpha(isDark ? 72 : 52);
    QColor activeBg = pal.semantic_changed;
    activeBg.setAlpha(isDark ? 148 : 112);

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
