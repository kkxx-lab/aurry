#pragma once

#include <QString>
#include <QWidget>

#include <vector>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace aurry::ui {

// 长文本 / JSON 侧边查看器（自动检测并格式化 JSON、字符/字节统计、文本内查找高亮、一键复制）
class LongTextDrawer : public QWidget {
    Q_OBJECT

public:
    explicit LongTextDrawer(QWidget* parent = nullptr);

    void setCellContent(const QString& columnName, int rowIndex,
                        const QString& rawText, bool isNull = false);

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
