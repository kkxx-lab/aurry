#include "ui/grid/data_grid_view.hpp"

#include "core/sql_utils.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/grid/long_text_drawer.hpp"
#include "ui/grid/profile_header_view.hpp"
#include "ui/grid/virtual_table_model.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFrame>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <thread>
#include <unordered_set>
#include <xlocale.h>

namespace aurry::ui {

namespace {

constexpr int kRowHeight = 28;
constexpr int kMaxSelectionStatCells = 50000;

std::optional<double> parseNumericCell(const CellValue& cell, const ColumnSchema& schema) {
    if (cell.is_null) return std::nullopt;
    if (cell.numeric_hint.has_value()) {
        const double v = *cell.numeric_hint;
        return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
    }
    if (!is_numeric_category(schema.category) || schema.is_code_like) {
        return std::nullopt;
    }
    if (cell.text.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    const double v = strtod_l(cell.text.c_str(), &endPtr, cLoc);
    if (endPtr == cell.text.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QStringList parseClipboardList(const QString& text) {
    QStringList out;
    if (text.isEmpty()) return out;
    static const QRegularExpression kSplitRe(QStringLiteral(R"([\r\n\t,;，；]+)"));
    const QStringList parts = text.split(kSplitRe, Qt::SkipEmptyParts);
    std::unordered_set<std::string> seen;
    seen.reserve(static_cast<size_t>(parts.size()));
    for (const QString& raw : parts) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) continue;
        const std::string key = trimmed.toStdString();
        if (seen.insert(key).second) {
            out.push_back(trimmed);
        }
    }
    return out;
}

QString truncateForMenu(const QString& s, int maxLen = 28) {
    QString clean = s;
    clean.replace(QLatin1Char('\r'), QLatin1Char(' '));
    clean.replace(QLatin1Char('\n'), QLatin1Char(' '));
    if (clean.size() > maxLen) {
        clean.truncate(maxLen);
        clean.append(QStringLiteral("…"));
    }
    return clean;
}

// 冻结列覆盖层视图（同步主表模型与选区，右侧绘制精密分界线，滚轮联动主表）
class FrozenOverlayTableView : public QTableView {
public:
    explicit FrozenOverlayTableView(QTableView* master, QWidget* parent = nullptr)
        : QTableView(parent), master_(master) {
        setFrameShape(QFrame::NoFrame);
        setFocusPolicy(Qt::NoFocus);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        setShowGrid(false);
        setAlternatingRowColors(false);
        setSelectionBehavior(QAbstractItemView::SelectItems);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setContextMenuPolicy(Qt::CustomContextMenu);
        verticalHeader()->hide();
        verticalHeader()->setDefaultSectionSize(kRowHeight);
        verticalHeader()->setMinimumSectionSize(kRowHeight);
        verticalHeader()->setMaximumSectionSize(kRowHeight);
    }

protected:
    void wheelEvent(QWheelEvent* event) override {
        if (master_ && master_->verticalScrollBar()) {
            QApplication::sendEvent(master_->verticalScrollBar(), event);
            return;
        }
        QTableView::wheelEvent(event);
    }

    void paintEvent(QPaintEvent* event) override {
        QTableView::paintEvent(event);
        // 在冻结区域最右侧绘制 1.5px 精密锚定分界线 + 极微弱层次感
        QPainter painter(viewport());
        const auto& p = ThemeManager::instance().palette();
        const int x = viewport()->width() - 1;
        painter.setPen(QPen(p.border_strong, 1.5));
        painter.drawLine(x, 0, x, viewport()->height());
    }

private:
    QTableView* master_ = nullptr;
};

// 主表视图：监听几何变化以实时同步冻结列覆盖层
class MainGridTableView : public QTableView {
public:
    explicit MainGridTableView(QWidget* parent = nullptr) : QTableView(parent) {
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        setShowGrid(false);
        setAlternatingRowColors(false);
        setSelectionBehavior(QAbstractItemView::SelectItems);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setWordWrap(false);
        verticalHeader()->setDefaultSectionSize(kRowHeight);
        verticalHeader()->setMinimumSectionSize(kRowHeight);
        verticalHeader()->setMaximumSectionSize(kRowHeight);
        verticalHeader()->setFixedWidth(54);
    }

    std::function<void()> onGeometryChanged;

protected:
    void resizeEvent(QResizeEvent* event) override {
        QTableView::resizeEvent(event);
        if (onGeometryChanged) onGeometryChanged();
    }

    void scrollContentsBy(int dx, int dy) override {
        QTableView::scrollContentsBy(dx, dy);
        if (onGeometryChanged) onGeometryChanged();
    }
};

} // namespace

// ============================================================================
// DataGridView::Impl
// ============================================================================

struct DataGridView::Impl {
    DataGridView* q = nullptr;
    IQueryEngine* engine = nullptr;

    VirtualTableModel* model = nullptr;
    GridCellDelegate* delegate = nullptr;

    MainGridTableView* mainView = nullptr;
    FrozenOverlayTableView* frozenView = nullptr;
    ProfileHeaderView* mainHeader = nullptr;
    ProfileHeaderView* frozenHeader = nullptr;

    // 网格查找条
    QFrame* findBar = nullptr;
    QLineEdit* findEdit = nullptr;
    QLabel* findCountLabel = nullptr;
    QCheckBox* findCaseCheck = nullptr;
    std::vector<std::pair<int, int>> findMatches;
    int findCurrentIndex = -1;

    // 右侧滑入抽屉栈（列详细画像 / 长文本查看器）
    QStackedWidget* drawerStack = nullptr;
    ColumnProfileDrawer* profileDrawer = nullptr;
    LongTextDrawer* longTextDrawer = nullptr;

    // 状态字段
    int frozenCols = 0;
    bool thousandSep = true;
    bool diffHighlightMode = false;
    bool drillEnabled = false;
    bool isHierarchyMode = false;
    bool externalProfilesSet = false;
    uint64_t queryGeneration = 0;

    // 后台列画像异步任务（析构时安全汇合，杜绝悬垂指针）
    std::atomic<uint64_t> briefProfileToken{0};
    std::atomic<uint64_t> fullProfileToken{0};
    std::thread briefProfileThread;
    std::thread fullProfileThread;

    ~Impl() {
        briefProfileToken.fetch_add(1, std::memory_order_release);
        fullProfileToken.fetch_add(1, std::memory_order_release);
        if (briefProfileThread.joinable()) briefProfileThread.join();
        if (fullProfileThread.joinable()) fullProfileThread.join();
    }

    void joinBriefThread() {
        briefProfileToken.fetch_add(1, std::memory_order_release);
        if (briefProfileThread.joinable()) briefProfileThread.join();
    }

    void joinFullThread() {
        fullProfileToken.fetch_add(1, std::memory_order_release);
        if (fullProfileThread.joinable()) fullProfileThread.join();
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        if (findBar) {
            findBar->setStyleSheet(
                QStringLiteral("QFrame#gridFindBar { background-color: %1; "
                               "border-bottom: 1px solid %2; }")
                    .arg(p.bg_subtle.name(), p.border_hairline.name()));
        }
        if (mainView) mainView->viewport()->update();
        if (frozenView) frozenView->viewport()->update();
        if (mainHeader) mainHeader->viewport()->update();
        if (frozenHeader) frozenHeader->viewport()->update();
    }

    void autoSizeColumns() {
        const auto& cols = model->columns();
        const int colCount = static_cast<int>(cols.size());
        if (colCount == 0) return;

        const QFontMetrics titleFm(ThemeManager::instance().uiFont(12, true));
        const QFontMetrics tagFm(ThemeManager::instance().uiFont(10, false));
        const QFontMetrics monoFm(ThemeManager::instance().monoFont(12.5));
        const QFontMetrics uiFm(ThemeManager::instance().uiFont(12, false));
        const int sampleRows = std::min(model->rowCount(), 50);

        for (int c = 0; c < colCount; ++c) {
            const auto& col = cols[static_cast<size_t>(c)];
            const QString title = QString::fromStdString(col.name);
            const bool isNum = is_numeric_category(col.category) && !col.is_code_like;
            const auto catSv = category_label_zh(col.category);
            const QString tagTxt =
                col.is_code_like
                    ? QStringLiteral("编码")
                    : QString::fromUtf8(catSv.data(), static_cast<qsizetype>(catSv.size()));

            // 表头所需舒适宽度（列名 + 类型微标签 + 留白 + 排序/冻结余量）
            int headerNeed = titleFm.horizontalAdvance(title) + tagFm.horizontalAdvance(tagTxt) + 56;
            int w = std::max(headerNeed, isNum ? 132 : (col.is_code_like ? 154 : 118));

            for (int r = 0; r < sampleRows; ++r) {
                const CellValue* cell = model->cellAt(r, c);
                if (!cell || cell->is_null) continue;

                QString displayText;
                if (thousandSep && isNum) {
                    const std::string grouped = format_number_grouped(cell->text, true);
                    displayText = QString::fromUtf8(grouped.data(), static_cast<qsizetype>(grouped.size()));
                } else {
                    const size_t cap = col.is_code_like ? 48 : 36;
                    displayText = QString::fromUtf8(cell->text.data(),
                                                    static_cast<qsizetype>(std::min(cell->text.size(), cap)));
                }
                const int cellW =
                    ((isNum || col.is_code_like || col.category == LogicalCategory::Date ||
                      col.category == LogicalCategory::Timestamp)
                         ? monoFm.horizontalAdvance(displayText)
                         : uiFm.horizontalAdvance(displayText)) +
                    28;
                w = std::max(w, cellW);
            }

            const int minW = isNum ? 118 : 104;
            const int maxW = col.is_code_like ? 240 : 260;
            w = std::clamp(w, minW, maxW);
            mainView->setColumnWidth(c, w);
            frozenView->setColumnWidth(c, w);
        }
    }

    void updateFrozenColumnsVisibility() {
        const int colCount = model->columnCount();
        const int effFrozen = std::clamp(frozenCols, 0, std::max(0, colCount));

        mainHeader->setFrozenColumnCount(effFrozen);
        frozenHeader->setFrozenColumnCount(effFrozen);

        if (effFrozen <= 0 || colCount <= 0) {
            frozenView->hide();
            return;
        }

        for (int c = 0; c < colCount; ++c) {
            frozenView->setColumnHidden(c, c >= effFrozen);
            if (c < effFrozen) {
                frozenView->setColumnWidth(c, mainView->columnWidth(c));
            }
        }
        frozenView->show();
        frozenView->raise();
        updateFrozenGeometry();
    }

    void updateFrozenGeometry() {
        const int colCount = model->columnCount();
        const int effFrozen = std::clamp(frozenCols, 0, std::max(0, colCount));
        if (effFrozen <= 0 || colCount <= 0 || !frozenView->isVisible()) {
            return;
        }

        int frozenWidth = 0;
        for (int c = 0; c < effFrozen; ++c) {
            if (!mainView->isColumnHidden(c)) {
                frozenWidth += mainView->columnWidth(c);
            }
        }
        const int maxAllowW = std::max(0, mainView->viewport()->width() - 40);
        frozenWidth = std::min(frozenWidth, maxAllowW);

        const int x = mainView->verticalHeader()->width() + mainView->frameWidth();
        const int y = mainView->frameWidth();
        const int h = mainView->viewport()->height() + mainView->horizontalHeader()->height();

        frozenView->setGeometry(x, y, frozenWidth, std::max(0, h));
        frozenView->verticalScrollBar()->setValue(mainView->verticalScrollBar()->value());
    }

    void computeSelectionStats() {
        SelectionStats stats;
        auto* selModel = mainView->selectionModel();
        if (!selModel || model->columnCount() == 0 || model->rowCount() == 0) {
            emit q->selectionStatsChanged(stats);
            return;
        }

        const QItemSelection ranges = selModel->selection();
        if (ranges.isEmpty()) {
            emit q->selectionStatsChanged(stats);
            return;
        }

        const auto& cols = model->columns();
        std::unordered_set<std::string> distinctValues;
        double sum = 0.0;
        double kahanC = 0.0;
        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();

        int scanned = 0;
        for (const QItemSelectionRange& range : ranges) {
            const int rTop = std::max(0, range.top());
            const int rBot = std::min(model->rowCount() - 1, range.bottom());
            const int cLeft = std::max(0, range.left());
            const int cRight = std::min(model->columnCount() - 1, range.right());

            for (int r = rTop; r <= rBot; ++r) {
                for (int c = cLeft; c <= cRight; ++c) {
                    ++stats.cell_count;
                    if (scanned >= kMaxSelectionStatCells) {
                        continue;
                    }
                    ++scanned;
                    const CellValue* cell = model->cellAt(r, c);
                    if (!cell || cell->is_null) continue;

                    ++stats.non_null_count;
                    distinctValues.insert(cell->text);

                    if (auto num = parseNumericCell(*cell, cols[static_cast<size_t>(c)])) {
                        ++stats.numeric_count;
                        const double v = *num;
                        // Kahan 补偿求和保障高精度累加
                        const double y = v - kahanC;
                        const double t = sum + y;
                        kahanC = (t - sum) - y;
                        sum = t;
                        if (v < minV) minV = v;
                        if (v > maxV) maxV = v;
                    }
                }
            }
        }

        stats.distinct_count = static_cast<int64_t>(distinctValues.size());
        if (stats.numeric_count > 0) {
            stats.sum = sum;
            stats.avg = sum / static_cast<double>(stats.numeric_count);
            stats.min_val = minV;
            stats.max_val = maxV;
        }

        emit q->selectionStatsChanged(stats);
    }

    void triggerLocalStaticProfiles(const QueryResultTable& result) {
        std::vector<ColumnBriefProfile> profiles;
        const size_t maxCols = std::min<size_t>(result.columns.size(), 64);
        profiles.reserve(maxCols);

        // 静态结果采样前 2000 行瞬时生成内联分布
        std::vector<std::vector<CellValue>> sampleRows;
        const std::vector<std::vector<CellValue>>* rowSrc = &result.rows;
        if (result.rows.size() > 2000) {
            sampleRows.assign(result.rows.begin(), result.rows.begin() + 2000);
            rowSrc = &sampleRows;
        }

        for (size_t c = 0; c < maxCols; ++c) {
            profiles.push_back(ColumnProfileDrawer::computeLocalBriefProfile(
                result.columns[c], *rowSrc, static_cast<int>(c)));
        }
        mainHeader->setColumnProfiles(profiles);
        frozenHeader->setColumnProfiles(profiles);
    }

    void launchAsyncBriefProfiles() {
        if (!engine || model->isStaticMode() || model->currentSql().trimmed().isEmpty() ||
            externalProfilesSet) {
            return;
        }
        joinBriefThread();
        const uint64_t token = briefProfileToken.fetch_add(1, std::memory_order_acq_rel) + 1;
        const uint64_t gen = queryGeneration;
        const std::string sqlStd = model->currentSql().toStdString();
        IQueryEngine* eng = engine;
        QPointer<DataGridView> self(q);

        briefProfileThread = std::thread([this, self, eng, sqlStd, token, gen]() {
            if (briefProfileToken.load(std::memory_order_acquire) != token) return;
            auto res = eng->profile_columns_brief(sqlStd, 64);
            if (briefProfileToken.load(std::memory_order_acquire) != token || !res.has_value()) {
                return;
            }
            auto sharedProfiles =
                std::make_shared<std::vector<ColumnBriefProfile>>(std::move(res.value()));
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, gen, sharedProfiles]() {
                    if (!self || self->d_->queryGeneration != gen || self->d_->externalProfilesSet) {
                        return;
                    }
                    self->d_->mainHeader->setColumnProfiles(*sharedProfiles);
                    self->d_->frozenHeader->setColumnProfiles(*sharedProfiles);
                },
                Qt::QueuedConnection);
        });
    }

    void openColumnProfile(int colIdx) {
        if (colIdx < 0 || colIdx >= static_cast<int>(model->columns().size())) return;
        const auto& schema = model->columns()[static_cast<size_t>(colIdx)];
        const QString colName = QString::fromStdString(schema.name);
        const QString typeLabel = schema.duckdb_type.empty()
                                      ? QString::fromUtf8(category_label_zh(schema.category).data(),
                                                          static_cast<qsizetype>(category_label_zh(schema.category).size()))
                                      : QString::fromStdString(schema.duckdb_type);

        emit q->columnProfileInspectRequested(colName);

        drawerStack->setCurrentWidget(profileDrawer);
        drawerStack->show();

        if (model->isStaticMode() || !engine || model->currentSql().trimmed().isEmpty()) {
            // 从模型已缓存/静态行中直接离线计算完整列画像
            std::vector<std::vector<CellValue>> rows;
            const int maxRows = std::min(model->rowCount(), 10000);
            rows.reserve(static_cast<size_t>(maxRows));
            for (int r = 0; r < maxRows; ++r) {
                if (!model->isRowCached(r)) continue;
                std::vector<CellValue> oneRow(static_cast<size_t>(colIdx) + 1);
                if (const CellValue* cv = model->cellAt(r, colIdx)) {
                    oneRow[static_cast<size_t>(colIdx)] = *cv;
                }
                rows.push_back(std::move(oneRow));
            }
            profileDrawer->setProfile(
                ColumnProfileDrawer::computeLocalFullProfile(schema, rows, colIdx, 20));
            return;
        }

        profileDrawer->showLoading(colName, typeLabel);
        joinFullThread();
        const uint64_t token = fullProfileToken.fetch_add(1, std::memory_order_acq_rel) + 1;
        const std::string sqlStd = model->currentSql().toStdString();
        const std::string colStd = schema.name;
        IQueryEngine* eng = engine;
        QPointer<DataGridView> self(q);

        fullProfileThread = std::thread([this, self, eng, sqlStd, colStd, colName, token]() {
            if (fullProfileToken.load(std::memory_order_acquire) != token) return;
            auto res = eng->profile_column_full(sqlStd, colStd, 20);
            if (fullProfileToken.load(std::memory_order_acquire) != token) return;
            auto sharedRes = std::make_shared<Result<ColumnFullProfile>>(std::move(res));
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, colName, sharedRes]() {
                    if (!self) return;
                    if (sharedRes->has_value()) {
                        self->d_->profileDrawer->setProfile(sharedRes->value());
                    } else {
                        self->d_->profileDrawer->showError(
                            colName, QString::fromStdString(sharedRes->error().full_message()));
                    }
                },
                Qt::QueuedConnection);
        });
    }

    void openLongText(int row, int col) {
        if (row < 0 || col < 0 || col >= static_cast<int>(model->columns().size())) return;
        const QString colName = QString::fromStdString(model->columns()[static_cast<size_t>(col)].name);
        const CellValue* cell = model->cellAt(row, col);
        const bool isNull = !cell || cell->is_null;
        const QString raw = isNull ? QString()
                                   : QString::fromUtf8(cell->text.data(),
                                                       static_cast<qsizetype>(cell->text.size()));
        longTextDrawer->setCellContent(colName, row, raw, isNull);
        drawerStack->setCurrentWidget(longTextDrawer);
        drawerStack->show();
    }

    void handleDoubleClick(const QModelIndex& idx) {
        if (!idx.isValid()) return;
        const int row = idx.row();
        const int col = idx.column();
        if (col < 0 || col >= static_cast<int>(model->columns().size())) return;

        if (drillEnabled) {
            if (isHierarchyMode) {
                const CellValue* cell = model->cellAt(row, col);
                const bool isNull = !cell || cell->is_null;
                const QString val = isNull ? QString() : QString::fromStdString(cell->text);
                emit q->hierarchyDrillDownRequested(val, isNull);
            } else {
                emit q->drillThroughRequested(row, col, model->rowValues(row));
            }
            return;
        }

        const CellValue* cell = model->cellAt(row, col);
        if (cell && !cell->is_null) {
            const bool looksJson =
                (!cell->text.empty() && (cell->text.front() == '{' || cell->text.front() == '['));
            if (cell->text.size() >= 48 || cell->text.find('\n') != std::string::npos || looksJson) {
                openLongText(row, col);
            }
        }
    }

    void showContextMenu(QTableView* view, const QPoint& viewportPos) {
        const QModelIndex idx = view->indexAt(viewportPos);
        if (!idx.isValid()) return;
        const int row = idx.row();
        const int col = idx.column();
        if (col < 0 || col >= static_cast<int>(model->columns().size())) return;

        const auto& schema = model->columns()[static_cast<size_t>(col)];
        const QString colName = QString::fromStdString(schema.name);
        const CellValue* cell = model->cellAt(row, col);
        const bool isNull = !cell || cell->is_null;
        const QString rawVal = isNull ? QString()
                                      : QString::fromUtf8(cell->text.data(),
                                                          static_cast<qsizetype>(cell->text.size()));
        const QString previewVal = isNull ? QStringLiteral("NULL") : truncateForMenu(rawVal);

        QMenu menu(q);

        // --- 快捷筛选 ---
        menu.addAction(
            isNull ? QStringLiteral("按此值筛选 (IS NULL)")
                   : QStringLiteral("按此值筛选 (= %1)").arg(previewVal),
            q, [this, colName, isNull, rawVal]() {
                if (isNull) {
                    emit q->quickFilterRequested(colName, FilterOp::IsNull, {});
                } else {
                    emit q->quickFilterRequested(colName, FilterOp::Eq, {rawVal});
                }
            });

        menu.addAction(
            isNull ? QStringLiteral("排除此值 (IS NOT NULL)")
                   : QStringLiteral("排除此值 (≠ %1)").arg(previewVal),
            q, [this, colName, isNull, rawVal]() {
                if (isNull) {
                    emit q->quickFilterRequested(colName, FilterOp::IsNotNull, {});
                } else {
                    emit q->quickFilterRequested(colName, FilterOp::Neq, {rawVal});
                }
            });

        if (!isNull &&
            (is_numeric_category(schema.category) || schema.category == LogicalCategory::Date ||
             schema.category == LogicalCategory::Timestamp)) {
            menu.addAction(QStringLiteral("大于此值 (> %1)").arg(previewVal), q,
                           [this, colName, rawVal]() {
                               emit q->quickFilterRequested(colName, FilterOp::Gt, {rawVal});
                           });
            menu.addAction(QStringLiteral("小于此值 (< %1)").arg(previewVal), q,
                           [this, colName, rawVal]() {
                               emit q->quickFilterRequested(colName, FilterOp::Lt, {rawVal});
                           });
        }

        menu.addAction(QStringLiteral("仅看空值 (IS NULL)"), q, [this, colName]() {
            emit q->quickFilterRequested(colName, FilterOp::IsNull, {});
        });
        menu.addAction(QStringLiteral("排除空值 (IS NOT NULL)"), q, [this, colName]() {
            emit q->quickFilterRequested(colName, FilterOp::IsNotNull, {});
        });

        menu.addAction(QStringLiteral("从剪贴板粘贴列表批量 IN 筛选"), q, [this, colName]() {
            const QString clipText =
                QApplication::clipboard() ? QApplication::clipboard()->text() : QString();
            const QStringList items = parseClipboardList(clipText);
            if (!items.isEmpty()) {
                emit q->quickFilterRequested(colName, FilterOp::InList, items);
            }
        });

        // --- 复制 ---
        menu.addSeparator();
        menu.addAction(QStringLiteral("复制单元格"), q, [isNull, rawVal]() {
            if (auto* cb = QApplication::clipboard()) {
                cb->setText(isNull ? QString() : rawVal);
            }
        });
        menu.addAction(QStringLiteral("复制选区 (TSV)"), q,
                       [this]() { q->copySelectionToClipboard(); });
        menu.addAction(QStringLiteral("复制整列值"), q, [this, col]() {
            QStringList lines;
            const int limit = std::min(model->rowCount(), 50000);
            lines.reserve(limit);
            for (int r = 0; r < limit; ++r) {
                if (!model->isRowCached(r)) continue;
                const CellValue* c = model->cellAt(r, col);
                lines.push_back((!c || c->is_null) ? QString()
                                                   : QString::fromStdString(c->text));
            }
            if (auto* cb = QApplication::clipboard()) {
                cb->setText(lines.join(QLatin1Char('\n')));
            }
        });

        // --- 排序、冻结与列检查 ---
        menu.addSeparator();
        menu.addAction(QStringLiteral("升序排列"), q, [this, col, colName]() {
            mainHeader->setSortColumnState(col, true);
            frozenHeader->setSortColumnState(col, true);
            emit q->quickSortRequested(colName, true);
        });
        menu.addAction(QStringLiteral("降序排列"), q, [this, col, colName]() {
            mainHeader->setSortColumnState(col, false);
            frozenHeader->setSortColumnState(col, false);
            emit q->quickSortRequested(colName, false);
        });
        menu.addAction(QStringLiteral("冻结至此列"), q,
                       [this, col]() { q->setFrozenColumnCount(col + 1); });
        if (frozenCols > 0) {
            menu.addAction(QStringLiteral("取消冻结列"), q,
                           [this]() { q->setFrozenColumnCount(0); });
        }
        menu.addAction(QStringLiteral("列详细画像"), q, [this, col]() { openColumnProfile(col); });
        menu.addAction(QStringLiteral("查看长文本 / JSON"), q,
                       [this, row, col]() { openLongText(row, col); });
        menu.addAction(QStringLiteral("隐藏此列"), q, [this, colName]() {
            emit q->columnActionRequested(colName, QStringLiteral("hide"));
        });

        // --- 钻取操作 ---
        if (drillEnabled) {
            menu.addSeparator();
            if (isHierarchyMode) {
                menu.addAction(QStringLiteral("层级下钻 (%1)").arg(previewVal), q,
                               [this, rawVal, isNull]() {
                                   emit q->hierarchyDrillDownRequested(rawVal, isNull);
                               });
            }
            menu.addAction(QStringLiteral("穿透明细 (Drill-Through)"), q, [this, row, col]() {
                emit q->drillThroughRequested(row, col, model->rowValues(row));
            });
        }

        menu.exec(view->viewport()->mapToGlobal(viewportPos));
    }

    void updateFindMatches() {
        const QString needle = findEdit->text();
        const bool cs = findCaseCheck->isChecked();
        if (needle.isEmpty()) {
            findMatches.clear();
            findCurrentIndex = -1;
            findCountLabel->setText(QStringLiteral("0 / 0"));
            model->clearSearchState();
            return;
        }
        findMatches = model->findMatches(needle, cs, 2000);
        if (findMatches.empty()) {
            findCurrentIndex = -1;
            findCountLabel->setText(QStringLiteral("无匹配"));
            model->setSearchState(needle, cs, -1, -1);
            return;
        }
        findCurrentIndex = 0;
        jumpToFindMatch(0);
    }

    void jumpToFindMatch(int delta) {
        if (findMatches.empty()) return;
        const int n = static_cast<int>(findMatches.size());
        findCurrentIndex = ((findCurrentIndex + delta) % n + n) % n;
        const auto [r, c] = findMatches[static_cast<size_t>(findCurrentIndex)];
        model->setSearchState(findEdit->text(), findCaseCheck->isChecked(), r, c);
        findCountLabel->setText(QStringLiteral("%1 / %2").arg(findCurrentIndex + 1).arg(n));

        const QModelIndex idx = model->index(r, c);
        mainView->setCurrentIndex(idx);
        mainView->scrollTo(idx, QAbstractItemView::PositionAtCenter);
        updateFrozenGeometry();
    }

    void closeFindBar() {
        findBar->hide();
        findMatches.clear();
        findCurrentIndex = -1;
        model->clearSearchState();
        mainView->setFocus();
    }
};

// ============================================================================
// DataGridView
// ============================================================================

DataGridView::DataGridView(IQueryEngine* engine, QWidget* parent)
    : QWidget(parent), d_(std::make_unique<Impl>()) {
    d_->q = this;
    d_->engine = engine;

    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    // 1. 顶部可折叠查找条 (Cmd/Ctrl+F)
    d_->findBar = new QFrame(this);
    d_->findBar->setObjectName(QStringLiteral("gridFindBar"));
    auto* findLay = new QHBoxLayout(d_->findBar);
    findLay->setContentsMargins(10, 5, 10, 5);
    findLay->setSpacing(6);

    auto* findLabel = new QLabel(QStringLiteral("查找"), d_->findBar);
    findLabel->setProperty("secondary", true);
    findLay->addWidget(findLabel);

    d_->findEdit = new QLineEdit(d_->findBar);
    d_->findEdit->setPlaceholderText(QStringLiteral("在当前结果中查找… (回车下一个)"));
    d_->findEdit->setClearButtonEnabled(true);
    d_->findEdit->setMaximumWidth(280);
    findLay->addWidget(d_->findEdit, 1);

    d_->findCountLabel = new QLabel(QStringLiteral("0 / 0"), d_->findBar);
    d_->findCountLabel->setFont(ThemeManager::instance().monoFont(11.0));
    d_->findCountLabel->setProperty("muted", true);
    d_->findCountLabel->setMinimumWidth(56);
    d_->findCountLabel->setAlignment(Qt::AlignCenter);
    findLay->addWidget(d_->findCountLabel);

    auto* prevBtn = new QPushButton(QStringLiteral("上一个"), d_->findBar);
    prevBtn->setProperty("variant", QStringLiteral("ghost"));
    findLay->addWidget(prevBtn);

    auto* nextBtn = new QPushButton(QStringLiteral("下一个"), d_->findBar);
    nextBtn->setProperty("variant", QStringLiteral("ghost"));
    findLay->addWidget(nextBtn);

    d_->findCaseCheck = new QCheckBox(QStringLiteral("区分大小写"), d_->findBar);
    findLay->addWidget(d_->findCaseCheck);

    findLay->addStretch(1);

    auto* closeFindBtn = new QPushButton(d_->findBar);
    closeFindBtn->setProperty("variant", QStringLiteral("ghost"));
    closeFindBtn->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_secondary, 13));
    closeFindBtn->setIconSize(QSize(13, 13));
    closeFindBtn->setFixedSize(24, 24);
    closeFindBtn->setToolTip(QStringLiteral("关闭查找 (Esc)"));
    findLay->addWidget(closeFindBtn);

    d_->findBar->hide();
    outerLayout->addWidget(d_->findBar);

    // 2. 主体区域：左侧数据表（含冻结列覆盖层） + 右侧抽屉栈
    auto* bodyLayout = new QHBoxLayout();
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    d_->model = new VirtualTableModel(engine, this);
    d_->delegate = new GridCellDelegate(this);

    d_->mainView = new MainGridTableView(this);
    d_->mainView->setModel(d_->model);
    d_->mainView->setItemDelegate(d_->delegate);

    d_->mainHeader = new ProfileHeaderView(d_->mainView);
    d_->mainView->setHorizontalHeader(d_->mainHeader);

    // 冻结列覆盖层：直接作为 mainView 子控件叠加定位
    d_->frozenView = new FrozenOverlayTableView(d_->mainView, d_->mainView);
    d_->frozenView->setModel(d_->model);
    d_->frozenView->setSelectionModel(d_->mainView->selectionModel());
    d_->frozenView->setItemDelegate(d_->delegate);

    d_->frozenHeader = new ProfileHeaderView(d_->frozenView);
    d_->frozenView->setHorizontalHeader(d_->frozenHeader);
    d_->frozenView->hide();

    d_->mainView->onGeometryChanged = [this]() { d_->updateFrozenGeometry(); };

    bodyLayout->addWidget(d_->mainView, 1);

    // 抽屉栈
    d_->drawerStack = new QStackedWidget(this);
    d_->profileDrawer = new ColumnProfileDrawer(d_->drawerStack);
    d_->longTextDrawer = new LongTextDrawer(d_->drawerStack);
    d_->drawerStack->addWidget(d_->profileDrawer);
    d_->drawerStack->addWidget(d_->longTextDrawer);
    d_->drawerStack->setFixedWidth(340);
    d_->drawerStack->hide();
    bodyLayout->addWidget(d_->drawerStack);

    outerLayout->addLayout(bodyLayout, 1);

    // --- 信号绑定 ---

    // 滚动双向同步
    connect(d_->mainView->verticalScrollBar(), &QScrollBar::valueChanged,
            d_->frozenView->verticalScrollBar(), &QScrollBar::setValue);
    connect(d_->frozenView->verticalScrollBar(), &QScrollBar::valueChanged,
            d_->mainView->verticalScrollBar(), &QScrollBar::setValue);

    // 列宽调整双向同步（仅同步冻结列且忽略隐藏列触发的 0 宽度事件）
    connect(d_->mainHeader, &QHeaderView::sectionResized, this,
            [this](int logicalIndex, int, int newSize) {
                if (logicalIndex < d_->frozenCols && newSize > 0) {
                    if (d_->frozenView->columnWidth(logicalIndex) != newSize) {
                        d_->frozenView->setColumnWidth(logicalIndex, newSize);
                    }
                    d_->updateFrozenGeometry();
                }
            });
    connect(d_->frozenHeader, &QHeaderView::sectionResized, this,
            [this](int logicalIndex, int, int newSize) {
                if (logicalIndex < d_->frozenCols && newSize > 0 &&
                    !d_->frozenView->isColumnHidden(logicalIndex)) {
                    if (d_->mainView->columnWidth(logicalIndex) != newSize) {
                        d_->mainView->setColumnWidth(logicalIndex, newSize);
                    }
                    d_->updateFrozenGeometry();
                }
            });

    // 键盘焦点移动防冻结列遮挡
    connect(d_->mainView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current, const QModelIndex&) {
                if (!current.isValid() || d_->frozenCols <= 0 || current.column() < d_->frozenCols) {
                    return;
                }
                const QRect rect = d_->mainView->visualRect(current);
                const int frozenW = d_->frozenView->isVisible() ? d_->frozenView->width() : 0;
                if (rect.left() < frozenW) {
                    auto* hbar = d_->mainView->horizontalScrollBar();
                    hbar->setValue(hbar->value() - (frozenW - rect.left()));
                }
            });

    // 拖拽选区即时统计
    connect(d_->mainView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this]() { d_->computeSelectionStats(); });

    // 表头排序与点击列画像
    auto bindHeaderSignals = [this](ProfileHeaderView* hdr, ProfileHeaderView* peer) {
        connect(hdr, &ProfileHeaderView::sectionSortClicked, this,
                [this, peer](int logicalIndex, bool ascending) {
                    peer->setSortColumnState(logicalIndex, ascending);
                    if (logicalIndex >= 0 &&
                        logicalIndex < static_cast<int>(d_->model->columns().size())) {
                        emit quickSortRequested(
                            QString::fromStdString(
                                d_->model->columns()[static_cast<size_t>(logicalIndex)].name),
                            ascending);
                    }
                });
        connect(hdr, &ProfileHeaderView::sectionProfileClicked, this,
                [this](int logicalIndex) { d_->openColumnProfile(logicalIndex); });
    };
    bindHeaderSignals(d_->mainHeader, d_->frozenHeader);
    bindHeaderSignals(d_->frozenHeader, d_->mainHeader);

    // 抽屉信号转发
    connect(d_->profileDrawer, &ColumnProfileDrawer::closeRequested, d_->drawerStack,
            &QWidget::hide);
    connect(d_->profileDrawer, &ColumnProfileDrawer::quickFilterRequested, this,
            &DataGridView::quickFilterRequested);
    connect(d_->longTextDrawer, &LongTextDrawer::closeRequested, d_->drawerStack, &QWidget::hide);

    // 右键菜单与双击
    connect(d_->mainView, &QTableView::customContextMenuRequested, this,
            [this](const QPoint& pos) { d_->showContextMenu(d_->mainView, pos); });
    connect(d_->frozenView, &QTableView::customContextMenuRequested, this,
            [this](const QPoint& pos) { d_->showContextMenu(d_->frozenView, pos); });
    connect(d_->mainView, &QTableView::doubleClicked, this,
            [this](const QModelIndex& idx) { d_->handleDoubleClick(idx); });
    connect(d_->frozenView, &QTableView::doubleClicked, this,
            [this](const QModelIndex& idx) { d_->handleDoubleClick(idx); });

    // 模型查询生命周期信号转发与列宽/画像初始化
    connect(d_->model, &VirtualTableModel::queryStarted, this, &DataGridView::queryStarted);
    connect(d_->model, &VirtualTableModel::queryFailed, this, &DataGridView::queryFailed);
    connect(d_->model, &VirtualTableModel::queryFinished, this,
            [this](int64_t totalRows, int colCount, double elapsedMs) {
                const int vHeaderW = (totalRows >= 1000000LL) ? 74 : (totalRows >= 10000LL ? 62 : 52);
                d_->mainView->verticalHeader()->setFixedWidth(vHeaderW);
                d_->mainHeader->setColumns(d_->model->columns());
                d_->frozenHeader->setColumns(d_->model->columns());
                d_->autoSizeColumns();
                d_->updateFrozenColumnsVisibility();
                d_->launchAsyncBriefProfiles();
                emit queryFinished(totalRows, colCount, elapsedMs);
            });

    // 查找条交互与快捷键
    connect(d_->findEdit, &QLineEdit::textChanged, this, [this]() { d_->updateFindMatches(); });
    connect(d_->findEdit, &QLineEdit::returnPressed, this, [this]() {
        const bool shift = (QApplication::keyboardModifiers() & Qt::ShiftModifier) != 0;
        d_->jumpToFindMatch(shift ? -1 : 1);
    });
    connect(d_->findCaseCheck, &QCheckBox::toggled, this, [this]() { d_->updateFindMatches(); });
    connect(prevBtn, &QPushButton::clicked, this, [this]() { d_->jumpToFindMatch(-1); });
    connect(nextBtn, &QPushButton::clicked, this, [this]() { d_->jumpToFindMatch(1); });
    connect(closeFindBtn, &QPushButton::clicked, this, [this]() { d_->closeFindBar(); });

    auto* findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, &DataGridView::showFindBar);

    auto* copyShortcut = new QShortcut(QKeySequence::Copy, this);
    copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(copyShortcut, &QShortcut::activated, this, [this]() {
        if (!d_->findEdit->hasFocus()) {
            copySelectionToClipboard();
        }
    });

    auto* escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), d_->findBar);
    escShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escShortcut, &QShortcut::activated, this, [this]() { d_->closeFindBar(); });

    // 主题实时同步
    d_->applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this]() { d_->applyTheme(); });
}

DataGridView::~DataGridView() = default;

void DataGridView::setQuery(const QString& sql, const QString& groupKey) {
    ++d_->queryGeneration;
    d_->externalProfilesSet = false;
    d_->joinBriefThread();
    d_->joinFullThread();
    d_->mainHeader->clearSortState();
    d_->frozenHeader->clearSortState();
    d_->mainHeader->setColumnProfiles({});
    d_->frozenHeader->setColumnProfiles({});
    d_->model->setQuery(sql, groupKey);
}

void DataGridView::setStaticResult(const QueryResultTable& result) {
    ++d_->queryGeneration;
    d_->externalProfilesSet = false;
    d_->joinBriefThread();
    d_->joinFullThread();
    d_->mainHeader->clearSortState();
    d_->frozenHeader->clearSortState();
    d_->model->setStaticResult(result);
    d_->triggerLocalStaticProfiles(result);
}

void DataGridView::clear() {
    ++d_->queryGeneration;
    d_->externalProfilesSet = false;
    d_->joinBriefThread();
    d_->joinFullThread();
    d_->model->clear();
    d_->mainHeader->setColumns({});
    d_->frozenHeader->setColumns({});
    d_->mainHeader->setColumnProfiles({});
    d_->frozenHeader->setColumnProfiles({});
    d_->drawerStack->hide();
    d_->updateFrozenColumnsVisibility();
}

void DataGridView::setFrozenColumnCount(int count) {
    const int clamped = std::max(0, count);
    if (d_->frozenCols == clamped) return;
    d_->frozenCols = clamped;
    d_->updateFrozenColumnsVisibility();
    emit frozenColumnCountChanged(d_->frozenCols);
}

int DataGridView::frozenColumnCount() const {
    return d_->frozenCols;
}

void DataGridView::setThousandSeparatorEnabled(bool enabled) {
    if (d_->thousandSep == enabled) return;
    d_->thousandSep = enabled;
    d_->model->setThousandSeparatorEnabled(enabled);
}

bool DataGridView::thousandSeparatorEnabled() const {
    return d_->thousandSep;
}

void DataGridView::setDiffHighlightMode(bool enabled) {
    d_->diffHighlightMode = enabled;
    d_->model->setDiffHighlightMode(enabled);
    d_->delegate->setDiffHighlightMode(enabled);
    d_->mainView->viewport()->update();
    d_->frozenView->viewport()->update();
}

void DataGridView::setDrillEnabled(bool enabled, bool isHierarchyMode) {
    d_->drillEnabled = enabled;
    d_->isHierarchyMode = isHierarchyMode;
}

void DataGridView::showFindBar() {
    d_->findBar->show();
    d_->findEdit->setFocus();
    d_->findEdit->selectAll();
}

void DataGridView::copySelectionToClipboard() {
    auto* selModel = d_->mainView->selectionModel();
    if (!selModel) return;
    const QModelIndexList indexes = selModel->selectedIndexes();
    if (indexes.isEmpty()) return;

    int minRow = std::numeric_limits<int>::max();
    int maxRow = -1;
    int minCol = std::numeric_limits<int>::max();
    int maxCol = -1;

    std::unordered_set<uint64_t> selectedSet;
    selectedSet.reserve(static_cast<size_t>(indexes.size()));
    for (const QModelIndex& idx : indexes) {
        minRow = std::min(minRow, idx.row());
        maxRow = std::max(maxRow, idx.row());
        minCol = std::min(minCol, idx.column());
        maxCol = std::max(maxCol, idx.column());
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(idx.row())) << 32) |
            static_cast<uint32_t>(idx.column());
        selectedSet.insert(key);
    }

    QString tsv;
    const int rowSpan = std::min(maxRow - minRow + 1, 20000);
    for (int r = minRow; r < minRow + rowSpan; ++r) {
        if (r > minRow) tsv.append(QLatin1Char('\n'));
        for (int c = minCol; c <= maxCol; ++c) {
            if (c > minCol) tsv.append(QLatin1Char('\t'));
            const uint64_t key =
                (static_cast<uint64_t>(static_cast<uint32_t>(r)) << 32) |
                static_cast<uint32_t>(c);
            if (!selectedSet.contains(key)) continue;
            const CellValue* cell = d_->model->cellAt(r, c);
            if (cell && !cell->is_null) {
                QString val = QString::fromUtf8(cell->text.data(),
                                                static_cast<qsizetype>(cell->text.size()));
                val.replace(QLatin1Char('\t'), QLatin1Char(' '));
                val.replace(QLatin1Char('\n'), QLatin1Char(' '));
                val.replace(QLatin1Char('\r'), QLatin1Char(' '));
                tsv.append(val);
            }
        }
    }

    if (auto* cb = QApplication::clipboard()) {
        cb->setText(tsv);
    }
}

void DataGridView::setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles) {
    d_->externalProfilesSet = true;
    d_->joinBriefThread();
    d_->mainHeader->setColumnProfiles(profiles);
    d_->frozenHeader->setColumnProfiles(profiles);
}

const std::vector<ColumnSchema>& DataGridView::columns() const {
    return d_->model->columns();
}

int64_t DataGridView::totalRowCount() const {
    return d_->model->totalRowCount();
}

} // namespace aurry::ui
