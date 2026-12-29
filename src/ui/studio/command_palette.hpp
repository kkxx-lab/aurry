#pragma once

#include "ui/theme/aurry_icons.hpp"

#include <QDialog>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;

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

// 全局 Cmd/Ctrl+K Raycast / Linear 级浮层模糊命令面板
class CommandPalette : public QDialog {
    Q_OBJECT

public:
    explicit CommandPalette(QWidget* parent = nullptr);

    void setCommands(std::vector<PaletteCommand> commands);
    void openPalette();
    void positionOverParent();

    // 便于单元测试与键盘自动化
    void setFilterText(const QString& text);
    [[nodiscard]] int filteredCount() const;
    [[nodiscard]] QStringList filteredCommandIds() const;
    bool triggerIndex(int row);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuildList(const QString& query);
    void applyTheme();

    std::vector<PaletteCommand> commands_;
    std::vector<size_t> filteredIndices_;

    QLabel* searchIcon_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QListWidget* listWidget_ = nullptr;
    QLabel* hintLabel_ = nullptr;
};

} // namespace aurry::ui
