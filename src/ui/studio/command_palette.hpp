#pragma once

#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QHideEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QPaintEvent;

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

// 全局 Cmd/Ctrl+K 非模态内联下拉命令面板（锚定于右上角 cmdPalettePill 正下方，零幕布、零弹窗）
class CommandPalette : public QWidget {
    Q_OBJECT

public:
    explicit CommandPalette(QWidget* parent = nullptr);
    ~CommandPalette() override;

    void setCommands(std::vector<PaletteCommand> commands);
    void openPalette();
    void openAnchoredTo(QWidget* anchor, QWidget* hostWindow = nullptr);
    void closePalette();
    void repositionToAnchor();
    [[nodiscard]] bool isOpen() const noexcept { return isVisible(); }

    // v4 分类作用域筛选（"" 或 "全部" 表示全部分类）
    void setScopeFilter(const QString& scope);
    [[nodiscard]] QString activeScopeFilter() const;

    // 便于单元测试与键盘自动化
    void setFilterText(const QString& text);
    [[nodiscard]] int filteredCount() const;
    [[nodiscard]] QStringList filteredCommandIds() const;
    bool triggerIndex(int row);

signals:
    void dismissed();
    void commandTriggered(const QString& commandId);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void rebuildList(const QString& query);
    void moveSelection(int delta);
    void cycleScope(int delta);
    void installDismissFilters();
    void removeDismissFilters();
    void applyTheme();

    std::vector<PaletteCommand> commands_;
    std::vector<size_t> filteredIndices_;
    QString activeScope_;

    QPointer<QWidget> anchor_;
    QPointer<QWidget> hostWindow_;
    QPointer<QWidget> previousFocus_;
    bool filtersInstalled_ = false;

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
