#pragma once

#include "core/interfaces.hpp"
#include "core/types.hpp"

#include <QAbstractTableModel>
#include <QStyledItemDelegate>
#include <QString>

#include <array>
#include <cstdint>
#include <list>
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

// 高性能滑动窗口 LRU 虚拟分页数据模型（恒定内存支持 10M-100M+ 行）
class VirtualTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    static constexpr int64_t kPageSize = 256;
    static constexpr size_t kMaxCachedPages = 32;

    explicit VirtualTableModel(IQueryEngine* engine, QObject* parent = nullptr);
    ~VirtualTableModel() override;

    void setQuery(const QString& sql, const QString& groupKey = {});
    void setStaticResult(const QueryResultTable& result);
    void clear();

    void setThousandSeparatorEnabled(bool enabled);
    [[nodiscard]] bool thousandSeparatorEnabled() const noexcept { return thousand_sep_; }

    void setDiffHighlightMode(bool enabled);
    [[nodiscard]] bool diffHighlightMode() const noexcept { return diff_highlight_mode_; }

    void setDiffMergedMode(bool merged);
    [[nodiscard]] bool diffMergedMode() const noexcept { return diff_merged_mode_; }

    void setInlineDataBarsEnabled(bool enabled);
    [[nodiscard]] bool inlineDataBarsEnabled() const noexcept { return inline_data_bars_; }
    void setColumnDistinctCounts(const std::unordered_map<std::string, int64_t>& counts);

    // 0ms client-side cross-brushing highlight
    void setHoverHighlight(const QString& column, const QString& value, bool isNull = false);
    void clearHoverHighlight();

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

    // 遍历所有当前可访问的静态行或缓存页行进行本地搜索
    [[nodiscard]] std::vector<std::pair<int, int>> findMatches(const QString& query,
                                                               bool caseSensitive,
                                                               int maxMatches = 2000) const;

signals:
    void queryStarted();
    void queryFinished(int64_t totalRows, int colCount, double elapsedMs);
    void queryFailed(const QString& errorMessage);

private:
    struct CachedPage {
        std::vector<std::vector<CellValue>> rows;
        std::list<int64_t>::iterator lru_it;
    };

    void cancelActiveRequests();
    void detectSpecialColumns();
    void updateNumericExtentsFromRows(const std::vector<std::vector<CellValue>>& rows);
    void touchPage(int64_t pageIndex) const;
    void insertPage(int64_t pageIndex, std::vector<std::vector<CellValue>> rows);
    void schedulePageFetch(int64_t pageIndex) const;
    void dispatchQueuedFetches();
    void requestPageFromEngine(int64_t pageIndex, bool isInitial);
    [[nodiscard]] bool isCellChangedInDiff(int row, int col) const;
    [[nodiscard]] QString diffStatusForRow(int row) const;
    [[nodiscard]] int rollupLevelForRow(int row) const;
    [[nodiscard]] bool matchesSearch(const CellValue& cell) const;
    [[nodiscard]] bool matchesHoverHighlight(int row) const;
    [[nodiscard]] QString formatDisplayValue(const CellValue& cell,
                                             const ColumnSchema& schema) const;

    IQueryEngine* engine_ = nullptr;
    QString current_sql_;
    QString group_key_;
    uint64_t generation_ = 0;

    bool is_static_ = false;
    std::vector<ColumnSchema> columns_;
    std::vector<std::vector<CellValue>> static_rows_;
    int64_t total_rows_ = 0;

    mutable std::unordered_map<int64_t, CachedPage> page_cache_;
    mutable std::list<int64_t> lru_order_;
    mutable std::unordered_set<int64_t> pending_pages_;
    mutable std::vector<int64_t> queued_fetch_pages_;
    mutable bool fetch_dispatch_scheduled_ = false;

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
    std::vector<std::array<double, 3>> col_sample_distinct_;
    std::vector<uint8_t> col_sample_distinct_count_;
    std::vector<int64_t> col_profile_distinct_;

    // 0ms 跨视图悬停联动高亮状态
    int hover_highlight_col_ = -1;
    QString hover_highlight_col_name_;
    QString hover_highlight_val_;
    bool hover_highlight_is_null_ = false;

    // 查找高亮状态
    QString search_query_;
    bool search_case_sensitive_ = false;
    int search_current_row_ = -1;
    int search_current_col_ = -1;
};

// Swiss 宣纸账簿单元格绘制器（32px 行高、无斑马纹、无纵线、轻墨数值比例条、编辑级表对比）
class GridCellDelegate : public QStyledItemDelegate {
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
    bool diff_highlight_mode_ = false;
    bool diff_merged_mode_ = true;
    int hovered_row_ = -1;
};

} // namespace aurry::ui
