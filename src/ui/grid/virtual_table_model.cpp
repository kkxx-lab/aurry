#include "ui/grid/virtual_table_model.hpp"

#include "core/sql_utils.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QFontMetrics>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <xlocale.h>

namespace aurry::ui {

namespace {

constexpr int kMaxDisplayTextChars = 280;
constexpr std::string_view kOldPrefix = "旧__";
constexpr std::string_view kNewPrefix = "新__";

QString compactCellPreview(const std::string& raw) {
    QString s = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
    bool hasNewline = s.contains(QLatin1Char('\n')) || s.contains(QLatin1Char('\r'));
    if (!hasNewline && s.size() <= kMaxDisplayTextChars) {
        return s;
    }
    if (s.size() > kMaxDisplayTextChars) {
        s.truncate(kMaxDisplayTextChars);
        s.append(QStringLiteral("…"));
    }
    s.replace(QLatin1Char('\r'), QLatin1Char(' '));
    s.replace(QLatin1Char('\n'), QStringLiteral(" ↵ "));
    return s;
}

std::string stripDiffPrefix(const std::string& colName) {
    if (colName.rfind(kOldPrefix, 0) == 0) {
        return colName.substr(kOldPrefix.size());
    }
    if (colName.rfind(kNewPrefix, 0) == 0) {
        return colName.substr(kNewPrefix.size());
    }
    return {};
}

bool csvContainsToken(std::string_view csv, std::string_view token) {
    if (csv.empty() || token.empty()) return false;
    size_t pos = 0;
    while (pos <= csv.size()) {
        size_t comma = csv.find(',', pos);
        size_t end = (comma == std::string_view::npos) ? csv.size() : comma;
        std::string_view part = csv.substr(pos, end - pos);
        while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) part.remove_suffix(1);
        if (part == token) return true;
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return false;
}

std::optional<double> parseNumericHint(const CellValue& cell, const ColumnSchema& schema) {
    if (cell.is_null) return std::nullopt;
    if (cell.numeric_hint.has_value()) {
        return std::isfinite(*cell.numeric_hint) ? cell.numeric_hint : std::nullopt;
    }
    if (!is_numeric_category(schema.category) || schema.is_code_like || cell.text.empty()) {
        return std::nullopt;
    }
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    const double v = strtod_l(cell.text.c_str(), &endPtr, cLoc);
    if (endPtr == cell.text.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString formatDeltaNumber(double delta, bool thousandSep) {
    if (!std::isfinite(delta) || std::abs(delta) < 1e-12) return {};
    const QChar sign = (delta > 0.0) ? QLatin1Char('+') : QLatin1Char('-');
    const double absVal = std::abs(delta);
    QString num;
    if (std::abs(absVal - std::round(absVal)) < 1e-6 && absVal < 1e12) {
        num = QString::number(std::llround(absVal));
    } else {
        num = QString::number(absVal, 'f', 2);
        if (num.endsWith(QStringLiteral(".00"))) {
            num.chop(3);
        }
    }
    if (thousandSep) {
        const std::string grouped = format_number_grouped(num.toStdString(), true);
        num = QString::fromUtf8(grouped.data(), static_cast<qsizetype>(grouped.size()));
    }
    return QString(sign) + num;
}

void drawNullPill(QPainter* painter, const QRect& contentRect, int align,
                  const ThemeManager& tm, const ThemePalette& p, bool isDark) {
    const QFont nullFont = tm.monoFont(11.0, false);
    painter->setFont(nullFont);
    const QString nullLabel = QStringLiteral("NULL");
    const QFontMetrics fm(nullFont);
    const int pillW = fm.horizontalAdvance(nullLabel) + 10;
    const int pillH = 18;
    int pillX = contentRect.left();
    if (align & Qt::AlignRight) {
        pillX = contentRect.right() - pillW;
    } else if (align & Qt::AlignHCenter) {
        pillX = contentRect.center().x() - pillW / 2;
    }
    pillX = std::max(contentRect.left(), pillX);
    const QRect pillRect(pillX, contentRect.center().y() - pillH / 2,
                         std::min(pillW, contentRect.width()), pillH);

    painter->setPen(Qt::NoPen);
    QColor pillBg = p.text_primary;
    pillBg.setAlphaF(isDark ? 0.07 : 0.05);
    painter->setBrush(pillBg);
    painter->drawRoundedRect(pillRect, 4.0, 4.0);

    QColor pillFg = p.text_primary;
    pillFg.setAlphaF(0.48);
    painter->setPen(pillFg);
    painter->drawText(pillRect, Qt::AlignCenter, nullLabel);
}

} // namespace

// ============================================================================
// VirtualTableModel
// ============================================================================

VirtualTableModel::VirtualTableModel(IQueryEngine* engine, QObject* parent)
    : QAbstractTableModel(parent), engine_(engine) {}

VirtualTableModel::~VirtualTableModel() {
    cancelActiveRequests();
}

void VirtualTableModel::cancelActiveRequests() {
    for (const auto& h : active_handles_) {
        h.cancel();
    }
    active_handles_.clear();
    if (engine_ && !group_key_.isEmpty()) {
        const std::string base = group_key_.toStdString();
        engine_->cancel_group(base + ":init");
        engine_->cancel_group(base + ":p0");
        engine_->cancel_group(base + ":p1");
    }
}

void VirtualTableModel::setQuery(const QString& sql, const QString& groupKey) {
    cancelActiveRequests();
    ++generation_;

    is_static_ = false;
    static_rows_.clear();
    page_cache_.clear();
    lru_order_.clear();
    pending_pages_.clear();
    queued_fetch_pages_.clear();
    fetch_dispatch_scheduled_ = false;
    clearSearchState();

    current_sql_ = sql;
    group_key_ = groupKey.isEmpty()
                     ? QStringLiteral("grid_%1").arg(reinterpret_cast<quintptr>(this), 0, 16)
                     : groupKey;

    beginResetModel();
    columns_.clear();
    total_rows_ = 0;
    col_max_abs_.clear();
    col_sample_distinct_.clear();
    col_sample_distinct_count_.clear();
    col_profile_distinct_.clear();
    detectSpecialColumns();
    endResetModel();

    if (!engine_ || current_sql_.trimmed().isEmpty()) {
        return;
    }

    emit queryStarted();
    requestPageFromEngine(0, /*isInitial=*/true);
}

void VirtualTableModel::setStaticResult(const QueryResultTable& result) {
    cancelActiveRequests();
    ++generation_;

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
    static_rows_ = result.rows;
    total_rows_ = static_cast<int64_t>(static_rows_.size());
    col_max_abs_.assign(columns_.size(), 0.0);
    col_sample_distinct_.assign(columns_.size(), std::array<double, 3>{0.0, 0.0, 0.0});
    col_sample_distinct_count_.assign(columns_.size(), 0);
    col_profile_distinct_.assign(columns_.size(), -1);
    detectSpecialColumns();
    updateNumericExtentsFromRows(static_rows_);
    endResetModel();

    emit queryFinished(total_rows_, static_cast<int>(columns_.size()), result.elapsed_ms);
}

void VirtualTableModel::clear() {
    cancelActiveRequests();
    ++generation_;

    is_static_ = false;
    current_sql_.clear();
    static_rows_.clear();
    page_cache_.clear();
    lru_order_.clear();
    pending_pages_.clear();
    queued_fetch_pages_.clear();
    fetch_dispatch_scheduled_ = false;
    clearSearchState();
    clearHoverHighlight();

    beginResetModel();
    columns_.clear();
    total_rows_ = 0;
    col_max_abs_.clear();
    col_sample_distinct_.clear();
    col_sample_distinct_count_.clear();
    col_profile_distinct_.clear();
    detectSpecialColumns();
    endResetModel();
}

void VirtualTableModel::setThousandSeparatorEnabled(bool enabled) {
    if (thousand_sep_ == enabled) return;
    thousand_sep_ = enabled;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {Qt::DisplayRole});
    }
}

void VirtualTableModel::setDiffHighlightMode(bool enabled) {
    if (diff_highlight_mode_ == enabled) return;
    diff_highlight_mode_ = enabled;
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

void VirtualTableModel::setHoverHighlight(const QString& column, const QString& value,
                                          bool isNull) {
    hover_highlight_col_name_ = column;
    hover_highlight_val_ = value;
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
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::IsHoverHighlightedRole});
    }
}

void VirtualTableModel::clearHoverHighlight() {
    if (hover_highlight_col_ < 0 && hover_highlight_col_name_.isEmpty()) return;
    hover_highlight_col_ = -1;
    hover_highlight_col_name_.clear();
    hover_highlight_val_.clear();
    hover_highlight_is_null_ = false;
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                         {GridRoles::IsHoverHighlightedRole});
    }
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
    old_to_new_col_.assign(n, -1);
    is_old_diff_col_.assign(n, false);
    is_new_diff_col_.assign(n, false);

    std::unordered_map<std::string, int> newColByBase;
    for (int i = 0; i < static_cast<int>(n); ++i) {
        const auto& name = columns_[static_cast<size_t>(i)].name;
        if (name == "_rollup_level") rollup_level_col_ = i;
        else if (name == "_diff_status") diff_status_col_ = i;
        else if (name == "_changed_cols") changed_cols_col_ = i;

        if (!hover_highlight_col_name_.isEmpty() && name == hover_highlight_col_name_.toStdString()) {
            hover_highlight_col_ = i;
        }
        if (name.rfind(kOldPrefix, 0) == 0) {
            is_old_diff_col_[static_cast<size_t>(i)] = true;
        } else if (name.rfind(kNewPrefix, 0) == 0) {
            is_new_diff_col_[static_cast<size_t>(i)] = true;
            newColByBase[name.substr(kNewPrefix.size())] = i;
        }
    }

    for (int i = 0; i < static_cast<int>(n); ++i) {
        if (!is_old_diff_col_[static_cast<size_t>(i)]) continue;
        const std::string base = columns_[static_cast<size_t>(i)].name.substr(kOldPrefix.size());
        auto it = newColByBase.find(base);
        if (it != newColByBase.end()) {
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
            if (!is_numeric_category(schema.category) || schema.is_code_like) continue;
            if (auto v = parseNumericHint(row[c], schema)) {
                col_max_abs_[c] = std::max(col_max_abs_[c], std::abs(*v));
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

const CellValue* VirtualTableModel::cellAt(int row, int col) const {
    if (row < 0 || col < 0 || col >= static_cast<int>(columns_.size()) ||
        static_cast<int64_t>(row) >= total_rows_) {
        return nullptr;
    }
    if (is_static_) {
        const auto r = static_cast<size_t>(row);
        const auto c = static_cast<size_t>(col);
        if (r >= static_rows_.size() || c >= static_rows_[r].size()) return nullptr;
        return &static_rows_[r][c];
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
    if (is_static_) return static_cast<size_t>(row) < static_rows_.size();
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
    const QString text = QString::fromUtf8(cell.text.data(), static_cast<qsizetype>(cell.text.size()));
    return text.contains(search_query_,
                         search_case_sensitive_ ? Qt::CaseSensitive : Qt::CaseInsensitive);
}

bool VirtualTableModel::matchesHoverHighlight(int row) const {
    if (hover_highlight_col_ < 0) return false;
    const CellValue* cell = cellAt(row, hover_highlight_col_);
    if (!cell) return false;
    if (hover_highlight_is_null_) return cell->is_null;
    if (cell->is_null) return false;
    return QString::fromUtf8(cell->text.data(), static_cast<qsizetype>(cell->text.size())) ==
           hover_highlight_val_;
}

QString VirtualTableModel::formatDisplayValue(const CellValue& cell,
                                              const ColumnSchema& schema) const {
    if (cell.is_null) return QString();
    if (thousand_sep_ && !schema.is_code_like && is_numeric_category(schema.category)) {
        const std::string formatted = format_number_grouped(cell.text, true);
        return QString::fromUtf8(formatted.data(), static_cast<qsizetype>(formatted.size()));
    }
    return compactCellPreview(cell.text);
}

std::vector<std::pair<int, int>> VirtualTableModel::findMatches(const QString& query,
                                                                bool caseSensitive,
                                                                int maxMatches) const {
    std::vector<std::pair<int, int>> matches;
    if (query.isEmpty() || columns_.empty() || total_rows_ <= 0) return matches;

    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const int colCount = static_cast<int>(columns_.size());

    if (is_static_) {
        for (int r = 0; r < static_cast<int>(static_rows_.size()); ++r) {
            const auto& row = static_rows_[static_cast<size_t>(r)];
            const int limitCol = std::min(colCount, static_cast<int>(row.size()));
            for (int c = 0; c < limitCol; ++c) {
                if (row[static_cast<size_t>(c)].is_null) continue;
                const auto& txt = row[static_cast<size_t>(c)].text;
                if (QString::fromUtf8(txt.data(), static_cast<qsizetype>(txt.size())).contains(query, cs)) {
                    matches.emplace_back(r, c);
                    if (static_cast<int>(matches.size()) >= maxMatches) return matches;
                }
            }
        }
        return matches;
    }

    std::vector<int64_t> pageIds;
    pageIds.reserve(page_cache_.size());
    for (const auto& [pid, _] : page_cache_) {
        pageIds.push_back(pid);
    }
    std::sort(pageIds.begin(), pageIds.end());

    for (int64_t pid : pageIds) {
        const auto& page = page_cache_.at(pid);
        const int64_t baseRow = pid * kPageSize;
        for (size_t lr = 0; lr < page.rows.size(); ++lr) {
            const auto& row = page.rows[lr];
            const int limitCol = std::min(colCount, static_cast<int>(row.size()));
            for (int c = 0; c < limitCol; ++c) {
                if (row[static_cast<size_t>(c)].is_null) continue;
                const auto& txt = row[static_cast<size_t>(c)].text;
                if (QString::fromUtf8(txt.data(), static_cast<qsizetype>(txt.size())).contains(query, cs)) {
                    matches.emplace_back(static_cast<int>(baseRow + static_cast<int64_t>(lr)), c);
                    if (static_cast<int>(matches.size()) >= maxMatches) return matches;
                }
            }
        }
    }
    return matches;
}

int VirtualTableModel::rollupLevelForRow(int row) const {
    if (rollup_level_col_ < 0) return 0;
    const CellValue* c = cellAt(row, rollup_level_col_);
    if (!c || c->is_null) return 0;
    if (c->numeric_hint.has_value()) {
        return static_cast<int>(*c->numeric_hint);
    }
    bool ok = false;
    int val = QString::fromStdString(c->text).toInt(&ok);
    return ok ? val : 0;
}

QString VirtualTableModel::diffStatusForRow(int row) const {
    if (diff_status_col_ < 0) return {};
    const CellValue* c = cellAt(row, diff_status_col_);
    if (!c || c->is_null) return {};
    return QString::fromUtf8(c->text.data(), static_cast<qsizetype>(c->text.size()));
}

bool VirtualTableModel::isCellChangedInDiff(int row, int col) const {
    if (!diff_highlight_mode_ || changed_cols_col_ < 0 || col < 0 ||
        col >= static_cast<int>(columns_.size())) {
        return false;
    }
    if (diffStatusForRow(row) != QStringLiteral("变更")) return false;
    const std::string baseName = stripDiffPrefix(columns_[static_cast<size_t>(col)].name);
    if (baseName.empty()) return false;
    const CellValue* changedCell = cellAt(row, changed_cols_col_);
    if (!changedCell || changedCell->is_null || changedCell->text.empty()) return false;
    return csvContainsToken(changedCell->text, baseName);
}

QVariant VirtualTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) return {};
    const int row = index.row();
    const int col = index.column();
    if (row < 0 || col < 0 || col >= static_cast<int>(columns_.size()) ||
        static_cast<int64_t>(row) >= total_rows_) {
        return {};
    }

    const auto& schema = columns_[static_cast<size_t>(col)];

    if (role == GridRoles::ColumnCategoryRole) {
        return static_cast<int>(schema.category);
    }
    if (role == GridRoles::IsCodeLikeRole) {
        return schema.is_code_like;
    }
    if (role == GridRoles::IsDiffMergedPairRole) {
        return diff_highlight_mode_ && diff_merged_mode_ && pairedNewColumnFor(col) >= 0;
    }

    const CellValue* cell = cellAt(row, col);
    if (!cell && !is_static_) {
        const int64_t pageIndex = static_cast<int64_t>(row) / kPageSize;
        schedulePageFetch(pageIndex);
        if (role == GridRoles::IsLoadingRole) return true;
        if (role == GridRoles::IsNullRole) return false;
        if (role == Qt::DisplayRole) return QStringLiteral("…");
        if (role == Qt::TextAlignmentRole) {
            return (is_numeric_category(schema.category) && !schema.is_code_like)
                       ? QVariant(int(Qt::AlignRight | Qt::AlignVCenter))
                       : QVariant(int(Qt::AlignLeft | Qt::AlignVCenter));
        }
        return {};
    }

    if (role == GridRoles::IsLoadingRole) return false;
    if (!cell) return {};

    switch (role) {
        case GridRoles::IsNullRole:
            return cell->is_null;

        case GridRoles::RawCellRole:
            return cell->is_null
                       ? QVariant()
                       : QString::fromUtf8(cell->text.data(), static_cast<qsizetype>(cell->text.size()));

        case GridRoles::NumericHintRole:
            return cell->numeric_hint.has_value() ? QVariant(*cell->numeric_hint) : QVariant();

        case GridRoles::RollupLevelRole:
            return rollupLevelForRow(row);

        case GridRoles::DiffStatusRole:
            return diff_highlight_mode_ ? diffStatusForRow(row) : QString();

        case GridRoles::IsChangedCellRole:
            return isCellChangedInDiff(row, col);

        case GridRoles::IsSearchMatchRole:
            return matchesSearch(*cell);

        case GridRoles::IsCurrentSearchMatchRole:
            return !search_query_.isEmpty() && row == search_current_row_ &&
                   col == search_current_col_;

        case GridRoles::IsHoverHighlightedRole:
            return matchesHoverHighlight(row);

        case GridRoles::InlineBarRatioRole: {
            if (!inline_data_bars_ || diff_highlight_mode_ || cell->is_null ||
                schema.is_code_like || !is_numeric_category(schema.category)) {
                return {};
            }
            const size_t cIdx = static_cast<size_t>(col);
            const bool distinctGt2 =
                (cIdx < col_profile_distinct_.size() && col_profile_distinct_[cIdx] >= 0)
                    ? (col_profile_distinct_[cIdx] > 2)
                    : (cIdx < col_sample_distinct_count_.size() &&
                       col_sample_distinct_count_[cIdx] > 2);
            if (!distinctGt2) return {};
            if (cIdx >= col_max_abs_.size() || col_max_abs_[cIdx] <= 0.0) {
                return {};
            }
            if (auto v = parseNumericHint(*cell, schema)) {
                return std::clamp(std::abs(*v) / col_max_abs_[cIdx], 0.0, 1.0);
            }
            return {};
        }

        case GridRoles::DiffNewTextRole: {
            const int newCol = pairedNewColumnFor(col);
            if (newCol < 0) return {};
            const CellValue* newCell = cellAt(row, newCol);
            if (!newCell || newCell->is_null) return QString();
            return formatDisplayValue(*newCell, columns_[static_cast<size_t>(newCol)]);
        }

        case GridRoles::DiffNewIsNullRole: {
            const int newCol = pairedNewColumnFor(col);
            if (newCol < 0) return true;
            const CellValue* newCell = cellAt(row, newCol);
            return (!newCell || newCell->is_null);
        }

        case GridRoles::DiffDeltaTextRole:
        case GridRoles::DiffDeltaSignRole: {
            const int newCol = pairedNewColumnFor(col);
            if (newCol < 0 || !is_numeric_category(schema.category) || schema.is_code_like) {
                return (role == GridRoles::DiffDeltaSignRole) ? QVariant(0) : QVariant();
            }
            const CellValue* newCell = cellAt(row, newCol);
            if (!newCell) return (role == GridRoles::DiffDeltaSignRole) ? QVariant(0) : QVariant();
            const auto oldNum = parseNumericHint(*cell, schema);
            const auto newNum = parseNumericHint(*newCell, columns_[static_cast<size_t>(newCol)]);
            if (!oldNum.has_value() || !newNum.has_value()) {
                return (role == GridRoles::DiffDeltaSignRole) ? QVariant(0) : QVariant();
            }
            const double delta = *newNum - *oldNum;
            if (role == GridRoles::DiffDeltaSignRole) {
                return (delta > 1e-12) ? 1 : ((delta < -1e-12) ? -1 : 0);
            }
            return formatDeltaNumber(delta, thousand_sep_);
        }

        case Qt::DisplayRole:
            return formatDisplayValue(*cell, schema);

        case Qt::ToolTipRole: {
            if (diff_highlight_mode_ && diff_merged_mode_ && pairedNewColumnFor(col) >= 0) {
                const int newCol = pairedNewColumnFor(col);
                const CellValue* newCell = cellAt(row, newCol);
                const QString status = diffStatusForRow(row);
                if (status == QStringLiteral("变更") && isCellChangedInDiff(row, col)) {
                    const QString oldS = cell->is_null ? QStringLiteral("NULL") : formatDisplayValue(*cell, schema);
                    const QString newS = (!newCell || newCell->is_null)
                                             ? QStringLiteral("NULL")
                                             : formatDisplayValue(*newCell, columns_[static_cast<size_t>(newCol)]);
                    return QStringLiteral("基准: %1\n对比: %2").arg(oldS, newS);
                }
            }
            if (cell->is_null) return QStringLiteral("NULL（空值）");
            if (cell->text.size() > 80 || cell->text.find('\n') != std::string::npos) {
                QString preview =
                    QString::fromUtf8(cell->text.data(),
                                      static_cast<qsizetype>(std::min<size_t>(cell->text.size(), 400)));
                if (cell->text.size() > 400) {
                    preview.append(QStringLiteral("\n…（共 %1 字节，双击或右键查看长文本）")
                                       .arg(cell->text.size()));
                }
                return preview;
            }
            return {};
        }

        case Qt::TextAlignmentRole: {
            if (is_numeric_category(schema.category) && !schema.is_code_like) {
                return int(Qt::AlignRight | Qt::AlignVCenter);
            }
            if (schema.category == LogicalCategory::Boolean) {
                return int(Qt::AlignCenter);
            }
            return int(Qt::AlignLeft | Qt::AlignVCenter);
        }

        case Qt::FontRole: {
            const bool isRollup = rollupLevelForRow(row) > 0;
            const auto& tm = ThemeManager::instance();
            if (is_numeric_category(schema.category) || schema.is_code_like ||
                schema.category == LogicalCategory::Date ||
                schema.category == LogicalCategory::Timestamp) {
                // Optically locked 13px JetBrains Mono Regular (0.07px cap-height parity with 13px IBM Plex Sans SC)
                return tm.monoFont(13.0, isRollup);
            }
            return tm.uiFont(13, isRollup);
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
        const auto& name = columns_[static_cast<size_t>(section)].name;
        return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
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
        touchPage(pageIndex);
        return;
    }
    while (page_cache_.size() >= kMaxCachedPages && !lru_order_.empty()) {
        const int64_t victim = lru_order_.back();
        lru_order_.pop_back();
        page_cache_.erase(victim);
    }
    lru_order_.push_front(pageIndex);
    page_cache_.emplace(pageIndex, CachedPage{std::move(rows), lru_order_.begin()});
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

    const size_t start = pages.size() > 2 ? pages.size() - 2 : 0;
    for (size_t i = 0; i < start; ++i) {
        pending_pages_.erase(pages[i]);
    }
    for (size_t i = start; i < pages.size(); ++i) {
        requestPageFromEngine(pages[i], /*isInitial=*/false);
    }
}

void VirtualTableModel::requestPageFromEngine(int64_t pageIndex, bool isInitial) {
    if (!engine_) return;
    const uint64_t gen = generation_;
    const int64_t offset = pageIndex * kPageSize;
    const std::string sqlStd = current_sql_.toStdString();
    const std::string grp = isInitial
                                ? (group_key_.toStdString() + ":init")
                                : (group_key_.toStdString() + ":p" + std::to_string(pageIndex & 1));

    QPointer<VirtualTableModel> self(this);
    auto handle = engine_->submit_page(
        QueryLane::Grid,
        grp,
        sqlStd,
        offset,
        kPageSize,
        /*compute_total=*/isInitial,
        [self, gen, pageIndex, isInitial](Result<QueryPage> res) {
            if (!self) return;
            auto sharedRes = std::make_shared<Result<QueryPage>>(std::move(res));
            QMetaObject::invokeMethod(
                self,
                [self, gen, pageIndex, isInitial, sharedRes]() {
                    if (!self || self->generation_ != gen) return;
                    self->pending_pages_.erase(pageIndex);

                    if (!sharedRes->has_value()) {
                        const auto& err = sharedRes->error();
                        if (err.code == ErrorCode::Cancelled) return;
                        if (isInitial) {
                            emit self->queryFailed(QString::fromStdString(err.full_message()));
                        }
                        return;
                    }

                    QueryPage page = std::move(sharedRes->value());
                    if (isInitial) {
                        self->beginResetModel();
                        self->columns_ = std::move(page.columns);
                        self->total_rows_ = (page.total_rows >= 0)
                                                ? page.total_rows
                                                : static_cast<int64_t>(page.rows.size());
                        self->page_cache_.clear();
                        self->lru_order_.clear();
                        self->col_max_abs_.assign(self->columns_.size(), 0.0);
                        self->col_sample_distinct_.assign(self->columns_.size(),
                                                          std::array<double, 3>{0.0, 0.0, 0.0});
                        self->col_sample_distinct_count_.assign(self->columns_.size(), 0);
                        self->col_profile_distinct_.assign(self->columns_.size(), -1);
                        self->detectSpecialColumns();
                        if (!page.rows.empty()) {
                            self->insertPage(0, std::move(page.rows));
                        }
                        self->endResetModel();

                        emit self->queryFinished(self->total_rows_,
                                                 static_cast<int>(self->columns_.size()),
                                                 page.elapsed_ms);
                    } else {
                        const int startRow = static_cast<int>(pageIndex * kPageSize);
                        const int rowCountReturned = static_cast<int>(page.rows.size());
                        self->insertPage(pageIndex, std::move(page.rows));
                        if (rowCountReturned > 0 && !self->columns_.empty()) {
                            const int endRow =
                                std::min(self->rowCount() - 1, startRow + rowCountReturned - 1);
                            if (startRow <= endRow) {
                                emit self->dataChanged(
                                    self->index(startRow, 0),
                                    self->index(endRow, static_cast<int>(self->columns_.size()) - 1));
                            }
                        }
                    }
                },
                Qt::QueuedConnection);
        });

    if (active_handles_.size() > 16) {
        active_handles_.erase(active_handles_.begin(), active_handles_.begin() + 8);
    }
    active_handles_.push_back(std::move(handle));
}

// ============================================================================
// GridCellDelegate — Swiss Pure-Paper Canvas
// ============================================================================

GridCellDelegate::GridCellDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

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

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::TextAntialiasing, true);

    const QRect rect = option.rect;
    const bool isSelected = (option.state & QStyle::State_Selected) != 0;
    const bool hasFocus = (option.state & QStyle::State_HasFocus) != 0;
    const bool isRowHovered = (hovered_row_ >= 0 && index.row() == hovered_row_);
    const bool isLoading = index.data(GridRoles::IsLoadingRole).toBool();
    const bool isNull = index.data(GridRoles::IsNullRole).toBool();
    const int rollupLevel = index.data(GridRoles::RollupLevelRole).toInt();
    const QString diffStatus =
        diff_highlight_mode_ ? index.data(GridRoles::DiffStatusRole).toString() : QString();
    const bool isChangedCell =
        diff_highlight_mode_ && index.data(GridRoles::IsChangedCellRole).toBool();
    const bool isMergedPair =
        diff_highlight_mode_ && diff_merged_mode_ && index.data(GridRoles::IsDiffMergedPairRole).toBool();
    const bool isSearchMatch = index.data(GridRoles::IsSearchMatchRole).toBool();
    const bool isCurrentMatch = index.data(GridRoles::IsCurrentSearchMatchRole).toBool();
    const bool isHoverBrush = index.data(GridRoles::IsHoverHighlightedRole).toBool();

    const QString headerName =
        index.model() ? index.model()->headerData(index.column(), Qt::Horizontal).toString()
                      : QString();

    // 1. Uniform Pure-Paper Canvas (ZERO zebra stripes!)
    painter->fillRect(rect, p.bg_surface);

    if (rollupLevel > 0) {
        painter->fillRect(rect, (rollupLevel > 1) ? p.accent_subtle : p.bg_subtle);
    }

    // Semantic Table Diff cell wash (calm, surgical — zero noisy yellow on unchanged cells)
    if (diff_highlight_mode_ && !diffStatus.isEmpty()) {
        if (diffStatus == QStringLiteral("新增")) {
            QColor wash = p.semantic_added_bg;
            wash.setAlpha(isDark ? 165 : 175);
            painter->fillRect(rect, wash);
        } else if (diffStatus == QStringLiteral("删除")) {
            QColor wash = p.semantic_removed_bg;
            wash.setAlpha(isDark ? 160 : 165);
            painter->fillRect(rect, wash);
        } else if (diffStatus == QStringLiteral("变更") && isChangedCell) {
            QColor wash = p.semantic_changed_bg;
            wash.setAlpha(isDark ? 185 : 210);
            painter->fillRect(rect, wash);
        }
    }

    // 0ms Cross-Brushing highlight from ExploratoryChartWidget
    if (isHoverBrush) {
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
    if (isSearchMatch) {
        const QColor matchColor = isCurrentMatch
                                      ? (isDark ? QColor(230, 162, 60, 145)
                                                : QColor(230, 162, 60, 150))
                                      : (isDark ? QColor(230, 162, 60, 68)
                                                : QColor(245, 200, 100, 115));
        painter->fillRect(rect, matchColor);
    }

    // Whisper-quiet inline right-anchored numeric magnitude bar
    // Flat 6% Light / 9% Dark neutral graphite-stone wash (ZERO blue tint, ZERO gradient, ZERO right tick)
    const QVariant barRatioVar = index.data(GridRoles::InlineBarRatioRole);
    if (barRatioVar.isValid() && !isLoading && !isNull && !diff_highlight_mode_) {
        const double ratio = std::clamp(barRatioVar.toDouble(), 0.0, 1.0);
        if (ratio > 0.001) {
            const int availW = std::max(0, rect.width() - 16);
            const double barW = std::max(2.0, availW * ratio);
            QColor barCol = p.text_primary;
            barCol.setAlphaF(isDark ? 0.09 : 0.06);
            painter->setPen(Qt::NoPen);
            painter->setBrush(barCol);
            painter->drawRoundedRect(
                QRectF(rect.right() - 8.0 - barW, rect.top() + 5.0, barW, rect.height() - 10.0),
                2.0, 2.0);
        }
    }

    // Calm Mineral Petrol selection wash
    if (isSelected) {
        QColor sel = p.bg_selection;
        if (diff_highlight_mode_ && !diffStatus.isEmpty() && diffStatus != QStringLiteral("一致")) {
            sel.setAlpha(155);
        }
        painter->fillRect(rect, sel);
    }

    // Whisper 1px horizontal-only grid rule (0px vertical cell borders!)
    painter->setPen(QPen(p.grid_line, 1.0));
    painter->drawLine(rect.bottomLeft(), rect.bottomRight());

    // Left 2px semantic row indicator bar on col 0 in Table Diff or Cross-Brushing
    if (index.column() == 0) {
        if (diff_highlight_mode_ && !diffStatus.isEmpty()) {
            if (diffStatus == QStringLiteral("新增")) {
                painter->fillRect(QRectF(rect.left(), rect.top(), 2.5, rect.height()), p.semantic_added);
            } else if (diffStatus == QStringLiteral("删除")) {
                painter->fillRect(QRectF(rect.left(), rect.top(), 2.5, rect.height()), p.semantic_removed);
            } else if (diffStatus == QStringLiteral("变更")) {
                painter->fillRect(QRectF(rect.left(), rect.top(), 2.5, rect.height()), p.semantic_changed);
            }
        } else if (isHoverBrush) {
            painter->fillRect(QRectF(rect.left(), rect.top(), 2.0, rect.height()), p.accent);
        }
    }

    // Changed cell left 2px ochre hairline
    if (isChangedCell) {
        painter->fillRect(QRectF(rect.left(), rect.top(), 2.0, rect.height()), p.semantic_changed);
    }

    // ROLLUP subtotal/grand total top divider
    if (rollupLevel > 0) {
        painter->setPen(QPen(p.border_strong, 1.0));
        painter->drawLine(rect.topLeft(), rect.topRight());
    }

    // Active focus / search match crisp 1.5px accent frame
    if (isCurrentMatch) {
        painter->setPen(QPen(p.accent, 1.6));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRectF(rect).adjusted(1.0, 1.0, -1.0, -1.0));
    } else if (hasFocus && isSelected) {
        painter->setPen(QPen(p.accent, 1.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRectF(rect).adjusted(0.75, 0.75, -0.75, -0.75));
    }

    // 2. Foreground Content (12px horizontal padding)
    const QRect contentRect = rect.adjusted(12, 0, -12, 0);
    const int align = index.data(Qt::TextAlignmentRole).toInt();

    if (isLoading) {
        const int barW = std::clamp(contentRect.width() * 58 / 100, 24, 92);
        const int barH = 7;
        const int barX = (align & Qt::AlignRight) ? (contentRect.right() - barW) : contentRect.left();
        const int barY = rect.center().y() - barH / 2;
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.bg_recessed);
        painter->drawRoundedRect(QRect(barX, barY, barW, barH), 3.5, 3.5);
        painter->restore();
        return;
    }

    // _diff_status: subtle paper-tinted editorial tag with 12px semantic text
    if (diff_highlight_mode_ && headerName == QStringLiteral("_diff_status") && !diffStatus.isEmpty()) {
        QColor pillBg = p.bg_recessed;
        QColor pillFg = p.text_muted;
        QColor pillBorder = Qt::transparent;
        if (diffStatus == QStringLiteral("新增")) {
            pillBg = p.semantic_added_bg;
            pillFg = p.semantic_added;
            pillBorder = p.semantic_added;
            pillBorder.setAlpha(85);
        } else if (diffStatus == QStringLiteral("删除")) {
            pillBg = p.semantic_removed_bg;
            pillFg = p.semantic_removed;
            pillBorder = p.semantic_removed;
            pillBorder.setAlpha(85);
        } else if (diffStatus == QStringLiteral("变更")) {
            pillBg = p.semantic_changed_bg;
            pillFg = p.semantic_changed;
            pillBorder = p.semantic_changed;
            pillBorder.setAlpha(95);
        }

        const QFont badgeFont = tm.captionFont(12, true);
        painter->setFont(badgeFont);
        const QFontMetrics fm(badgeFont);
        const int pillW = std::min(contentRect.width(), fm.horizontalAdvance(diffStatus) + 14);
        const int pillH = 20;
        const QRect pillRect(contentRect.left(), rect.center().y() - pillH / 2, pillW, pillH);

        painter->setPen(pillBorder.alpha() > 0 ? QPen(pillBorder, 0.9) : Qt::NoPen);
        painter->setBrush(pillBg);
        painter->drawRoundedRect(pillRect, 4.0, 4.0);
        painter->setPen(pillFg);
        painter->drawText(pillRect, Qt::AlignCenter, diffStatus);
        painter->restore();
        return;
    }

    // _changed_cols: quiet 12px editorial field list or clean —
    if (diff_highlight_mode_ && headerName == QStringLiteral("_changed_cols")) {
        const QString rawChanged = index.data(Qt::DisplayRole).toString().trimmed();
        if (isNull || rawChanged.isEmpty()) {
            painter->setFont(tm.uiFont(13, false));
            painter->setPen(p.text_faint);
            painter->drawText(contentRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("—"));
            painter->restore();
            return;
        }
        const QStringList parts = rawChanged.split(QLatin1Char(','), Qt::SkipEmptyParts);
        const QFont chipFont = tm.monoFont(12.0, false);
        const QFontMetrics chipFm(chipFont);
        painter->setFont(chipFont);

        int curX = contentRect.left();
        const int chipH = 20;
        const int chipY = rect.center().y() - chipH / 2;

        for (int i = 0; i < parts.size(); ++i) {
            const QString tok = parts[i].trimmed();
            if (tok.isEmpty()) continue;
            const int chipW = chipFm.horizontalAdvance(tok) + 10;
            const int remaining = parts.size() - i;
            if (i > 0 && curX + chipW > contentRect.right() - (remaining > 1 ? 28 : 0)) {
                const QString more = QStringLiteral("+%1").arg(remaining);
                const int moreW = chipFm.horizontalAdvance(more) + 8;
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
                              chipFm.elidedText(tok, Qt::ElideRight, std::max(0, drawW - 8)));
            curX += drawW + 4;
        }
        painter->restore();
        return;
    }

    // Editorial Table Diff ("old → new  +delta") on paired 旧__X columns — ZERO inset pill-boxes!
    if (isMergedPair && !diffStatus.isEmpty()) {
        const QVariant fontVar = index.data(Qt::FontRole);
        QFont baseFont = fontVar.isValid() ? qvariant_cast<QFont>(fontVar) : tm.uiFont(13);
        const int drawAlign = (align != 0) ? align : int(Qt::AlignLeft | Qt::AlignVCenter);

        if (diffStatus == QStringLiteral("一致")) {
            if (isNull) {
                drawNullPill(painter, contentRect, drawAlign, tm, p, isDark);
            } else {
                painter->setFont(baseFont);
                QColor mutedInk = p.text_primary;
                mutedInk.setAlphaF(0.76);
                painter->setPen(mutedInk);
                const QString txt = index.data(Qt::DisplayRole).toString();
                painter->drawText(contentRect, drawAlign,
                                  QFontMetrics(baseFont).elidedText(
                                      txt, Qt::ElideRight, std::max(0, contentRect.width())));
            }
            painter->restore();
            return;
        }

        if (diffStatus == QStringLiteral("新增")) {
            const bool newNull = index.data(GridRoles::DiffNewIsNullRole).toBool();
            if (newNull) {
                drawNullPill(painter, contentRect, drawAlign, tm, p, isDark);
            } else {
                QFont addFont = baseFont;
                addFont.setWeight(QFont::Medium);
                painter->setFont(addFont);
                painter->setPen(p.semantic_added);
                const QString newTxt = index.data(GridRoles::DiffNewTextRole).toString();
                painter->drawText(contentRect, drawAlign,
                                  QFontMetrics(addFont).elidedText(
                                      newTxt, Qt::ElideRight, std::max(0, contentRect.width())));
            }
            painter->restore();
            return;
        }

        if (diffStatus == QStringLiteral("删除")) {
            if (isNull) {
                drawNullPill(painter, contentRect, drawAlign, tm, p, isDark);
            } else {
                QFont delFont = baseFont;
                delFont.setStrikeOut(true);
                painter->setFont(delFont);
                QColor delInk = p.semantic_removed;
                delInk.setAlphaF(0.86);
                painter->setPen(delInk);
                const QString oldTxt = index.data(Qt::DisplayRole).toString();
                painter->drawText(contentRect, drawAlign,
                                  QFontMetrics(delFont).elidedText(
                                      oldTxt, Qt::ElideRight, std::max(0, contentRect.width())));
            }
            painter->restore();
            return;
        }

        if (diffStatus == QStringLiteral("变更")) {
            if (!isChangedCell) {
                // Unchanged column on a changed row: calm neutral value, ZERO yellow clutter
                if (isNull) {
                    drawNullPill(painter, contentRect, drawAlign, tm, p, isDark);
                } else {
                    painter->setFont(baseFont);
                    QColor calmInk = p.text_primary;
                    calmInk.setAlphaF(0.76);
                    painter->setPen(calmInk);
                    const QString txt = index.data(Qt::DisplayRole).toString();
                    painter->drawText(contentRect, drawAlign,
                                      QFontMetrics(baseFont).elidedText(
                                          txt, Qt::ElideRight, std::max(0, contentRect.width())));
                }
                painter->restore();
                return;
            }

            // Changed column: muted strikethrough old + ochre → + razor-sharp text_primary DemiBold new + clean tabular Patina/Vermilion delta (ZERO inset pill-boxes!)
            const QString oldTxt =
                isNull ? QStringLiteral("NULL") : index.data(Qt::DisplayRole).toString();
            const bool newNull = index.data(GridRoles::DiffNewIsNullRole).toBool();
            const QString newTxt = newNull ? QStringLiteral("NULL")
                                           : index.data(GridRoles::DiffNewTextRole).toString();
            const QString deltaTxt = index.data(GridRoles::DiffDeltaTextRole).toString();
            const int deltaSign = index.data(GridRoles::DiffDeltaSignRole).toInt();

            QFont oldFont = baseFont;
            oldFont.setStrikeOut(!isNull);
            QFont arrowFont = tm.captionFont(12, false);
            QFont newFont = baseFont;
            newFont.setWeight(QFont::DemiBold);
            QFont deltaFont = tm.monoFont(12.0, true);

            const QFontMetrics oldFm(oldFont);
            const QFontMetrics arrowFm(arrowFont);
            const QFontMetrics newFm(newFont);
            const QFontMetrics deltaFm(deltaFont);

            const QString arrow = QStringLiteral(" → ");
            const int oldW = oldFm.horizontalAdvance(oldTxt);
            const int arrowW = arrowFm.horizontalAdvance(arrow);
            const int newW = newFm.horizontalAdvance(newTxt);
            const int deltaGap = 8;
            const int deltaW = deltaTxt.isEmpty() ? 0 : (deltaGap + deltaFm.horizontalAdvance(deltaTxt));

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

                painter->setFont(arrowFont);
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
                    const int dTextW = deltaFm.horizontalAdvance(deltaTxt) + 2;
                    painter->setFont(deltaFont);
                    painter->setPen(deltaSign > 0 ? p.semantic_added : p.semantic_removed);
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
    if (isNull) {
        drawNullPill(painter, contentRect, align, tm, p, isDark);
        painter->restore();
        return;
    }

    // Standard text / optically locked 13px JetBrains Mono Regular numerals
    const QVariant fontVar = index.data(Qt::FontRole);
    QFont cellFont = fontVar.isValid() ? qvariant_cast<QFont>(fontVar) : tm.uiFont(13);
    if (rollupLevel > 0 || isChangedCell) {
        cellFont.setWeight(QFont::DemiBold);
    }
    painter->setFont(cellFont);

    QColor textColor = p.text_primary;
    const auto cat = static_cast<LogicalCategory>(index.data(GridRoles::ColumnCategoryRole).toInt());
    const bool isCodeLike = index.data(GridRoles::IsCodeLikeRole).toBool();
    const QVariant numVar = index.data(GridRoles::NumericHintRole);

    if (diff_highlight_mode_ && !diffStatus.isEmpty()) {
        if (diffStatus == QStringLiteral("新增")) {
            textColor = p.semantic_added;
        } else if (diffStatus == QStringLiteral("删除")) {
            textColor = p.semantic_removed;
        } else if (diffStatus == QStringLiteral("一致")) {
            textColor.setAlphaF(0.76);
        } else if (isChangedCell) {
            if (headerName.startsWith(QStringLiteral("新__"))) {
                textColor = p.text_primary;
            } else if (headerName.startsWith(QStringLiteral("旧__"))) {
                textColor = p.text_secondary;
            }
        }
    } else if (is_numeric_category(cat) && !isCodeLike && numVar.isValid()) {
        const double v = numVar.toDouble();
        if (v < 0.0) {
            textColor = p.semantic_removed;
        } else if (std::abs(v) < 1e-12) {
            textColor.setAlphaF(0.52);
        }
    }

    painter->setPen(textColor);

    const QString text = index.data(Qt::DisplayRole).toString();
    const QFontMetrics fm(cellFont);
    const QString elided = fm.elidedText(text, Qt::ElideRight, std::max(0, contentRect.width()));
    const int drawAlign = (align != 0) ? align : int(Qt::AlignLeft | Qt::AlignVCenter);
    painter->drawText(contentRect, drawAlign, elided);

    painter->restore();
}

} // namespace aurry::ui
