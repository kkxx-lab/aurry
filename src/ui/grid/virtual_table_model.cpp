#include "ui/grid/virtual_table_model.hpp"

#include "core/compiler_hints.hpp"
#include "core/sql_utils.hpp"
#include "ui/common/fast_format.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

namespace aurry::ui {

using namespace Qt::StringLiterals;

namespace {

constexpr int kMaxDisplayTextChars = 280;
constexpr std::string_view kOldPrefix = "旧__";
constexpr std::string_view kNewPrefix = "新__";

std::string extractDiffBase(std::string_view colName) {
    if (colName.starts_with(kOldPrefix)) {
        return std::string(colName.substr(kOldPrefix.size()));
    }
    if (colName.starts_with(kNewPrefix)) {
        return std::string(colName.substr(kNewPrefix.size()));
    }
    return {};
}

bool csvContainsToken(std::string_view csv, std::string_view token) noexcept {
    if (csv.empty() || token.empty()) return false;
    size_t pos = 0;
    while (pos <= csv.size()) {
        const size_t comma = csv.find(',', pos);
        const size_t end = (comma == std::string_view::npos) ? csv.size() : comma;
        std::string_view part = csv.substr(pos, end - pos);
        while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) part.remove_suffix(1);
        if (part == token) return true;
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return false;
}

DiffRowKind classifyDiffStatusUtf8(std::string_view sv) noexcept {
    if (sv == "新增") return DiffRowKind::Added;
    if (sv == "删除") return DiffRowKind::Removed;
    if (sv == "变更") return DiffRowKind::Changed;
    if (sv == "一致") return DiffRowKind::Unchanged;
    return DiffRowKind::None;
}

QString diffKindToQString(DiffRowKind kind) {
    switch (kind) {
        case DiffRowKind::Added: return u"新增"_s;
        case DiffRowKind::Removed: return u"删除"_s;
        case DiffRowKind::Changed: return u"变更"_s;
        case DiffRowKind::Unchanged: return u"一致"_s;
        case DiffRowKind::None: return {};
    }
    return {};
}

bool isNumericTextColumn(const ColumnSchema& schema) noexcept {
    return is_numeric_category(schema.category) && !schema.is_code_like;
}

bool usesMonoFontForColumn(const ColumnSchema& schema) noexcept {
    return is_numeric_category(schema.category) || schema.is_code_like ||
           schema.category == LogicalCategory::Date ||
           schema.category == LogicalCategory::Timestamp;
}

int alignmentForColumn(const ColumnSchema& schema) noexcept {
    if (isNumericTextColumn(schema)) {
        return int(Qt::AlignRight | Qt::AlignVCenter);
    }
    if (schema.category == LogicalCategory::Boolean) {
        return int(Qt::AlignCenter);
    }
    return int(Qt::AlignLeft | Qt::AlignVCenter);
}

void drawNullPill(QPainter* painter, const QRect& contentRect, int align,
                  const QFont& nullFont, int pillW, const ThemePalette& p, bool isDark) {
    painter->setFont(nullFont);
    constexpr int pillH = 18;
    int pillX = contentRect.left();
    if (align & Qt::AlignRight) {
        pillX = contentRect.right() - pillW;
    } else if (align & Qt::AlignHCenter) {
        pillX = contentRect.center().x() - pillW / 2;
    }
    pillX = std::max(contentRect.left(), pillX);
    const QRect pillRect(pillX, contentRect.center().y() - pillH / 2,
                         std::min(pillW, contentRect.width()), pillH);

    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    QColor pillBg = p.text_primary;
    pillBg.setAlphaF(isDark ? 0.07 : 0.05);
    painter->setBrush(pillBg);
    painter->drawRoundedRect(pillRect, 4.0, 4.0);

    QColor pillFg = p.text_primary;
    pillFg.setAlphaF(0.48);
    painter->setPen(pillFg);
    painter->drawText(pillRect, Qt::AlignCenter, u"NULL"_s);
}

} // namespace

// ============================================================================
// VirtualTableModel — Zero-Flicker SWR Double-Buffered + Pre-Decoded 2D Page Cache
// ============================================================================

VirtualTableModel::VirtualTableModel(IQueryEngine* engine, QObject* parent)
    : QAbstractTableModel(parent),
      engine_(engine),
      scope_(std::make_unique<UiChannelScope>(
          this, engine,
          "grid_" + std::to_string(reinterpret_cast<uintptr_t>(this)))) {}

VirtualTableModel::~VirtualTableModel() {
    cancelActiveRequests();
}

void VirtualTableModel::cancelActiveRequests() {
    initial_handle_.cancel();
    initial_handle_ = {};
    count_handle_.cancel();
    count_handle_ = {};
    for (const auto& h : active_handles_) {
        h.cancel();
    }
    active_handles_.clear();
    if (scope_) {
        scope_->cancelAll();
    }
    if (engine_ && !group_key_.isEmpty()) {
        const std::string base = group_key_.toStdString();
        engine_->cancel_prefix(base + ":");
    }
}

void VirtualTableModel::setRevalidating(bool active) {
    if (revalidating_ == active) return;
    revalidating_ = active;
    emit revalidatingChanged(revalidating_);
}

void VirtualTableModel::setQuery(const QString& sql, const QString& groupKey) {
    startQueryInternal(sql, groupKey, /*isPreview=*/false);
}

void VirtualTableModel::setPreviewQuery(const QString& sql, const QString& groupKey) {
    if (!preview_active_) {
        beginPreviewSession();
    }
    startQueryInternal(sql, groupKey, /*isPreview=*/true);
}

void VirtualTableModel::startQueryInternal(const QString& sql, const QString& groupKey,
                                           bool isPreview) {
    cancelActiveRequests();
    ++generation_;

    pending_pages_.clear();
    queued_fetch_pages_.clear();
    fetch_dispatch_scheduled_ = false;
    if (!isPreview) {
        clearSearchState();
    }

    current_sql_ = sql;
    group_key_ = groupKey.isEmpty()
                     ? QStringLiteral("grid_%1").arg(reinterpret_cast<quintptr>(this), 0, 16)
                     : groupKey;
    if (scope_) {
        scope_->setPrefix(group_key_.toStdString());
    }

    if (!engine_ || current_sql_.trimmed().isEmpty()) {
        is_static_ = false;
        static_slot_ = FormattedPageSlot{};
        page_cache_.clear();
        lru_order_.clear();
        total_rows_approx_ = false;
        setRevalidating(false);

        beginResetModel();
        columns_.clear();
        header_qnames_.clear();
        diff_base_names_.clear();
        total_rows_ = 0;
        col_max_abs_.clear();
        col_max_abs_global_.clear();
        col_sample_distinct_.clear();
        col_sample_distinct_count_.clear();
        col_profile_distinct_.clear();
        detectSpecialColumns();
        endResetModel();
        return;
    }

    // Stale-While-Revalidate (ZERO white flash!):
    // Keep existing columns_ + cached Page 0 visible while Page 0 of the new query arrives!
    // Only mark revalidating_ = true; swap atomically in applyInitialPage().
    setRevalidating(true);
    emit queryStarted();
    requestPageFromEngine(0, /*isInitial=*/true);
}

void VirtualTableModel::setStaticResult(const QueryResultTable& result) {
    cancelActiveRequests();
    ++generation_;
    setRevalidating(false);
    total_rows_approx_ = false;

    is_static_ = true;
    current_sql_.clear();
    page_cache_.clear();
    lru_order_.clear();
    pending_pages_.clear();
    queued_fetch_pages_.clear();
    fetch_dispatch_scheduled_ = false;
    clearSearchState();

    beginResetModel();
    columns_ = result.columns;
    static_slot_ = FormattedPageSlot{};
    static_slot_.rows = result.rows;
    total_rows_ = static_cast<int64_t>(static_slot_.rows.size());
    col_max_abs_.assign(columns_.size(), 0.0);
    col_max_abs_global_.assign(columns_.size(), false);
    col_sample_distinct_.assign(columns_.size(), std::array<double, 3>{0.0, 0.0, 0.0});
    col_sample_distinct_count_.assign(columns_.size(), 0);
    col_profile_distinct_.assign(columns_.size(), -1);
    detectSpecialColumns();
    updateNumericExtentsFromRows(static_slot_.rows);
    rebuildSlotFormatting(static_slot_);
    endResetModel();

    emit queryFinished(total_rows_, static_cast<int>(columns_.size()), result.elapsed_ms);
}

void VirtualTableModel::clear() {
    cancelActiveRequests();
    ++generation_;
    setRevalidating(false);
    total_rows_approx_ = false;
    preview_active_ = false;
    committed_bookmark_.reset();

    is_static_ = false;
    current_sql_.clear();
    static_slot_ = FormattedPageSlot{};
    page_cache_.clear();
    lru_order_.clear();
    pending_pages_.clear();
    queued_fetch_pages_.clear();
    fetch_dispatch_scheduled_ = false;
    clearSearchState();
    clearHoverHighlight();

    beginResetModel();
    columns_.clear();
    header_qnames_.clear();
    diff_base_names_.clear();
    total_rows_ = 0;
    col_max_abs_.clear();
    col_max_abs_global_.clear();
    col_sample_distinct_.clear();
    col_sample_distinct_count_.clear();
    col_profile_distinct_.clear();
    detectSpecialColumns();
    endResetModel();
}

void VirtualTableModel::beginPreviewSession() {
    auto bm = std::make_unique<CommittedBookmark>();
    bm->sql = current_sql_;
    bm->group_key = group_key_;
    bm->is_static = is_static_;
    bm->columns = columns_;
    bm->total_rows = total_rows_;
    bm->total_rows_approx = total_rows_approx_;
    bm->col_max_abs = col_max_abs_;
    bm->col_max_abs_global = col_max_abs_global_;
    bm->col_sample_distinct = col_sample_distinct_;
    bm->col_sample_distinct_count = col_sample_distinct_count_;
    bm->col_profile_distinct = col_profile_distinct_;

    if (is_static_) {
        auto copySlot = std::make_shared<FormattedPageSlot>();
        copySlot->rows = static_slot_.rows;
        copySlot->cells = static_slot_.cells;
        copySlot->row_diff_kind = static_slot_.row_diff_kind;
        copySlot->row_rollup_level = static_slot_.row_rollup_level;
        copySlot->col_count = static_slot_.col_count;
        copySlot->format_epoch = static_slot_.format_epoch;
        bm->static_slot = std::move(copySlot);
    } else if (auto it = page_cache_.find(0); it != page_cache_.end()) {
        auto copySlot = std::make_shared<FormattedPageSlot>();
        copySlot->rows = it->second.rows;
        copySlot->cells = it->second.cells;
        copySlot->row_diff_kind = it->second.row_diff_kind;
        copySlot->row_rollup_level = it->second.row_rollup_level;
        copySlot->col_count = it->second.col_count;
        copySlot->format_epoch = it->second.format_epoch;
        bm->page0_slot = std::move(copySlot);
    }

    committed_bookmark_ = std::move(bm);
    preview_active_ = true;
}

void VirtualTableModel::commitPreview() {
    preview_active_ = false;
    committed_bookmark_.reset();
}

void VirtualTableModel::revertPreview() {
    if (!preview_active_) return;
    preview_active_ = false;
    if (!committed_bookmark_) return;

    cancelActiveRequests();
    ++generation_;
    setRevalidating(false);

    auto bm = std::move(committed_bookmark_);
    pending_pages_.clear();
    queued_fetch_pages_.clear();
    fetch_dispatch_scheduled_ = false;

    const bool sameCols = sameSchemaAsCurrent(bm->columns);
    const int oldRows = rowCount();

    current_sql_ = std::move(bm->sql);
    group_key_ = std::move(bm->group_key);
    if (scope_) {
        scope_->setPrefix(group_key_.toStdString());
    }
    is_static_ = bm->is_static;
    total_rows_approx_ = bm->total_rows_approx;

    if (sameCols && !columns_.empty()) {
        const int newRows = static_cast<int>(
            std::min<int64_t>(bm->total_rows, static_cast<int64_t>(std::numeric_limits<int>::max())));
        if (newRows < oldRows) {
            beginRemoveRows(QModelIndex(), newRows, oldRows - 1);
            total_rows_ = bm->total_rows;
            endRemoveRows();
        } else if (newRows > oldRows) {
            beginInsertRows(QModelIndex(), oldRows, newRows - 1);
            total_rows_ = bm->total_rows;
            endInsertRows();
        } else {
            total_rows_ = bm->total_rows;
        }
        page_cache_.clear();
        lru_order_.clear();
        col_max_abs_ = std::move(bm->col_max_abs);
        col_max_abs_global_ = std::move(bm->col_max_abs_global);
        col_sample_distinct_ = std::move(bm->col_sample_distinct);
        col_sample_distinct_count_ = std::move(bm->col_sample_distinct_count);
        col_profile_distinct_ = std::move(bm->col_profile_distinct);
        if (is_static_ && bm->static_slot) {
            static_slot_ = std::move(*bm->static_slot);
            ensureSlotFormatCurrent(static_slot_);
        } else if (bm->page0_slot) {
            lru_order_.push_front(0);
            bm->page0_slot->lru_it = lru_order_.begin();
            ensureSlotFormatCurrent(*bm->page0_slot);
            page_cache_.emplace(0, std::move(*bm->page0_slot));
        }
        if (rowCount() > 0 && columnCount() > 0) {
            const int visEnd = std::min(rowCount() - 1, static_cast<int>(kPageSize - 1));
            emit dataChanged(index(0, 0), index(visEnd, columnCount() - 1));
        }
    } else {
        beginResetModel();
        columns_ = std::move(bm->columns);
        total_rows_ = bm->total_rows;
        page_cache_.clear();
        lru_order_.clear();
        static_slot_ = FormattedPageSlot{};
        col_max_abs_ = std::move(bm->col_max_abs);
        col_max_abs_global_ = std::move(bm->col_max_abs_global);
        col_sample_distinct_ = std::move(bm->col_sample_distinct);
        col_sample_distinct_count_ = std::move(bm->col_sample_distinct_count);
        col_profile_distinct_ = std::move(bm->col_profile_distinct);
        detectSpecialColumns();
        if (is_static_ && bm->static_slot) {
            static_slot_ = std::move(*bm->static_slot);
            ensureSlotFormatCurrent(static_slot_);
        } else if (bm->page0_slot) {
            lru_order_.push_front(0);
            bm->page0_slot->lru_it = lru_order_.begin();
            ensureSlotFormatCurrent(*bm->page0_slot);
            page_cache_.emplace(0, std::move(*bm->page0_slot));
        }
        endResetModel();
    }
}

void VirtualTableModel::notifyViewportRows(int firstVisibleRow, int lastVisibleRow,
                                           int scrollDirection) {
    if (!engine_ || is_static_ || current_sql_.isEmpty() || total_rows_ <= 0) return;
    const int maxRow = rowCount() - 1;
    if (maxRow < 0) return;

    const int rFirst = std::clamp(firstVisibleRow, 0, maxRow);
    const int rLast = std::clamp(std::max(rFirst, lastVisibleRow), 0, maxRow);
    const int64_t pFirst = static_cast<int64_t>(rFirst) / kPageSize;
    const int64_t pLast = static_cast<int64_t>(rLast) / kPageSize;
    const int64_t maxPage = (total_rows_ - 1) / kPageSize;

    for (int64_t p = pFirst; p <= pLast; ++p) {
        schedulePageFetch(p);
    }
    // Predictive directional 1-page lookahead
    if (scrollDirection >= 0 && pLast + 1 <= maxPage) {
        schedulePageFetch(pLast + 1);
    } else if (scrollDirection < 0 && pFirst - 1 >= 0) {
        schedulePageFetch(pFirst - 1);
    }
}

void VirtualTableModel::setThousandSeparatorEnabled(bool enabled) {
    if (thousand_sep_ == enabled) return;
    thousand_sep_ = enabled;
    ++format_epoch_;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {Qt::DisplayRole});
    }
}

void VirtualTableModel::setDiffHighlightMode(bool enabled) {
    if (diff_highlight_mode_ == enabled) return;
    diff_highlight_mode_ = enabled;
    ++format_epoch_;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    }
}

void VirtualTableModel::setDiffMergedMode(bool merged) {
    if (diff_merged_mode_ == merged) return;
    diff_merged_mode_ = merged;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    }
}

void VirtualTableModel::setInlineDataBarsEnabled(bool enabled) {
    if (inline_data_bars_ == enabled) return;
    inline_data_bars_ = enabled;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::InlineBarRatioRole});
    }
}

void VirtualTableModel::setColumnDistinctCounts(
    const std::unordered_map<std::string, int64_t>& counts) {
    col_profile_distinct_.assign(columns_.size(), -1);
    for (size_t c = 0; c < columns_.size(); ++c) {
        if (auto it = counts.find(columns_[c].name); it != counts.end()) {
            col_profile_distinct_[c] = it->second;
        }
    }
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::InlineBarRatioRole});
    }
}

void VirtualTableModel::setColumnGlobalMaxAbs(
    const std::unordered_map<std::string, double>& maxAbsByCol) {
    if (col_max_abs_.size() != columns_.size()) {
        col_max_abs_.assign(columns_.size(), 0.0);
    }
    if (col_max_abs_global_.size() != columns_.size()) {
        col_max_abs_global_.assign(columns_.size(), false);
    }
    bool changed = false;
    for (size_t c = 0; c < columns_.size(); ++c) {
        if (auto it = maxAbsByCol.find(columns_[c].name); it != maxAbsByCol.end()) {
            if (std::isfinite(it->second) && it->second >= 0.0) {
                if (!col_max_abs_global_[c] || std::abs(col_max_abs_[c] - it->second) > 1e-12) {
                    col_max_abs_[c] = it->second;
                    col_max_abs_global_[c] = true;
                    changed = true;
                }
            }
        }
    }
    if (changed && rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::InlineBarRatioRole});
    }
}

void VirtualTableModel::emitHoverChanged(int firstVisRow, int lastVisRow) {
    const int rc = rowCount();
    const int cc = columnCount();
    if (rc <= 0 || cc <= 0) return;
    int r0 = 0;
    int r1 = rc - 1;
    if (firstVisRow >= 0 && lastVisRow >= firstVisRow) {
        r0 = std::clamp(firstVisRow, 0, rc - 1);
        r1 = std::clamp(lastVisRow, r0, rc - 1);
    }
    emit dataChanged(index(r0, 0), index(r1, cc - 1), {GridRoles::IsHoverHighlightedRole});
}

void VirtualTableModel::setHoverHighlight(const QString& column, const QString& value,
                                          bool isNull, int firstVisRow, int lastVisRow) {
    hover_highlight_col_name_ = column;
    hover_highlight_val_ = value;
    hover_highlight_val_utf8_ = value.toUtf8().toStdString();
    hover_highlight_is_null_ = isNull;
    hover_highlight_col_ = -1;

    if (!column.isEmpty()) {
        const std::string colStd = column.toStdString();
        for (int i = 0; i < static_cast<int>(columns_.size()); ++i) {
            if (columns_[static_cast<size_t>(i)].name == colStd) {
                hover_highlight_col_ = i;
                break;
            }
        }
    }
    emitHoverChanged(firstVisRow, lastVisRow);
}

void VirtualTableModel::clearHoverHighlight(int firstVisRow, int lastVisRow) {
    if (hover_highlight_col_ < 0 && hover_highlight_col_name_.isEmpty()) return;
    hover_highlight_col_ = -1;
    hover_highlight_col_name_.clear();
    hover_highlight_val_.clear();
    hover_highlight_val_utf8_.clear();
    hover_highlight_is_null_ = false;
    emitHoverChanged(firstVisRow, lastVisRow);
}

void VirtualTableModel::setSearchState(const QString& query, bool caseSensitive,
                                       int currentRow, int currentCol) {
    search_query_ = query;
    search_case_sensitive_ = caseSensitive;
    search_current_row_ = currentRow;
    search_current_col_ = currentCol;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::IsSearchMatchRole, GridRoles::IsCurrentSearchMatchRole});
    }
}

void VirtualTableModel::clearSearchState() {
    const bool hadSearch = !search_query_.isEmpty();
    search_query_.clear();
    search_current_row_ = -1;
    search_current_col_ = -1;
    if (hadSearch && rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::IsSearchMatchRole, GridRoles::IsCurrentSearchMatchRole});
    }
}

void VirtualTableModel::detectSpecialColumns() {
    rollup_level_col_ = -1;
    diff_status_col_ = -1;
    changed_cols_col_ = -1;
    hover_highlight_col_ = -1;

    const size_t n = columns_.size();
    header_qnames_.clear();
    header_qnames_.reserve(n);
    diff_base_names_.clear();
    diff_base_names_.reserve(n);

    old_to_new_col_.assign(n, -1);
    is_old_diff_col_.assign(n, false);
    is_new_diff_col_.assign(n, false);

    const std::string hoverColStd =
        hover_highlight_col_name_.isEmpty() ? std::string{} : hover_highlight_col_name_.toStdString();

    StringMap<int> newColByBase;
    for (int i = 0; i < static_cast<int>(n); ++i) {
        const auto& name = columns_[static_cast<size_t>(i)].name;
        header_qnames_.push_back(utf8ToQString(name));
        diff_base_names_.push_back(extractDiffBase(name));

        if (name == "_rollup_level") rollup_level_col_ = i;
        else if (name == "_diff_status") diff_status_col_ = i;
        else if (name == "_changed_cols") changed_cols_col_ = i;

        if (!hoverColStd.empty() && name == hoverColStd) {
            hover_highlight_col_ = i;
        }
        if (name.starts_with(kOldPrefix)) {
            is_old_diff_col_[static_cast<size_t>(i)] = true;
        } else if (name.starts_with(kNewPrefix)) {
            is_new_diff_col_[static_cast<size_t>(i)] = true;
            newColByBase.emplace(diff_base_names_.back(), i);
        }
    }

    for (int i = 0; i < static_cast<int>(n); ++i) {
        if (!is_old_diff_col_[static_cast<size_t>(i)]) continue;
        const auto& base = diff_base_names_[static_cast<size_t>(i)];
        if (auto it = newColByBase.find(std::string_view(base)); it != newColByBase.end()) {
            old_to_new_col_[static_cast<size_t>(i)] = it->second;
        }
    }
}

void VirtualTableModel::updateNumericExtentsFromRows(
    const std::vector<std::vector<CellValue>>& rows) {
    const size_t colCount = columns_.size();
    if (col_max_abs_.size() != colCount) {
        col_max_abs_.assign(colCount, 0.0);
    }
    if (col_max_abs_global_.size() != colCount) {
        col_max_abs_global_.assign(colCount, false);
    }
    if (col_sample_distinct_.size() != colCount) {
        col_sample_distinct_.assign(colCount, std::array<double, 3>{0.0, 0.0, 0.0});
        col_sample_distinct_count_.assign(colCount, 0);
    }
    const size_t limitRows = std::min<size_t>(rows.size(), 512);
    for (size_t r = 0; r < limitRows; ++r) {
        const auto& row = rows[r];
        const size_t cLim = std::min(colCount, row.size());
        for (size_t c = 0; c < cLim; ++c) {
            const auto& schema = columns_[c];
            if (!isNumericTextColumn(schema)) continue;
            if (auto v = parseNumericCellFast(row[c], schema)) {
                if (!col_max_abs_global_[c]) {
                    col_max_abs_[c] = std::max(col_max_abs_[c], std::abs(*v));
                }
                uint8_t& dcnt = col_sample_distinct_count_[c];
                if (dcnt < 3) {
                    bool seen = false;
                    for (uint8_t k = 0; k < dcnt; ++k) {
                        if (std::abs(col_sample_distinct_[c][k] - *v) <= 1e-12) {
                            seen = true;
                            break;
                        }
                    }
                    if (!seen) {
                        col_sample_distinct_[c][dcnt++] = *v;
                    }
                }
            }
        }
    }
}

void VirtualTableModel::rebuildSlotFormatting(FormattedPageSlot& slot) const {
    const size_t rowCnt = slot.rows.size();
    const size_t colCnt = columns_.size();
    slot.col_count = colCnt;
    slot.format_epoch = format_epoch_;
    slot.cells.assign(rowCnt * colCnt, CachedCellDisplay{});
    slot.row_diff_kind.assign(rowCnt, DiffRowKind::None);
    slot.row_rollup_level.assign(rowCnt, 0);

    if (rowCnt == 0 || colCnt == 0) return;

    for (size_t r = 0; r < rowCnt; ++r) {
        const auto& row = slot.rows[r];

        // Pre-parse per-row rollup level via std::from_chars (0 QString allocs!)
        if (rollup_level_col_ >= 0 && static_cast<size_t>(rollup_level_col_) < row.size()) {
            const auto& rc = row[static_cast<size_t>(rollup_level_col_)];
            if (!rc.is_null) {
                if (rc.numeric_hint.has_value()) {
                    slot.row_rollup_level[r] = static_cast<int8_t>(std::clamp(
                        static_cast<int>(*rc.numeric_hint), 0, 127));
                } else if (auto parsed = parse_int64_ascii(rc.text)) {
                    slot.row_rollup_level[r] = static_cast<int8_t>(std::clamp<int64_t>(*parsed, 0, 127));
                }
            }
        }

        // Pre-classify per-row diff status once
        DiffRowKind dKind = DiffRowKind::None;
        std::string_view changedCsv;
        if (diff_status_col_ >= 0 && static_cast<size_t>(diff_status_col_) < row.size()) {
            const auto& dc = row[static_cast<size_t>(diff_status_col_)];
            if (!dc.is_null) {
                dKind = classifyDiffStatusUtf8(dc.text);
                slot.row_diff_kind[r] = dKind;
            }
        }
        if (dKind == DiffRowKind::Changed && changed_cols_col_ >= 0 &&
            static_cast<size_t>(changed_cols_col_) < row.size()) {
            const auto& cc = row[static_cast<size_t>(changed_cols_col_)];
            if (!cc.is_null) {
                changedCsv = cc.text;
            }
        }

        const size_t cLim = std::min(colCnt, row.size());
        for (size_t c = 0; c < cLim; ++c) {
            const auto& cell = row[c];
            const auto& schema = columns_[c];
            CachedCellDisplay& dst = slot[r, c];

            uint8_t flags = 0;
            if (cell.is_null) {
                flags |= CachedCellDisplay::kFlagNull;
                dst.display.clear();
            } else {
                dst.display = formatDisplayValue(cell, schema);
                if (auto num = parseNumericCellFast(cell, schema)) {
                    dst.numeric_val = *num;
                    flags |= CachedCellDisplay::kFlagHasNumeric;
                    if (*num < 0.0) {
                        flags |= CachedCellDisplay::kFlagNegative;
                    } else if (std::abs(*num) < 1e-12) {
                        flags |= CachedCellDisplay::kFlagZero;
                    }
                }
            }

            if (dKind == DiffRowKind::Changed && !changedCsv.empty() && !diff_base_names_[c].empty()) {
                if (csvContainsToken(changedCsv, diff_base_names_[c])) {
                    flags |= CachedCellDisplay::kFlagChangedInDiff;
                }
            }
            dst.flags = flags;
        }
    }
}

void VirtualTableModel::ensureSlotFormatCurrent(FormattedPageSlot& slot) const {
    if (slot.format_epoch != format_epoch_ || slot.col_count != columns_.size()) {
        rebuildSlotFormatting(slot);
    }
}

int VirtualTableModel::pairedNewColumnFor(int oldCol) const {
    if (oldCol < 0 || oldCol >= static_cast<int>(old_to_new_col_.size())) return -1;
    return old_to_new_col_[static_cast<size_t>(oldCol)];
}

bool VirtualTableModel::isOldDiffColumn(int col) const {
    if (col < 0 || col >= static_cast<int>(is_old_diff_col_.size())) return false;
    return is_old_diff_col_[static_cast<size_t>(col)];
}

bool VirtualTableModel::isNewDiffColumn(int col) const {
    if (col < 0 || col >= static_cast<int>(is_new_diff_col_.size())) return false;
    return is_new_diff_col_[static_cast<size_t>(col)];
}

bool VirtualTableModel::sameSchemaAsCurrent(const std::vector<ColumnSchema>& incoming) const noexcept {
    if (columns_.size() != incoming.size() || columns_.empty()) return false;
    for (size_t i = 0; i < columns_.size(); ++i) {
        if (columns_[i].name != incoming[i].name ||
            columns_[i].category != incoming[i].category ||
            columns_[i].is_code_like != incoming[i].is_code_like) {
            return false;
        }
    }
    return true;
}

int VirtualTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid() || total_rows_ <= 0) return 0;
    const int64_t clamped =
        std::min<int64_t>(total_rows_, static_cast<int64_t>(std::numeric_limits<int>::max()));
    return static_cast<int>(clamped);
}

int VirtualTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(columns_.size());
}

const VirtualTableModel::FormattedPageSlot* VirtualTableModel::lookupSlotForRow(
    int row, size_t& outLocalRow) const {
    if (row < 0 || static_cast<int64_t>(row) >= total_rows_) return nullptr;
    if (is_static_) {
        const auto r = static_cast<size_t>(row);
        if (r >= static_slot_.rows.size()) return nullptr;
        ensureSlotFormatCurrent(static_slot_);
        outLocalRow = r;
        return &static_slot_;
    }
    const int64_t pageIndex = static_cast<int64_t>(row) / kPageSize;
    auto it = page_cache_.find(pageIndex);
    if (it == page_cache_.end()) return nullptr;
    touchPage(pageIndex);
    const auto localRow = static_cast<size_t>(static_cast<int64_t>(row) % kPageSize);
    if (localRow >= it->second.rows.size()) return nullptr;
    ensureSlotFormatCurrent(it->second);
    outLocalRow = localRow;
    return &it->second;
}

const CellValue* VirtualTableModel::cellAt(int row, int col) const {
    if (row < 0 || col < 0 || col >= static_cast<int>(columns_.size()) ||
        static_cast<int64_t>(row) >= total_rows_) {
        return nullptr;
    }
    if (is_static_) {
        const auto r = static_cast<size_t>(row);
        const auto c = static_cast<size_t>(col);
        if (r >= static_slot_.rows.size() || c >= static_slot_.rows[r].size()) return nullptr;
        return &static_slot_.rows[r][c];
    }
    const int64_t pageIndex = static_cast<int64_t>(row) / kPageSize;
    const auto it = page_cache_.find(pageIndex);
    if (it == page_cache_.end()) {
        return nullptr;
    }
    touchPage(pageIndex);
    const auto localRow = static_cast<size_t>(static_cast<int64_t>(row) % kPageSize);
    if (localRow >= it->second.rows.size()) return nullptr;
    const auto& rVec = it->second.rows[localRow];
    if (static_cast<size_t>(col) >= rVec.size()) return nullptr;
    return &rVec[static_cast<size_t>(col)];
}

bool VirtualTableModel::isRowCached(int row) const {
    if (row < 0 || static_cast<int64_t>(row) >= total_rows_) return false;
    if (is_static_) return static_cast<size_t>(row) < static_slot_.rows.size();
    const int64_t pageIndex = static_cast<int64_t>(row) / kPageSize;
    return page_cache_.contains(pageIndex);
}

std::vector<std::pair<std::string, CellValue>> VirtualTableModel::rowValues(int row) const {
    std::vector<std::pair<std::string, CellValue>> out;
    if (row < 0 || static_cast<int64_t>(row) >= total_rows_) return out;
    out.reserve(columns_.size());
    for (int c = 0; c < static_cast<int>(columns_.size()); ++c) {
        const CellValue* cell = cellAt(row, c);
        out.emplace_back(columns_[static_cast<size_t>(c)].name,
                         cell ? *cell : CellValue::null_val());
    }
    return out;
}

bool VirtualTableModel::matchesSearch(const CellValue& cell) const {
    if (search_query_.isEmpty() || cell.is_null) return false;
    const QString text = utf8ToQString(cell.text);
    return text.contains(search_query_,
                         search_case_sensitive_ ? Qt::CaseSensitive : Qt::CaseInsensitive);
}

bool VirtualTableModel::matchesHoverHighlight(int row) const {
    if (hover_highlight_col_ < 0) return false;
    const CellValue* cell = cellAt(row, hover_highlight_col_);
    if (!cell) return false;
    if (hover_highlight_is_null_) return cell->is_null;
    if (cell->is_null) return false;
    // Direct UTF-8 byte equality — zero QString::fromUtf8 allocation per cell!
    return cell->text == hover_highlight_val_utf8_;
}

double VirtualTableModel::computeInlineBarRatio(int col, const CachedCellDisplay& cached,
                                                const ColumnSchema& schema) const noexcept {
    if (!inline_data_bars_ || diff_highlight_mode_ || cached.isNull() ||
        !cached.hasNumeric() || !isNumericTextColumn(schema)) {
        return -1.0;
    }
    const auto cIdx = static_cast<size_t>(col);
    const bool distinctGt2 =
        (cIdx < col_profile_distinct_.size() && col_profile_distinct_[cIdx] >= 0)
            ? (col_profile_distinct_[cIdx] > 2)
            : (cIdx < col_sample_distinct_count_.size() &&
               col_sample_distinct_count_[cIdx] > 2);
    if (!distinctGt2) return -1.0;
    if (cIdx >= col_max_abs_.size() || col_max_abs_[cIdx] <= 0.0) return -1.0;
    return std::clamp(std::abs(cached.numeric_val) / col_max_abs_[cIdx], 0.0, 1.0);
}

QString VirtualTableModel::formatDisplayValue(const CellValue& cell,
                                              const ColumnSchema& schema) const {
    if (cell.is_null) return {};
    if (thousand_sep_ && isNumericTextColumn(schema)) {
        return formatNumericTextGroupedQ(cell.text, true);
    }
    return compactCellPreviewQ(cell.text, kMaxDisplayTextChars);
}

std::vector<std::pair<int, int>> VirtualTableModel::findMatches(const QString& query,
                                                                bool caseSensitive,
                                                                int maxMatches) const {
    std::vector<std::pair<int, int>> matches;
    if (query.isEmpty() || columns_.empty() || total_rows_ <= 0) return matches;

    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const int colCount = static_cast<int>(columns_.size());

    auto scanSlot = [&](const FormattedPageSlot& slot, int64_t baseRow) -> bool {
        for (size_t lr = 0; lr < slot.rows.size(); ++lr) {
            const auto& row = slot.rows[lr];
            const int limitCol = std::min(colCount, static_cast<int>(row.size()));
            for (int c = 0; c < limitCol; ++c) {
                if (row[static_cast<size_t>(c)].is_null) continue;
                const auto& txt = row[static_cast<size_t>(c)].text;
                if (utf8ToQString(txt).contains(query, cs)) {
                    matches.emplace_back(static_cast<int>(baseRow + static_cast<int64_t>(lr)), c);
                    if (static_cast<int>(matches.size()) >= maxMatches) return true;
                }
            }
        }
        return false;
    };

    if (is_static_) {
        (void)scanSlot(static_slot_, 0);
        return matches;
    }

    std::vector<int64_t> pageIds;
    pageIds.reserve(page_cache_.size());
    for (const auto& [pid, _slot] : page_cache_) {
        (void)_slot;
        pageIds.push_back(pid);
    }
    std::sort(pageIds.begin(), pageIds.end());

    for (int64_t pid : pageIds) {
        if (scanSlot(page_cache_.at(pid), pid * kPageSize)) {
            return matches;
        }
    }
    return matches;
}

int VirtualTableModel::rollupLevelForRow(int row) const {
    size_t localRow = 0;
    if (const FormattedPageSlot* slot = lookupSlotForRow(row, localRow)) {
        if (localRow < slot->row_rollup_level.size()) {
            return slot->row_rollup_level[localRow];
        }
    }
    return 0;
}

DiffRowKind VirtualTableModel::diffKindForRow(int row) const {
    size_t localRow = 0;
    if (const FormattedPageSlot* slot = lookupSlotForRow(row, localRow)) {
        if (localRow < slot->row_diff_kind.size()) {
            return slot->row_diff_kind[localRow];
        }
    }
    return DiffRowKind::None;
}

QString VirtualTableModel::diffStatusForRow(int row) const {
    if (diff_status_col_ < 0) return {};
    const DiffRowKind kind = diffKindForRow(row);
    if (kind != DiffRowKind::None) return diffKindToQString(kind);
    const CellValue* c = cellAt(row, diff_status_col_);
    if (!c || c->is_null) return {};
    return utf8ToQString(c->text);
}

bool VirtualTableModel::isCellChangedInDiff(int row, int col) const {
    if (!diff_highlight_mode_ || changed_cols_col_ < 0 || col < 0 ||
        col >= static_cast<int>(columns_.size())) {
        return false;
    }
    size_t localRow = 0;
    if (const FormattedPageSlot* slot = lookupSlotForRow(row, localRow)) {
        if (slot->hasFormattedCells(localRow, static_cast<size_t>(col))) {
            return (*slot)[localRow, static_cast<size_t>(col)].isChangedInDiff();
        }
    }
    return false;
}

bool VirtualTableModel::fillCellPaintSnapshot(int row, int col, CellPaintSnapshot& out) const {
    if (row < 0 || col < 0 || col >= static_cast<int>(columns_.size()) ||
        static_cast<int64_t>(row) >= total_rows_) {
        return false;
    }

    const auto cIdx = static_cast<size_t>(col);
    const auto& schema = columns_[cIdx];
    out = CellPaintSnapshot{};
    out.category = schema.category;
    out.isCodeLike = schema.is_code_like;
    out.textAlignment = alignmentForColumn(schema);
    if (cIdx < header_qnames_.size()) {
        out.headerName = &header_qnames_[cIdx];
    }

    size_t localRow = 0;
    const FormattedPageSlot* slot = lookupSlotForRow(row, localRow);
    if (!slot) {
        if (!is_static_) {
            schedulePageFetch(static_cast<int64_t>(row) / kPageSize);
            out.isLoading = true;
            return true;
        }
        return false;
    }

    if (!slot->hasFormattedCells(localRow, cIdx)) {
        return false;
    }

    const CachedCellDisplay& cached = (*slot)[localRow, cIdx];
    out.displayText = &cached.display;
    out.isNull = cached.isNull();
    out.hasNumericVal = cached.hasNumeric();
    out.numericVal = cached.numeric_val;
    out.rollupLevel = (localRow < slot->row_rollup_level.size()) ? slot->row_rollup_level[localRow] : 0;
    out.diffKind =
        diff_highlight_mode_ && (localRow < slot->row_diff_kind.size())
            ? slot->row_diff_kind[localRow]
            : DiffRowKind::None;
    out.isChangedCell = diff_highlight_mode_ && cached.isChangedInDiff();
    out.inlineBarRatio = computeInlineBarRatio(col, cached, schema);

    if (!search_query_.isEmpty()) {
        const auto& rawRow = slot->rows[localRow];
        if (cIdx < rawRow.size()) {
            out.isSearchMatch = matchesSearch(rawRow[cIdx]);
            out.isCurrentSearchMatch = (row == search_current_row_ && col == search_current_col_);
        }
    }

    if (hover_highlight_col_ >= 0) {
        const auto& rawRow = slot->rows[localRow];
        const auto hCol = static_cast<size_t>(hover_highlight_col_);
        if (hCol < rawRow.size()) {
            const auto& hc = rawRow[hCol];
            out.isHoverHighlighted =
                hover_highlight_is_null_ ? hc.is_null : (!hc.is_null && hc.text == hover_highlight_val_utf8_);
        }
    }

    const int newCol = pairedNewColumnFor(col);
    if (diff_highlight_mode_ && diff_merged_mode_ && newCol >= 0) {
        out.isMergedPair = true;
        const auto nIdx = static_cast<size_t>(newCol);
        if (slot->hasFormattedCells(localRow, nIdx)) {
            const CachedCellDisplay& newCached = (*slot)[localRow, nIdx];
            out.mergedNewIsNull = newCached.isNull();
            if (!newCached.isNull()) {
                out.mergedNewText = newCached.display;
            }
            if (out.diffKind == DiffRowKind::Changed && out.isChangedCell &&
                isNumericTextColumn(schema) && cached.hasNumeric() && newCached.hasNumeric()) {
                const double delta = newCached.numeric_val - cached.numeric_val;
                out.diffDeltaSign = (delta > 1e-12) ? 1 : ((delta < -1e-12) ? -1 : 0);
                out.mergedDeltaText = formatDeltaNumberQ(delta, thousand_sep_);
            }
        }
    }
    return true;
}

QVariant VirtualTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const int row = index.row();
    const int col = index.column();
    if (row < 0 || col < 0 || col >= static_cast<int>(columns_.size()) ||
        static_cast<int64_t>(row) >= total_rows_) {
        return {};
    }

    const auto cIdx = static_cast<size_t>(col);
    const auto& schema = columns_[cIdx];

    if (role == GridRoles::ColumnCategoryRole) {
        return static_cast<int>(schema.category);
    }
    if (role == GridRoles::IsCodeLikeRole) {
        return schema.is_code_like;
    }
    if (role == GridRoles::IsDiffMergedPairRole) {
        return diff_highlight_mode_ && diff_merged_mode_ && pairedNewColumnFor(col) >= 0;
    }

    size_t localRow = 0;
    const FormattedPageSlot* slot = lookupSlotForRow(row, localRow);
    if (!slot && !is_static_) {
        const int64_t pageIndex = static_cast<int64_t>(row) / kPageSize;
        schedulePageFetch(pageIndex);
        if (role == GridRoles::IsLoadingRole) return true;
        if (role == GridRoles::IsNullRole) return false;
        if (role == Qt::DisplayRole) return u"…"_s;
        if (role == Qt::TextAlignmentRole) return alignmentForColumn(schema);
        return {};
    }

    if (role == GridRoles::IsLoadingRole) return false;
    if (!slot || !slot->hasFormattedCells(localRow, cIdx)) return {};

    const CachedCellDisplay& cached = (*slot)[localRow, cIdx];
    const CellValue& rawCell = slot->rows[localRow][cIdx];

    switch (role) {
        case GridRoles::IsNullRole:
            return cached.isNull();

        case GridRoles::RawCellRole:
            return rawCell.is_null ? QVariant() : utf8ToQString(rawCell.text);

        case GridRoles::NumericHintRole:
            return rawCell.numeric_hint.has_value() ? QVariant(*rawCell.numeric_hint) : QVariant();

        case GridRoles::RollupLevelRole:
            return static_cast<int>(slot->row_rollup_level[localRow]);

        case GridRoles::DiffStatusRole:
            return diff_highlight_mode_ ? diffStatusForRow(row) : QString();

        case GridRoles::IsChangedCellRole:
            return diff_highlight_mode_ && cached.isChangedInDiff();

        case GridRoles::IsSearchMatchRole:
            return matchesSearch(rawCell);

        case GridRoles::IsCurrentSearchMatchRole:
            return !search_query_.isEmpty() && row == search_current_row_ &&
                   col == search_current_col_;

        case GridRoles::IsHoverHighlightedRole:
            return matchesHoverHighlight(row);

        case GridRoles::InlineBarRatioRole: {
            const double ratio = computeInlineBarRatio(col, cached, schema);
            return (ratio >= 0.0) ? QVariant(ratio) : QVariant();
        }

        case GridRoles::DiffNewTextRole: {
            const int newCol = pairedNewColumnFor(col);
            if (newCol < 0 || !slot->hasFormattedCells(localRow, static_cast<size_t>(newCol))) {
                return {};
            }
            const auto& nc = (*slot)[localRow, static_cast<size_t>(newCol)];
            return nc.isNull() ? QString() : nc.display;
        }

        case GridRoles::DiffNewIsNullRole: {
            const int newCol = pairedNewColumnFor(col);
            if (newCol < 0 || !slot->hasFormattedCells(localRow, static_cast<size_t>(newCol))) {
                return true;
            }
            return (*slot)[localRow, static_cast<size_t>(newCol)].isNull();
        }

        case GridRoles::DiffDeltaTextRole:
        case GridRoles::DiffDeltaSignRole: {
            const int newCol = pairedNewColumnFor(col);
            if (newCol < 0 || !isNumericTextColumn(schema) ||
                !slot->hasFormattedCells(localRow, static_cast<size_t>(newCol))) {
                return (role == GridRoles::DiffDeltaSignRole) ? QVariant(0) : QVariant();
            }
            const auto& nc = (*slot)[localRow, static_cast<size_t>(newCol)];
            if (!cached.hasNumeric() || !nc.hasNumeric()) {
                return (role == GridRoles::DiffDeltaSignRole) ? QVariant(0) : QVariant();
            }
            const double delta = nc.numeric_val - cached.numeric_val;
            if (role == GridRoles::DiffDeltaSignRole) {
                return (delta > 1e-12) ? 1 : ((delta < -1e-12) ? -1 : 0);
            }
            return formatDeltaNumberQ(delta, thousand_sep_);
        }

        case Qt::DisplayRole:
            return cached.display;

        case Qt::ToolTipRole: {
            if (diff_highlight_mode_ && diff_merged_mode_ && pairedNewColumnFor(col) >= 0) {
                const int newCol = pairedNewColumnFor(col);
                if (slot->row_diff_kind[localRow] == DiffRowKind::Changed &&
                    cached.isChangedInDiff() &&
                    slot->hasFormattedCells(localRow, static_cast<size_t>(newCol))) {
                    const auto& nc = (*slot)[localRow, static_cast<size_t>(newCol)];
                    const QString oldS = cached.isNull() ? u"NULL"_s : cached.display;
                    const QString newS = nc.isNull() ? u"NULL"_s : nc.display;
                    return QStringLiteral("基准: %1\n对比: %2").arg(oldS, newS);
                }
            }
            if (rawCell.is_null) return u"NULL（空值）"_s;
            if (rawCell.text.size() > 80 || rawCell.text.find('\n') != std::string::npos) {
                QString preview =
                    utf8ToQString(std::string_view(rawCell.text)
                                      .substr(0, std::min<size_t>(rawCell.text.size(), 400)));
                if (rawCell.text.size() > 400) {
                    preview.append(QStringLiteral("\n…（共 %1 字节，双击或右键查看长文本）")
                                       .arg(rawCell.text.size()));
                }
                return preview;
            }
            return {};
        }

        case Qt::TextAlignmentRole:
            return alignmentForColumn(schema);

        case Qt::FontRole: {
            const bool isRollup = slot->row_rollup_level[localRow] > 0;
            const auto& tm = ThemeManager::instance();
            return usesMonoFontForColumn(schema) ? tm.monoFont(13.0, isRollup)
                                                 : tm.uiFont(13, isRollup);
        }

        default:
            return {};
    }
}

QVariant VirtualTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation == Qt::Vertical) {
        if (role == Qt::DisplayRole) {
            return QString::number(section + 1);
        }
        if (role == Qt::TextAlignmentRole) {
            return int(Qt::AlignRight | Qt::AlignVCenter);
        }
        return {};
    }
    if (section < 0 || section >= static_cast<int>(columns_.size())) return {};
    if (role == Qt::DisplayRole) {
        if (static_cast<size_t>(section) < header_qnames_.size()) {
            return header_qnames_[static_cast<size_t>(section)];
        }
        return utf8ToQString(columns_[static_cast<size_t>(section)].name);
    }
    return {};
}

void VirtualTableModel::touchPage(int64_t pageIndex) const {
    auto it = page_cache_.find(pageIndex);
    if (it == page_cache_.end()) return;
    if (it->second.lru_it != lru_order_.begin()) {
        lru_order_.splice(lru_order_.begin(), lru_order_, it->second.lru_it);
    }
}

void VirtualTableModel::insertPage(int64_t pageIndex, std::vector<std::vector<CellValue>> rows) {
    updateNumericExtentsFromRows(rows);
    auto it = page_cache_.find(pageIndex);
    if (it != page_cache_.end()) {
        it->second.rows = std::move(rows);
        rebuildSlotFormatting(it->second);
        touchPage(pageIndex);
        return;
    }
    while (page_cache_.size() >= kMaxCachedPages && !lru_order_.empty()) {
        // Pin Page 0 against LRU eviction whenever another victim exists so jumping to top is 0ms!
        auto victimIt = std::prev(lru_order_.end());
        if (*victimIt == 0 && lru_order_.size() > 1) {
            --victimIt;
        }
        const int64_t victim = *victimIt;
        lru_order_.erase(victimIt);
        page_cache_.erase(victim);
    }
    lru_order_.push_front(pageIndex);
    FormattedPageSlot slot;
    slot.rows = std::move(rows);
    slot.lru_it = lru_order_.begin();
    rebuildSlotFormatting(slot);
    page_cache_.emplace(pageIndex, std::move(slot));
}

void VirtualTableModel::schedulePageFetch(int64_t pageIndex) const {
    if (!engine_ || is_static_ || current_sql_.isEmpty()) return;
    if (page_cache_.contains(pageIndex) || pending_pages_.contains(pageIndex)) return;

    pending_pages_.insert(pageIndex);
    queued_fetch_pages_.push_back(pageIndex);

    if (!fetch_dispatch_scheduled_) {
        fetch_dispatch_scheduled_ = true;
        auto* self = const_cast<VirtualTableModel*>(this);
        QTimer::singleShot(0, self, [self]() { self->dispatchQueuedFetches(); });
    }
}

void VirtualTableModel::dispatchQueuedFetches() {
    fetch_dispatch_scheduled_ = false;
    auto pages = std::move(queued_fetch_pages_);
    queued_fetch_pages_.clear();
    if (pages.empty() || !engine_ || is_static_) return;

    // 4-slot non-colliding page buckets allow visible + lookahead pages concurrently
    const size_t maxDispatch = static_cast<size_t>(kPageFetchBuckets);
    const size_t start = pages.size() > maxDispatch ? pages.size() - maxDispatch : 0;
    for (size_t i = 0; i < start; ++i) {
        pending_pages_.erase(pages[i]);
    }
    for (size_t i = start; i < pages.size(); ++i) {
        requestPageFromEngine(pages[i], /*isInitial=*/false);
    }
}

void VirtualTableModel::applyInitialPage(QueryPage&& page, uint64_t reqGen) {
    setRevalidating(false);
    is_static_ = false;
    static_slot_ = FormattedPageSlot{};

    const bool fullPage = static_cast<int64_t>(page.rows.size()) >= kPageSize;
    const bool hasExactTotal = (page.total_rows >= 0) || !fullPage;
    const int64_t initialTotal =
        (page.total_rows >= 0) ? page.total_rows : static_cast<int64_t>(page.rows.size());
    total_rows_approx_ = !hasExactTotal;

    const bool canSameSchemaSwap = sameSchemaAsCurrent(page.columns) && !columns_.empty();
    if (canSameSchemaSwap) {
        // Zero-flicker same-schema in-place swap (preserves column widths & scroll position!)
        const int oldRows = rowCount();
        const int newRows = static_cast<int>(
            std::min<int64_t>(initialTotal, static_cast<int64_t>(std::numeric_limits<int>::max())));

        page_cache_.clear();
        lru_order_.clear();
        col_max_abs_.assign(columns_.size(), 0.0);
        col_max_abs_global_.assign(columns_.size(), false);
        col_sample_distinct_.assign(columns_.size(), std::array<double, 3>{0.0, 0.0, 0.0});
        col_sample_distinct_count_.assign(columns_.size(), 0);
        col_profile_distinct_.assign(columns_.size(), -1);
        if (!page.rows.empty()) {
            insertPage(0, std::move(page.rows));
        }

        if (newRows < oldRows) {
            beginRemoveRows(QModelIndex(), newRows, oldRows - 1);
            total_rows_ = initialTotal;
            endRemoveRows();
        } else if (newRows > oldRows) {
            beginInsertRows(QModelIndex(), oldRows, newRows - 1);
            total_rows_ = initialTotal;
            endInsertRows();
        } else {
            total_rows_ = initialTotal;
        }

        if (rowCount() > 0 && columnCount() > 0) {
            const int endRow = std::min(rowCount() - 1, static_cast<int>(kPageSize - 1));
            emit dataChanged(index(0, 0), index(endRow, columnCount() - 1));
        }
    } else {
        // Single atomic reset with Page 0 ALREADY populated — 0 blank frames!
        beginResetModel();
        columns_ = std::move(page.columns);
        total_rows_ = initialTotal;
        page_cache_.clear();
        lru_order_.clear();
        col_max_abs_.assign(columns_.size(), 0.0);
        col_max_abs_global_.assign(columns_.size(), false);
        col_sample_distinct_.assign(columns_.size(), std::array<double, 3>{0.0, 0.0, 0.0});
        col_sample_distinct_count_.assign(columns_.size(), 0);
        col_profile_distinct_.assign(columns_.size(), -1);
        detectSpecialColumns();
        if (!page.rows.empty()) {
            insertPage(0, std::move(page.rows));
        }
        endResetModel();
    }

    emit queryFinished(total_rows_, static_cast<int>(columns_.size()), page.elapsed_ms);

    // If Page 0 filled all 256 rows and engine didn't return an exact total, fetch exact COUNT(*)
    // asynchronously on Interactive lane without delaying first paint!
    if (total_rows_approx_) {
        requestExactRowCount(reqGen, current_sql_.toStdString());
    }
}

void VirtualTableModel::requestExactRowCount(uint64_t reqGen, const std::string& sqlStd) {
    if (!engine_ || !scope_) return;
    const uint64_t cntGen = scope_->nextGen("count");
    count_handle_ = engine_->submit_count_rows(
        QueryLane::Interactive,
        scope_->channel("count"),
        sqlStd,
        scope_->bind<Result<int64_t>>("count", cntGen, [this, reqGen](Result<int64_t> res) {
            if (generation_ != reqGen) return;
            total_rows_approx_ = false;
            if (!res.has_value()) return;
            const int64_t exactTotal = std::max<int64_t>(0, res.value());
            if (exactTotal == total_rows_) {
                emit totalRowCountRefined(exactTotal);
                return;
            }
            const int oldRows = rowCount();
            const int newRows = static_cast<int>(std::min<int64_t>(
                exactTotal, static_cast<int64_t>(std::numeric_limits<int>::max())));
            if (newRows > oldRows) {
                beginInsertRows(QModelIndex(), oldRows, newRows - 1);
                total_rows_ = exactTotal;
                endInsertRows();
            } else if (newRows < oldRows) {
                beginRemoveRows(QModelIndex(), newRows, oldRows - 1);
                total_rows_ = exactTotal;
                endRemoveRows();
            } else {
                total_rows_ = exactTotal;
            }
            emit totalRowCountRefined(exactTotal);
        }));
}

void VirtualTableModel::requestPageFromEngine(int64_t pageIndex, bool isInitial) {
    if (!engine_ || !scope_) return;
    const uint64_t reqGen = generation_;
    const int64_t offset = pageIndex * kPageSize;
    const std::string sqlStd = current_sql_.toStdString();

    // 4-slot non-colliding page buckets (:p0..:p3) so viewport + lookahead never cancel each other
    const std::string sub =
        isInitial ? std::string("init") : ("p" + std::to_string(pageIndex & (kPageFetchBuckets - 1)));
    const uint64_t subGen = scope_->nextGen(sub);

    // Note: Keep compute_total = isInitial so legacy/mock engines that return total_rows directly
    // on Page 0 continue to deliver exact total_rows in 1 round-trip, while engines that return
    // total_rows = -1 on full pages trigger requestExactRowCount() seamlessly.
    auto handle = engine_->submit_page(
        QueryLane::Interactive,
        scope_->channel(sub),
        sqlStd,
        offset,
        kPageSize,
        /*compute_total=*/isInitial,
        scope_->bind<Result<QueryPage>>(
            sub, subGen, [this, reqGen, pageIndex, isInitial](Result<QueryPage> res) {
                if (generation_ != reqGen) return;
                pending_pages_.erase(pageIndex);

                if (!res.has_value()) {
                    const auto& err = res.error();
                    if (err.code == ErrorCode::Cancelled) {
                        if (isInitial) setRevalidating(false);
                        return;
                    }
                    if (isInitial) {
                        setRevalidating(false);
                        emit queryFailed(utf8ToQString(err.full_message()));
                    }
                    return;
                }

                QueryPage page = std::move(res.value());
                if (isInitial) {
                    applyInitialPage(std::move(page), reqGen);
                } else {
                    const int startRow = static_cast<int>(pageIndex * kPageSize);
                    const int rowCountReturned = static_cast<int>(page.rows.size());
                    insertPage(pageIndex, std::move(page.rows));
                    if (rowCountReturned > 0 && !columns_.empty()) {
                        const int endRow =
                            std::min(rowCount() - 1, startRow + rowCountReturned - 1);
                        if (startRow <= endRow) {
                            emit dataChanged(
                                index(startRow, 0),
                                index(endRow, static_cast<int>(columns_.size()) - 1));
                        }
                    }
                }
            }));

    if (isInitial) {
        initial_handle_ = handle;
    }
    if (active_handles_.size() > 16) {
        active_handles_.erase(active_handles_.begin(), active_handles_.begin() + 8);
    }
    active_handles_.push_back(std::move(handle));
}

// ============================================================================
// GridCellDelegate — Zero-QVariant Hot Path + Cached QFontMetrics + HiDPI Snapping
// ============================================================================

GridCellDelegate::GridCellDelegate(QObject* parent)
    : QStyledItemDelegate(parent),
      uiFont_(ThemeManager::instance().uiFont(13, false)),
      uiSemiFont_(ThemeManager::instance().uiFont(13, QFont::DemiBold)),
      monoFont_(ThemeManager::instance().monoFont(13.0, false)),
      monoSemiFont_(ThemeManager::instance().monoFont(13.0, true)),
      captionFont_(ThemeManager::instance().captionFont(12, false)),
      captionBoldFont_(ThemeManager::instance().captionFont(12, true)),
      mono12Font_(ThemeManager::instance().monoFont(12.0, false)),
      mono12BoldFont_(ThemeManager::instance().monoFont(12.0, true)),
      nullFont_(ThemeManager::instance().monoFont(11.0, false)),
      uiFm_(uiFont_),
      uiSemiFm_(uiSemiFont_),
      monoFm_(monoFont_),
      monoSemiFm_(monoSemiFont_),
      captionFm_(captionFont_),
      captionBoldFm_(captionBoldFont_),
      mono12Fm_(mono12Font_),
      mono12BoldFm_(mono12BoldFont_),
      nullFm_(nullFont_) {
    refreshFontCache();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { refreshFontCache(); });
}

void GridCellDelegate::refreshFontCache() {
    const auto& tm = ThemeManager::instance();
    uiFont_ = tm.uiFont(13, false);
    uiSemiFont_ = tm.uiFont(13, QFont::DemiBold);
    monoFont_ = tm.monoFont(13.0, false);
    monoSemiFont_ = tm.monoFont(13.0, true);
    captionFont_ = tm.captionFont(12, false);
    captionBoldFont_ = tm.captionFont(12, true);
    mono12Font_ = tm.monoFont(12.0, false);
    mono12BoldFont_ = tm.monoFont(12.0, true);
    nullFont_ = tm.monoFont(11.0, false);

    uiFm_ = QFontMetrics(uiFont_);
    uiSemiFm_ = QFontMetrics(uiSemiFont_);
    monoFm_ = QFontMetrics(monoFont_);
    monoSemiFm_ = QFontMetrics(monoSemiFont_);
    captionFm_ = QFontMetrics(captionFont_);
    captionBoldFm_ = QFontMetrics(captionBoldFont_);
    mono12Fm_ = QFontMetrics(mono12Font_);
    mono12BoldFm_ = QFontMetrics(mono12BoldFont_);
    nullFm_ = QFontMetrics(nullFont_);
    nullPillWidth_ = nullFm_.horizontalAdvance(u"NULL"_s) + 10;
}

QSize GridCellDelegate::sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const {
    QSize s = QStyledItemDelegate::sizeHint(option, index);
    s.setHeight(kRowHeight);
    return s;
}

void GridCellDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                             const QModelIndex& index) const {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);
    const qreal dpr = painterDpr(*painter);

    // Zero-allocation fast path when bound directly to VirtualTableModel
    CellPaintSnapshot snap;
    QString fallbackDisplay;
    QString fallbackHeader;
    if (const auto* vModel = qobject_cast<const VirtualTableModel*>(index.model())) {
        if (!vModel->fillCellPaintSnapshot(index.row(), index.column(), snap)) {
            return;
        }
    } else {
        snap.isLoading = index.data(GridRoles::IsLoadingRole).toBool();
        snap.isNull = index.data(GridRoles::IsNullRole).toBool();
        snap.rollupLevel = static_cast<int8_t>(index.data(GridRoles::RollupLevelRole).toInt());
        if (diff_highlight_mode_) {
            const QString ds = index.data(GridRoles::DiffStatusRole).toString();
            snap.diffKind = classifyDiffStatusUtf8(ds.toUtf8().toStdString());
            snap.isChangedCell = index.data(GridRoles::IsChangedCellRole).toBool();
            snap.isMergedPair =
                diff_merged_mode_ && index.data(GridRoles::IsDiffMergedPairRole).toBool();
            if (snap.isMergedPair) {
                snap.mergedNewIsNull = index.data(GridRoles::DiffNewIsNullRole).toBool();
                snap.mergedNewText = index.data(GridRoles::DiffNewTextRole).toString();
                snap.mergedDeltaText = index.data(GridRoles::DiffDeltaTextRole).toString();
                snap.diffDeltaSign = static_cast<int8_t>(index.data(GridRoles::DiffDeltaSignRole).toInt());
            }
            if (index.model()) {
                fallbackHeader = index.model()->headerData(index.column(), Qt::Horizontal).toString();
                snap.headerName = &fallbackHeader;
            }
        }
        snap.isSearchMatch = index.data(GridRoles::IsSearchMatchRole).toBool();
        snap.isCurrentSearchMatch = index.data(GridRoles::IsCurrentSearchMatchRole).toBool();
        snap.isHoverHighlighted = index.data(GridRoles::IsHoverHighlightedRole).toBool();
        if (const QVariant barVar = index.data(GridRoles::InlineBarRatioRole); barVar.isValid()) {
            snap.inlineBarRatio = barVar.toDouble();
        }
        snap.category = static_cast<LogicalCategory>(index.data(GridRoles::ColumnCategoryRole).toInt());
        snap.isCodeLike = index.data(GridRoles::IsCodeLikeRole).toBool();
        if (const QVariant numVar = index.data(GridRoles::NumericHintRole); numVar.isValid()) {
            snap.hasNumericVal = true;
            snap.numericVal = numVar.toDouble();
        }
        snap.textAlignment = index.data(Qt::TextAlignmentRole).toInt();
        fallbackDisplay = index.data(Qt::DisplayRole).toString();
        snap.displayText = &fallbackDisplay;
    }

    painter->save();
    // Keep Antialiasing OFF during axis-aligned fills & horizontal rules; enable only for rounded primitives
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setRenderHint(QPainter::TextAntialiasing, true);

    const QRect rect = option.rect;
    const bool isSelected = (option.state & QStyle::State_Selected) != 0;
    const bool hasFocus = (option.state & QStyle::State_HasFocus) != 0;
    const bool isRowHovered = (hovered_row_ >= 0 && index.row() == hovered_row_);

    // 1. Uniform Pure-Paper Canvas (ZERO zebra stripes!)
    painter->fillRect(rect, p.bg_surface);

    if (snap.rollupLevel > 0) {
        painter->fillRect(rect, (snap.rollupLevel > 1) ? p.accent_subtle : p.bg_subtle);
    }

    // Semantic Table Diff cell wash (v5 Zero-Colored-Stripe Craft Law: pure soft tonal washes, ZERO 2px left bars!)
    if (diff_highlight_mode_ && snap.diffKind != DiffRowKind::None) {
        if (snap.diffKind == DiffRowKind::Added) {
            QColor wash = p.semantic_added_bg;
            wash.setAlpha(isDark ? 165 : 175);
            painter->fillRect(rect, wash);
        } else if (snap.diffKind == DiffRowKind::Removed) {
            QColor wash = p.semantic_removed_bg;
            wash.setAlpha(isDark ? 160 : 165);
            painter->fillRect(rect, wash);
        } else if (snap.diffKind == DiffRowKind::Changed && snap.isChangedCell) {
            QColor wash = p.semantic_changed_bg;
            wash.setAlpha(isDark ? 185 : 210);
            painter->fillRect(rect, wash);
        }
    }

    // 0ms Cross-Brushing highlight from ExploratoryChartWidget (soft tonal wash, ZERO col-0 colored stripe!)
    if (snap.isHoverHighlighted) {
        QColor brushWash = p.accent;
        brushWash.setAlphaF(isDark ? 0.14 : 0.08);
        painter->fillRect(rect, brushWash);
    }

    // Row hover wash (55% bg_hover)
    if (isRowHovered && !isSelected) {
        QColor hoverWash = p.bg_hover;
        hoverWash.setAlphaF(0.55);
        painter->fillRect(rect, hoverWash);
    }

    // Search match highlight
    if (snap.isSearchMatch) {
        const QColor matchColor = snap.isCurrentSearchMatch
                                      ? (isDark ? QColor(230, 162, 60, 145)
                                                : QColor(230, 162, 60, 150))
                                      : (isDark ? QColor(230, 162, 60, 68)
                                                : QColor(245, 200, 100, 115));
        painter->fillRect(rect, matchColor);
    }

    // D5 v5: Bottom-anchored 2.5px neutral baseline micro-bar (data_bar_neutral — zero noisy 22px gray block!)
    if (snap.inlineBarRatio > 0.001 && !snap.isLoading && !snap.isNull && !diff_highlight_mode_) {
        const double ratio = std::clamp(snap.inlineBarRatio, 0.0, 1.0);
        const int availW = std::max(0, rect.width() - 24);
        const double barW = std::max(2.0, availW * ratio);
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.data_bar_neutral);
        painter->drawRoundedRect(
            QRectF(rect.right() - 12.0 - barW, rect.bottom() - 4.0, barW, 2.5),
            1.25, 1.25);
        painter->setRenderHint(QPainter::Antialiasing, false);
    }

    // Calm optical selection wash
    if (isSelected) {
        QColor sel = p.bg_selection;
        if (diff_highlight_mode_ && snap.diffKind != DiffRowKind::None &&
            snap.diffKind != DiffRowKind::Unchanged) {
            sel.setAlpha(155);
        }
        painter->fillRect(rect, sel);
    }

    // Whisper HiDPI-snapped 1px horizontal-only grid rule (0px vertical cell borders!)
    drawSnappedHorizontalRule(*painter, rect.left(), rect.right() + 1, rect.bottom(), p.grid_line, 1.0);

    // ROLLUP subtotal/grand total top divider
    if (snap.rollupLevel > 0) {
        drawSnappedHorizontalRule(*painter, rect.left(), rect.right() + 1, rect.top(), p.border_strong, 1.0);
    }

    // Active focus / search match crisp 1.5px accent frame
    if (snap.isCurrentSearchMatch) {
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(QPen(p.accent, 1.6));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(snapStrokeRect(QRectF(rect), dpr, 1.6));
    } else if (hasFocus && isSelected) {
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(QPen(p.accent, 1.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(snapStrokeRect(QRectF(rect), dpr, 1.5));
    }

    // 2. Foreground Content (12px horizontal padding)
    const QRect contentRect = rect.adjusted(12, 0, -12, 0);
    const int align = snap.textAlignment;
    const int drawAlign = (align != 0) ? align : int(Qt::AlignLeft | Qt::AlignVCenter);

    if (snap.isLoading) {
        const int barW = std::clamp(contentRect.width() * 58 / 100, 24, 92);
        const int barH = 7;
        const int barX = (align & Qt::AlignRight) ? (contentRect.right() - barW) : contentRect.left();
        const int barY = rect.center().y() - barH / 2;
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.bg_recessed);
        painter->drawRoundedRect(QRect(barX, barY, barW, barH), 3.5, 3.5);
        painter->restore();
        return;
    }

    const QStringView headerSv = snap.headerName ? QStringView(*snap.headerName) : QStringView{};

    // _diff_status: subtle paper-tinted editorial tag with 12px semantic text
    if (diff_highlight_mode_ && headerSv == u"_diff_status" && snap.diffKind != DiffRowKind::None) {
        QColor pillBg = p.bg_recessed;
        QColor pillFg = p.text_muted;
        QColor pillBorder = Qt::transparent;
        if (snap.diffKind == DiffRowKind::Added) {
            pillBg = p.semantic_added_bg;
            pillFg = p.semantic_added;
            pillBorder = p.semantic_added;
            pillBorder.setAlpha(85);
        } else if (snap.diffKind == DiffRowKind::Removed) {
            pillBg = p.semantic_removed_bg;
            pillFg = p.semantic_removed;
            pillBorder = p.semantic_removed;
            pillBorder.setAlpha(85);
        } else if (snap.diffKind == DiffRowKind::Changed) {
            pillBg = p.semantic_changed_bg;
            pillFg = p.semantic_changed;
            pillBorder = p.semantic_changed;
            pillBorder.setAlpha(95);
        }

        const QString statusTxt = diffKindToQString(snap.diffKind);
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setFont(captionBoldFont_);
        const int pillW = std::min(contentRect.width(), captionBoldFm_.horizontalAdvance(statusTxt) + 14);
        const int pillH = 20;
        const QRect pillRect(contentRect.left(), rect.center().y() - pillH / 2, pillW, pillH);

        painter->setPen(pillBorder.alpha() > 0 ? QPen(pillBorder, 0.9) : Qt::NoPen);
        painter->setBrush(pillBg);
        painter->drawRoundedRect(pillRect, 4.0, 4.0);
        painter->setPen(pillFg);
        painter->drawText(pillRect, Qt::AlignCenter, statusTxt);
        painter->restore();
        return;
    }

    // _changed_cols: quiet 12px editorial field list or clean —
    if (diff_highlight_mode_ && headerSv == u"_changed_cols") {
        const QString rawChanged = snap.displayText ? snap.displayText->trimmed() : QString();
        if (snap.isNull || rawChanged.isEmpty()) {
            painter->setFont(uiFont_);
            painter->setPen(p.text_faint);
            painter->drawText(contentRect, Qt::AlignLeft | Qt::AlignVCenter, u"—"_s);
            painter->restore();
            return;
        }
        const QStringList parts = rawChanged.split(u',', Qt::SkipEmptyParts);
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setFont(mono12Font_);

        int curX = contentRect.left();
        constexpr int chipH = 20;
        const int chipY = rect.center().y() - chipH / 2;

        for (int i = 0; i < parts.size(); ++i) {
            const QString tok = parts[i].trimmed();
            if (tok.isEmpty()) continue;
            const int chipW = mono12Fm_.horizontalAdvance(tok) + 10;
            const int remaining = parts.size() - i;
            if (i > 0 && curX + chipW > contentRect.right() - (remaining > 1 ? 28 : 0)) {
                const QString more = QStringLiteral("+%1").arg(remaining);
                const int moreW = mono12Fm_.horizontalAdvance(more) + 8;
                if (curX + moreW <= contentRect.right()) {
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(p.bg_recessed);
                    painter->drawRoundedRect(QRect(curX, chipY, moreW, chipH), 3.0, 3.0);
                    painter->setPen(p.text_muted);
                    painter->drawText(QRect(curX, chipY, moreW, chipH), Qt::AlignCenter, more);
                }
                break;
            }
            const int drawW = std::min(chipW, contentRect.right() - curX);
            if (drawW < 14) break;
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.bg_recessed);
            painter->drawRoundedRect(QRect(curX, chipY, drawW, chipH), 3.0, 3.0);
            painter->setPen(p.text_secondary);
            painter->drawText(QRect(curX + 4, chipY, drawW - 8, chipH),
                              Qt::AlignCenter,
                              mono12Fm_.elidedText(tok, Qt::ElideRight, std::max(0, drawW - 8)));
            curX += drawW + 4;
        }
        painter->restore();
        return;
    }

    const bool useMono = is_numeric_category(snap.category) || snap.isCodeLike ||
                         snap.category == LogicalCategory::Date ||
                         snap.category == LogicalCategory::Timestamp;

    // Editorial Table Diff ("old → new  +delta") on paired 旧__X columns
    if (snap.isMergedPair && snap.diffKind != DiffRowKind::None) {
        const QFont& baseFont = useMono ? monoFont_ : uiFont_;
        const QFontMetrics& baseFm = useMono ? monoFm_ : uiFm_;

        if (snap.diffKind == DiffRowKind::Unchanged) {
            if (snap.isNull) {
                drawNullPill(painter, contentRect, drawAlign, nullFont_, nullPillWidth_, p, isDark);
            } else if (snap.displayText) {
                painter->setFont(baseFont);
                QColor mutedInk = p.text_primary;
                mutedInk.setAlphaF(0.76);
                painter->setPen(mutedInk);
                painter->drawText(contentRect, drawAlign,
                                  baseFm.elidedText(*snap.displayText, Qt::ElideRight,
                                                    std::max(0, contentRect.width())));
            }
            painter->restore();
            return;
        }

        if (snap.diffKind == DiffRowKind::Added) {
            if (snap.mergedNewIsNull) {
                drawNullPill(painter, contentRect, drawAlign, nullFont_, nullPillWidth_, p, isDark);
            } else {
                const QFont& addFont = useMono ? monoSemiFont_ : uiSemiFont_;
                const QFontMetrics& addFm = useMono ? monoSemiFm_ : uiSemiFm_;
                painter->setFont(addFont);
                painter->setPen(p.semantic_added);
                painter->drawText(contentRect, drawAlign,
                                  addFm.elidedText(snap.mergedNewText, Qt::ElideRight,
                                                   std::max(0, contentRect.width())));
            }
            painter->restore();
            return;
        }

        if (snap.diffKind == DiffRowKind::Removed) {
            if (snap.isNull) {
                drawNullPill(painter, contentRect, drawAlign, nullFont_, nullPillWidth_, p, isDark);
            } else if (snap.displayText) {
                QFont delFont = baseFont;
                delFont.setStrikeOut(true);
                painter->setFont(delFont);
                QColor delInk = p.semantic_removed;
                delInk.setAlphaF(0.86);
                painter->setPen(delInk);
                painter->drawText(contentRect, drawAlign,
                                  baseFm.elidedText(*snap.displayText, Qt::ElideRight,
                                                    std::max(0, contentRect.width())));
            }
            painter->restore();
            return;
        }

        if (snap.diffKind == DiffRowKind::Changed) {
            if (!snap.isChangedCell) {
                if (snap.isNull) {
                    drawNullPill(painter, contentRect, drawAlign, nullFont_, nullPillWidth_, p, isDark);
                } else if (snap.displayText) {
                    painter->setFont(baseFont);
                    QColor calmInk = p.text_primary;
                    calmInk.setAlphaF(0.76);
                    painter->setPen(calmInk);
                    painter->drawText(contentRect, drawAlign,
                                      baseFm.elidedText(*snap.displayText, Qt::ElideRight,
                                                        std::max(0, contentRect.width())));
                }
                painter->restore();
                return;
            }

            const QString oldTxt =
                (snap.isNull || !snap.displayText) ? u"NULL"_s : *snap.displayText;
            const QString newTxt = snap.mergedNewIsNull ? u"NULL"_s : snap.mergedNewText;
            const QString& deltaTxt = snap.mergedDeltaText;

            QFont oldFont = baseFont;
            oldFont.setStrikeOut(!snap.isNull);
            const QFont& newFont = useMono ? monoSemiFont_ : uiSemiFont_;
            const QFontMetrics& newFm = useMono ? monoSemiFm_ : uiSemiFm_;

            const QString arrow = u" → "_s;
            const int oldW = baseFm.horizontalAdvance(oldTxt);
            const int arrowW = captionFm_.horizontalAdvance(arrow);
            const int newW = newFm.horizontalAdvance(newTxt);
            constexpr int deltaGap = 8;
            const int deltaW =
                deltaTxt.isEmpty() ? 0 : (deltaGap + mono12BoldFm_.horizontalAdvance(deltaTxt));

            const int availW = std::max(0, contentRect.width());
            const bool showDelta = !deltaTxt.isEmpty() && (oldW + arrowW + newW + deltaW <= availW);
            const int totalW = oldW + arrowW + newW + (showDelta ? deltaW : 0);

            int x = (drawAlign & Qt::AlignRight)
                        ? std::max(contentRect.left(),
                                   contentRect.right() - std::min(totalW, availW))
                        : contentRect.left();

            if (oldW + arrowW + newW <= availW) {
                painter->setFont(oldFont);
                painter->setPen(p.text_muted);
                painter->drawText(QRect(x, contentRect.top(), oldW + 2, contentRect.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, oldTxt);
                x += oldW;

                painter->setFont(captionFont_);
                painter->setPen(p.semantic_changed);
                painter->drawText(QRect(x, contentRect.top(), arrowW + 2, contentRect.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, arrow);
                x += arrowW;

                painter->setFont(newFont);
                painter->setPen(p.text_primary);
                painter->drawText(QRect(x, contentRect.top(), newW + 2, contentRect.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, newTxt);
                x += newW;

                if (showDelta) {
                    const int dTextW = mono12BoldFm_.horizontalAdvance(deltaTxt) + 2;
                    painter->setFont(mono12BoldFont_);
                    painter->setPen(snap.diffDeltaSign > 0 ? p.semantic_added : p.semantic_removed);
                    painter->drawText(
                        QRect(x + deltaGap, contentRect.top(), dTextW, contentRect.height()),
                        Qt::AlignLeft | Qt::AlignVCenter, deltaTxt);
                }
            } else {
                const QString combined = oldTxt + arrow + newTxt;
                painter->setFont(newFont);
                painter->setPen(p.text_primary);
                painter->drawText(contentRect, drawAlign,
                                  newFm.elidedText(combined, Qt::ElideRight, availW));
            }
            painter->restore();
            return;
        }
    }

    // NULL pill (borderless quiet 11px JetBrains Mono, clearly distinct from empty string "")
    if (snap.isNull) {
        drawNullPill(painter, contentRect, drawAlign, nullFont_, nullPillWidth_, p, isDark);
        painter->restore();
        return;
    }

    // Standard text / optically locked 13px JetBrains Mono Regular numerals
    const bool boldCell = (snap.rollupLevel > 0 || snap.isChangedCell);
    const QFont& cellFont =
        useMono ? (boldCell ? monoSemiFont_ : monoFont_) : (boldCell ? uiSemiFont_ : uiFont_);
    const QFontMetrics& cellFm =
        useMono ? (boldCell ? monoSemiFm_ : monoFm_) : (boldCell ? uiSemiFm_ : uiFm_);
    painter->setFont(cellFont);

    QColor textColor = p.text_primary;
    if (diff_highlight_mode_ && snap.diffKind != DiffRowKind::None) {
        if (snap.diffKind == DiffRowKind::Added) {
            textColor = p.semantic_added;
        } else if (snap.diffKind == DiffRowKind::Removed) {
            textColor = p.semantic_removed;
        } else if (snap.diffKind == DiffRowKind::Unchanged) {
            textColor.setAlphaF(0.76);
        } else if (snap.isChangedCell) {
            if (headerSv.startsWith(u"新__")) {
                textColor = p.text_primary;
            } else if (headerSv.startsWith(u"旧__")) {
                textColor = p.text_secondary;
            }
        }
    } else if (is_numeric_category(snap.category) && !snap.isCodeLike && snap.hasNumericVal) {
        if (snap.numericVal < 0.0) {
            textColor = p.semantic_removed;
        } else if (std::abs(snap.numericVal) < 1e-12) {
            textColor.setAlphaF(0.52);
        }
    } else if (snap.isCodeLike || snap.category == LogicalCategory::Date ||
               snap.category == LogicalCategory::Timestamp) {
        // D5: Calm secondary ink for IDs & dates so numeric metrics pop
        textColor = p.text_secondary;
    }

    painter->setPen(textColor);

    if (snap.displayText && !snap.displayText->isEmpty()) {
        const QString& text = *snap.displayText;
        const int maxW = std::max(0, contentRect.width());
        // Fast length guard: skip elidedText() allocation when string obviously fits
        const QString& toDraw =
            (cellFm.horizontalAdvance(text) <= maxW)
                ? text
                : cellFm.elidedText(text, Qt::ElideRight, maxW);
        painter->drawText(contentRect, drawAlign, toDraw);
    }

    painter->restore();
}

} // namespace aurry::ui
