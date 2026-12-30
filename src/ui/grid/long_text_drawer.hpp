#pragma once

#include <QString>
#include <QWidget>

#include <cstdint>
#include <vector>

class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;

namespace aurry::ui {

// 长文本 / JSON 侧边查看器（自动检测并格式化 JSON、字符/字节统计、文本内查找高亮、一键复制）
class LongTextDrawer : public QWidget {
    Q_OBJECT

public:
    explicit LongTextDrawer(QWidget* parent = nullptr);

    void setCellContent(const QString& columnName, int64_t rowIndex,
                        const QString& rawText, bool isNull = false);

    void setShowLeftBorder(bool show);
    [[nodiscard]] bool showLeftBorder() const noexcept { return show_left_border_; }
    void setCompactHeaderHeight(int heightPx);
    [[nodiscard]] int compactHeaderHeight() const noexcept { return compact_header_height_; }

    [[nodiscard]] bool isPrettyJsonActive() const noexcept { return pretty_json_active_; }
    [[nodiscard]] QString displayedText() const;

signals:
    void closeRequested();

private:
    void updateDisplayedText();
    void updateSearchHighlights();
    void navigateMatch(int delta);
    void applyThemeStyles();

    QString raw_text_;
    QString pretty_json_text_;
    bool is_valid_json_ = false;
    bool pretty_json_active_ = false;
    bool is_null_ = false;
    bool show_left_border_ = true;
    int compact_header_height_ = 0;

    QFrame* header_frame_ = nullptr;
    QHBoxLayout* header_layout_ = nullptr;
    QVBoxLayout* title_col_ = nullptr;
    QWidget* sub_meta_bar_ = nullptr;
    QHBoxLayout* sub_meta_layout_ = nullptr;
    QPushButton* close_btn_ = nullptr;

    QLabel* title_label_ = nullptr;
    QLabel* meta_label_ = nullptr;
    QLabel* json_badge_ = nullptr;
    QPushButton* pretty_btn_ = nullptr;
    QPushButton* wrap_btn_ = nullptr;
    QPushButton* copy_btn_ = nullptr;

    QLineEdit* search_edit_ = nullptr;
    QLabel* match_label_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;

    std::vector<int> match_positions_;
    int current_match_idx_ = -1;
};

} // namespace aurry::ui
