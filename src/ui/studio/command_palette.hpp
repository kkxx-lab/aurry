#pragma once

#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"

#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;
class QPaintEvent;
class QWidget;

namespace aurry::ui {

struct PaletteCommand {
    QString id;
    QString category;
    QString title;
    QString subtitle;
    QString shortcutHint;
    QString keywords;
    std::function<void()> action;
    std::optional<IconId> icon;
};

// 全局 Cmd/Ctrl+K 瞬态命令浮层（Tier 4 Spotlight · AurryDialogSheet 点击幕布关闭 + 视口钳位 + 焦点恢复）
class CommandPalette : public AurryDialogSheet {
    Q_OBJECT

public:
    explicit CommandPalette(QWidget* parent = nullptr);
    ~CommandPalette() override;

    void setCommands(std::vector<PaletteCommand> commands);
    void openPalette();

    // v4 分类作用域筛选（"" 或 "全部" 表示全部分类）
    void setScopeFilter(const QString& scope);
    [[nodiscard]] QString activeScopeFilter() const;

    // 便于单元测试与键盘自动化
    void setFilterText(const QString& text);
    [[nodiscard]] int filteredCount() const;
    [[nodiscard]] QStringList filteredCommandIds() const;
    bool triggerIndex(int row);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void rebuildList(const QString& query);
    void moveSelection(int delta);
    void cycleScope(int delta);
    void applyTheme();

    std::vector<PaletteCommand> commands_;
    std::vector<size_t> filteredIndices_;
    QString activeScope_;

    QWidget* searchBar_ = nullptr;
    QLabel* searchIcon_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QLabel* escKbd_ = nullptr;
    QWidget* scopeWrap_ = nullptr;
    AurryTabBar* scopeBar_ = nullptr;
    QListWidget* listWidget_ = nullptr;
    QWidget* footer_ = nullptr;
    QLabel* countLabel_ = nullptr;
    QLabel* hintLabel_ = nullptr;
};

} // namespace aurry::ui
