#pragma once

#include "core/interfaces.hpp"
#include "core/sql_utils.hpp"
#include "core/types.hpp"
#include "ui/common/ui_channel_scope.hpp"

#include <QAbstractTableModel>
#include <QFont>
#include <QFontMetrics>
#include <QString>
#include <QStyledItemDelegate>

#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aurry::ui {

namespace GridRoles {
constexpr int RawCellRole = Qt::UserRole + 1;
constexpr int IsNullRole = Qt::UserRole + 2;
constexpr int IsLoadingRole = Qt::UserRole + 3;
constexpr int NumericHintRole = Qt::UserRole + 4;
constexpr int ColumnCategoryRole = Qt::UserRole + 5;
constexpr int IsCodeLikeRole = Qt::UserRole + 6;
constexpr int RollupLevelRole = Qt::UserRole + 7;
constexpr int DiffStatusRole = Qt::UserRole + 8;
constexpr int IsChangedCellRole = Qt::UserRole + 9;
constexpr int IsSearchMatchRole = Qt::UserRole + 10;
constexpr int IsCurrentSearchMatchRole = Qt::UserRole + 11;
// v3 additive roles
constexpr int IsHoverHighlightedRole = Qt::UserRole + 12;
constexpr int InlineBarRatioRole = Qt::UserRole + 13;
constexpr int DiffNewTextRole = Qt::UserRole + 14;
constexpr int DiffNewIsNullRole = Qt::UserRole + 15;
constexpr int DiffDeltaTextRole = Qt::UserRole + 16;
constexpr int DiffDeltaSignRole = Qt::UserRole + 17;
constexpr int IsDiffMergedPairRole = Qt::UserRole + 18;
} // namespace GridRoles

enum class DiffRowKind : uint8_t {
    None = 0,
    Added,
    Removed,
    Changed,
    Unchanged,
};

// Zero-allocation cell paint snapshot returned directly by VirtualTableModel::fillCellPaintSnapshot()
// Eliminates 14-18 QVariant box/unbox calls & per-paint QString::fromUtf8/headerData churn in GridCellDelegate!
struct CellPaintSnapshot {
    const QString* displayText = nullptr; // Points into pre-decoded FormattedPageSlot (valid for paint call)
    const QString* headerName = nullptr;  // Points into cached header_qnames_
    QString mergedNewText;                // Populated only for merged diff changed/added cells
    QString mergedDeltaText;              // Populated only for merged diff numeric deltas
    double numericVal = 0.0;
    double inlineBarRatio = -1.0;         // < 0.0 when disabled or ineligible
    LogicalCategory category = LogicalCategory::Text;
    DiffRowKind diffKind = DiffRowKind::None;
    int8_t rollupLevel = 0;
    int8_t diffDeltaSign = 0;
    int textAlignment = int(Qt::AlignLeft | Qt::AlignVCenter);
    bool isLoading = false;
    bool isNull = false;
    bool isCodeLike = false;
    bool hasNumericVal = false;
    bool isChangedCell = false;
    bool isMergedPair = false;
    bool mergedNewIsNull = true;
    bool isSearchMatch = false;
    bool isCurrentSearchMatch = false;
    bool isHoverHighlighted = false;
};

// 高性能零闪烁 Stale-While-Revalidate 双缓冲 + 扁平 2D 预解码分页模型（恒定内存支持 10M-100M+ 行）
class VirtualTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    static constexpr int64_t kPageSize = 256;
    static constexpr size_t kMaxCachedPages = 64;
    static constexpr int kPageFetchBuckets = 4;

    explicit VirtualTableModel(IQueryEngine* engine, QObject* parent = nullptr);
    ~VirtualTableModel() override;

    void setQuery(const QString& sql, const QString& groupKey = {});
    void setStaticResult(const QueryResultTable& result);
    void clear();

    // Non-modal Step Editor Live Preview session API (0ms commit & 0ms rollback via zero-copy snapshot)
    void beginPreviewSession();
    void setPreviewQuery(const QString& sql, const QString& groupKey = {});
    void commitPreview();
    void revertPreview();
    [[nodiscard]] bool isPreviewSessionActive() const noexcept { return preview_active_; }
    [[nodiscard]] bool isRevalidating() const noexcept { return revalidating_; }
    [[nodiscard]] bool isTotalRowCountApproximate() const noexcept { return total_rows_approx_; }

    // Viewport-driven directional lookahead prefetch (call on scroll / resize)
    void notifyViewportRows(int firstVisibleRow, int lastVisibleRow, int scrollDirection = 0);

    // Zero-allocation delegate fast path (returns true if index is valid)
    [[nodiscard]] bool fillCellPaintSnapshot(int row, int col, CellPaintSnapshot& out) const;

    void setThousandSeparatorEnabled(bool enabled);
    [[nodiscard]] bool thousandSeparatorEnabled() const noexcept { return thousand_sep_; }

    void setDiffHighlightMode(bool enabled);
    [[nodiscard]] bool diffHighlightMode() const noexcept { return diff_highlight_mode_; }

    void setDiffMergedMode(bool merged);
    [[nodiscard]] bool diffMergedMode() const noexcept { return diff_merged_mode_; }

    void setInlineDataBarsEnabled(bool enabled);
    [[nodiscard]] bool inlineDataBarsEnabled() const noexcept { return inline_data_bars_; }
    void setColumnDistinctCounts(const std::unordered_map<std::string, int64_t>& counts);
    // Global numeric max(|min|, |max|) from Stage-1 profiling so inline micro-bars calibrate across 100M rows
    void setColumnGlobalMaxAbs(const std::unordered_map<std::string, double>& maxAbsByCol);

    // 0ms client-side cross-brushing highlight (supports optional viewport-scoped [firstVis, lastVis] repaint!)
    void setHoverHighlight(const QString& column, const QString& value, bool isNull = false,
                           int firstVisRow = -1, int lastVisRow = -1);
    void clearHoverHighlight(int firstVisRow = -1, int lastVisRow = -1);

    // 网格内查找高亮状态
    void setSearchState(const QString& query, bool caseSensitive, int currentRow, int currentCol);
    void clearSearchState();

    // QAbstractTableModel 接口
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                      int role = Qt::DisplayRole) const override;

    // 辅助访问器
    [[nodiscard]] const std::vector<ColumnSchema>& columns() const noexcept { return columns_; }
    [[nodiscard]] int64_t totalRowCount() const noexcept { return total_rows_; }
    [[nodiscard]] bool isStaticMode() const noexcept { return is_static_; }
    [[nodiscard]] const QString& currentSql() const noexcept { return current_sql_; }
    [[nodiscard]] QueryHandle activeInitialHandle() const noexcept { return initial_handle_; }

    // 表对比辅助列索引查询
    [[nodiscard]] int diffStatusColumn() const noexcept { return diff_status_col_; }
    [[nodiscard]] int changedColsColumn() const noexcept { return changed_cols_col_; }
    [[nodiscard]] int pairedNewColumnFor(int oldCol) const;
    [[nodiscard]] bool isOldDiffColumn(int col) const;
    [[nodiscard]] bool isNewDiffColumn(int col) const;

    // 返回已缓存单元格指针（未加载或越界返回 nullptr）
    [[nodiscard]] const CellValue* cellAt(int row, int col) const;
    [[nodiscard]] bool isRowCached(int row) const;
    [[nodiscard]] size_t cachedPageCount() const noexcept { return page_cache_.size(); }

    // 提取整行所有 (列名, CellValue) 供穿透明细使用
    [[nodiscard]] std::vector<std::pair<std::string, CellValue>> rowValues(int row) const;

    // 遍历所有当前可访问的静态行或缓存页行进行本地搜索（零额外 UTF-8->QString 转换）
    [[nodiscard]] std::vector<std::pair<int, int>> findMatches(const QString& query,
                                                               bool caseSensitive,
                                                               int maxMatches = 2000) const;

signals:
    void queryStarted();
    void queryFinished(int64_t totalRows, int colCount, double elapsedMs);
    void queryFailed(const QString& errorMessage);
    void revalidatingChanged(bool revalidating);
    void totalRowCountRefined(int64_t exactTotalRows);

private:
    struct CachedCellDisplay {
        static constexpr uint8_t kFlagNull = 1U << 0;
        static constexpr uint8_t kFlagHasNumeric = 1U << 1;
        static constexpr uint8_t kFlagNegative = 1U << 2;
        static constexpr uint8_t kFlagZero = 1U << 3;
        static constexpr uint8_t kFlagChangedInDiff = 1U << 4;

        QString display;
        double numeric_val = 0.0;
        uint8_t flags = kFlagNull;

        [[nodiscard]] bool isNull() const noexcept { return (flags & kFlagNull) != 0; }
        [[nodiscard]] bool hasNumeric() const noexcept { return (flags & kFlagHasNumeric) != 0; }
        [[nodiscard]] bool isChangedInDiff() const noexcept {
            return (flags & kFlagChangedInDiff) != 0;
        }
    };

    // Contiguous 2D pre-decoded page slot indexed via C++26 multidimensional subscript operator[](r, c)
    struct FormattedPageSlot {
        std::vector<std::vector<CellValue>> rows;
        std::vector<CachedCellDisplay> cells;
        std::vector<DiffRowKind> row_diff_kind;
        std::vector<int8_t> row_rollup_level;
        size_t col_count = 0;
        uint32_t format_epoch = 0;
        std::list<int64_t>::iterator lru_it;

        [[nodiscard]] const CachedCellDisplay& operator[](size_t r, size_t c) const noexcept {
            return cells[r * col_count + c];
        }
        [[nodiscard]] CachedCellDisplay& operator[](size_t r, size_t c) noexcept {
            return cells[r * col_count + c];
        }
        [[nodiscard]] bool hasFormattedCells(size_t r, size_t c) const noexcept {
            return col_count > 0 && r < rows.size() && c < col_count &&
                   (r * col_count + c) < cells.size();
        }
    };

    struct CommittedBookmark {
        QString sql;
        QString group_key;
        bool is_static = false;
        std::vector<ColumnSchema> columns;
        int64_t total_rows = 0;
        bool total_rows_approx = false;
        std::shared_ptr<FormattedPageSlot> static_slot;
        std::shared_ptr<FormattedPageSlot> page0_slot;
        std::vector<double> col_max_abs;
        std::vector<bool> col_max_abs_global;
        std::vector<std::array<double, 3>> col_sample_distinct;
        std::vector<uint8_t> col_sample_distinct_count;
        std::vector<int64_t> col_profile_distinct;
    };

    void cancelActiveRequests();
    void setRevalidating(bool active);
    void startQueryInternal(const QString& sql, const QString& groupKey, bool isPreview);
    void detectSpecialColumns();
    void updateNumericExtentsFromRows(const std::vector<std::vector<CellValue>>& rows);
    void rebuildSlotFormatting(FormattedPageSlot& slot) const;
    void ensureSlotFormatCurrent(FormattedPageSlot& slot) const;
    void touchPage(int64_t pageIndex) const;
    void insertPage(int64_t pageIndex, std::vector<std::vector<CellValue>> rows);
    void applyInitialPage(QueryPage&& page, uint64_t reqGen);
    void requestExactRowCount(uint64_t reqGen, const std::string& sqlStd);
    void schedulePageFetch(int64_t pageIndex) const;
    void dispatchQueuedFetches();
    void requestPageFromEngine(int64_t pageIndex, bool isInitial);

    [[nodiscard]] const FormattedPageSlot* lookupSlotForRow(int row, size_t& outLocalRow) const;
    [[nodiscard]] bool sameSchemaAsCurrent(const std::vector<ColumnSchema>& incoming) const noexcept;
    [[nodiscard]] bool isCellChangedInDiff(int row, int col) const;
    [[nodiscard]] DiffRowKind diffKindForRow(int row) const;
    [[nodiscard]] QString diffStatusForRow(int row) const;
    [[nodiscard]] int rollupLevelForRow(int row) const;
    [[nodiscard]] bool matchesSearch(const CellValue& cell) const;
    [[nodiscard]] bool matchesHoverHighlight(int row) const;
    [[nodiscard]] double computeInlineBarRatio(int col, const CachedCellDisplay& cached,
                                               const ColumnSchema& schema) const noexcept;
    [[nodiscard]] QString formatDisplayValue(const CellValue& cell,
                                             const ColumnSchema& schema) const;
    void emitHoverChanged(int firstVisRow, int lastVisRow);

    IQueryEngine* engine_ = nullptr;
    std::unique_ptr<UiChannelScope> scope_;

    QString current_sql_;
    QString group_key_;
    uint64_t generation_ = 0;
    uint32_t format_epoch_ = 1;
    bool revalidating_ = false;
    bool total_rows_approx_ = false;

    bool is_static_ = false;
    std::vector<ColumnSchema> columns_;
    std::vector<QString> header_qnames_;
    std::vector<std::string> diff_base_names_;
    mutable FormattedPageSlot static_slot_;
    int64_t total_rows_ = 0;

    mutable std::unordered_map<int64_t, FormattedPageSlot> page_cache_;
    mutable std::list<int64_t> lru_order_;
    mutable std::unordered_set<int64_t> pending_pages_;
    mutable std::vector<int64_t> queued_fetch_pages_;
    mutable bool fetch_dispatch_scheduled_ = false;

    // Live-Preview zero-copy bookmark
    bool preview_active_ = false;
    std::unique_ptr<CommittedBookmark> committed_bookmark_;

    QueryHandle initial_handle_;
    QueryHandle count_handle_;
    std::vector<QueryHandle> active_handles_;

    bool thousand_sep_ = true;
    bool diff_highlight_mode_ = false;
    bool diff_merged_mode_ = true;
    bool inline_data_bars_ = true;

    // 特殊辅助列下标与成对映射（-1 表示不存在）
    int rollup_level_col_ = -1;
    int diff_status_col_ = -1;
    int changed_cols_col_ = -1;
    std::vector<int> old_to_new_col_;
    std::vector<bool> is_old_diff_col_;
    std::vector<bool> is_new_diff_col_;

    // 行内数值比例条极值与唯一数门槛（distinct > 2）缓存
    std::vector<double> col_max_abs_;
    std::vector<bool> col_max_abs_global_;
    std::vector<std::array<double, 3>> col_sample_distinct_;
    std::vector<uint8_t> col_sample_distinct_count_;
    std::vector<int64_t> col_profile_distinct_;

    // 0ms 跨视图悬停联动高亮状态
    int hover_highlight_col_ = -1;
    QString hover_highlight_col_name_;
    QString hover_highlight_val_;
    std::string hover_highlight_val_utf8_;
    bool hover_highlight_is_null_ = false;

    // 查找高亮状态
    QString search_query_;
    bool search_case_sensitive_ = false;
    int search_current_row_ = -1;
    int search_current_col_ = -1;
};

// Swiss 宣纸账簿单元格绘制器（零 QVariant 热路径、缓存 QFontMetrics、HiDPI 像素对齐）
class GridCellDelegate final : public QStyledItemDelegate {
    Q_OBJECT

public:
    static constexpr int kRowHeight = 32;

    explicit GridCellDelegate(QObject* parent = nullptr);

    void setDiffHighlightMode(bool enabled) noexcept { diff_highlight_mode_ = enabled; }
    [[nodiscard]] bool diffHighlightMode() const noexcept { return diff_highlight_mode_; }

    void setDiffMergedMode(bool merged) noexcept { diff_merged_mode_ = merged; }
    [[nodiscard]] bool diffMergedMode() const noexcept { return diff_merged_mode_; }

    void setHoveredRow(int row) noexcept { hovered_row_ = row; }
    [[nodiscard]] int hoveredRow() const noexcept { return hovered_row_; }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const override;

private:
    void refreshFontCache();

    bool diff_highlight_mode_ = false;
    bool diff_merged_mode_ = true;
    int hovered_row_ = -1;

    // Cached fonts & metrics (eliminates 300+ QFontMetrics constructions per frame!)
    QFont uiFont_;
    QFont uiSemiFont_;
    QFont monoFont_;
    QFont monoSemiFont_;
    QFont captionFont_;
    QFont captionBoldFont_;
    QFont mono12Font_;
    QFont mono12BoldFont_;
    QFont nullFont_;

    QFontMetrics uiFm_;
    QFontMetrics uiSemiFm_;
    QFontMetrics monoFm_;
    QFontMetrics monoSemiFm_;
    QFontMetrics captionFm_;
    QFontMetrics captionBoldFm_;
    QFontMetrics mono12Fm_;
    QFontMetrics mono12BoldFm_;
    QFontMetrics nullFm_;
    int nullPillWidth_ = 38;
};

} // namespace aurry::ui
