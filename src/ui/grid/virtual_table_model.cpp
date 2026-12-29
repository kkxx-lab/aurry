#include "ui/grid/virtual_table_model.hpp"

#include "core/sql_utils.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QFontMetrics>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <limits>

namespace aurry::ui {

namespace {

constexpr int kMaxDisplayTextChars = 280;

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
    // 兼容 "旧__col" / "新__col" 命名约定
    static constexpr std::string_view kOldPrefix = "旧__";
    static constexpr std::string_view kNewPrefix = "新__";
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
    detectSpecialColumns();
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

    beginResetModel();
    columns_.clear();
    total_rows_ = 0;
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
    for (int i = 0; i < static_cast<int>(columns_.size()); ++i) {
        const auto& name = columns_[static_cast<size_t>(i)].name;
        if (name == "_rollup_level") rollup_level_col_ = i;
        else if (name == "_diff_status") diff_status_col_ = i;
        else if (name == "_changed_cols") changed_cols_col_ = i;
    }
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

    // 虚拟模式：按页号升序搜索当前已缓存的全部页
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

        case Qt::DisplayRole: {
            if (cell->is_null) return QString();
            if (thousand_sep_ && !schema.is_code_like && is_numeric_category(schema.category)) {
                const std::string formatted = format_number_grouped(cell->text, true);
                return QString::fromUtf8(formatted.data(), static_cast<qsizetype>(formatted.size()));
            }
            return compactCellPreview(cell->text);
        }

        case Qt::ToolTipRole: {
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
                return tm.monoFont(12.5, isRollup);
            }
            return tm.uiFont(12, isRollup);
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

    // 仅请求队列末端的最多 2 个最新页（对应快速滚动场景的当前可视窗口）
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
                        if (!page.rows.empty()) {
                            self->insertPage(0, std::move(page.rows));
                        }
                        self->detectSpecialColumns();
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
// GridCellDelegate
// ============================================================================

GridCellDelegate::GridCellDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

QSize GridCellDelegate::sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const {
    QSize s = QStyledItemDelegate::sizeHint(option, index);
    s.setHeight(28);
    return s;
}

void GridCellDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                             const QModelIndex& index) const {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect rect = option.rect;
    const bool isSelected = (option.state & QStyle::State_Selected) != 0;
    const bool hasFocus = (option.state & QStyle::State_HasFocus) != 0;
    const bool isLoading = index.data(GridRoles::IsLoadingRole).toBool();
    const bool isNull = index.data(GridRoles::IsNullRole).toBool();
    const int rollupLevel = index.data(GridRoles::RollupLevelRole).toInt();
    const QString diffStatus =
        diff_highlight_mode_ ? index.data(GridRoles::DiffStatusRole).toString() : QString();
    const bool isChangedCell =
        diff_highlight_mode_ && index.data(GridRoles::IsChangedCellRole).toBool();
    const bool isSearchMatch = index.data(GridRoles::IsSearchMatchRole).toBool();
    const bool isCurrentMatch = index.data(GridRoles::IsCurrentSearchMatchRole).toBool();

    const QString headerName =
        index.model() ? index.model()->headerData(index.column(), Qt::Horizontal).toString()
                      : QString();

    // 1. 背景色层次计算（超淡斑马纹，纯净通透）
    QColor bg = (index.row() % 2 == 1)
                    ? (isDark ? QColor("#151921") : QColor("#FAFBFD"))
                    : p.bg_surface;

    if (rollupLevel > 0) {
        bg = (rollupLevel > 1) ? p.accent_subtle : p.bg_subtle;
    }

    if (diff_highlight_mode_ && !diffStatus.isEmpty()) {
        if (diffStatus == QStringLiteral("新增")) {
            bg = p.semantic_added_bg;
        } else if (diffStatus == QStringLiteral("删除")) {
            bg = p.semantic_removed_bg;
        } else if (diffStatus == QStringLiteral("变更")) {
            if (isChangedCell) {
                bg = p.semantic_changed_bg;
            } else {
                QColor soft = p.semantic_changed_bg;
                soft.setAlpha(isDark ? 120 : 130);
                bg = p.bg_surface;
                painter->fillRect(rect, bg);
                painter->fillRect(rect, soft);
                bg = QColor(); // 已手动叠加
            }
        }
    }

    if (bg.isValid()) {
        painter->fillRect(rect, bg);
    }

    if (isSearchMatch) {
        const QColor matchColor = isCurrentMatch
                                      ? (isDark ? QColor(245, 158, 11, 130)
                                                : QColor(251, 191, 36, 150))
                                      : (isDark ? QColor(202, 138, 4, 70)
                                                : QColor(254, 240, 138, 130));
        painter->fillRect(rect, matchColor);
    }

    if (isSelected) {
        QColor sel = p.bg_selection;
        if (diff_highlight_mode_ && !diffStatus.isEmpty() && diffStatus != QStringLiteral("一致")) {
            sel.setAlpha(155);
        }
        painter->fillRect(rect, sel);
    }

    // 超淡发丝横线 + 极弱纵线（Linear/Airtable 级呼吸通透感，取代默认生硬格线）
    QColor hLine = p.border_hairline;
    hLine.setAlpha(isDark ? 150 : 180);
    painter->setPen(QPen(hLine, 1.0));
    painter->drawLine(rect.bottomLeft(), rect.bottomRight());

    QColor vLine = p.border_hairline;
    vLine.setAlpha(isDark ? 72 : 95);
    painter->setPen(QPen(vLine, 1.0));
    painter->drawLine(rect.topRight(), rect.bottomRight());

    // 变更单元格左侧 2.5px 琥珀色强调条
    if (isChangedCell) {
        painter->fillRect(QRectF(rect.left(), rect.top(), 2.5, rect.height()), p.semantic_changed);
    }

    // ROLLUP 小计/总计行顶部分隔线
    if (rollupLevel > 0) {
        painter->setPen(QPen(p.border_strong, 1.0));
        painter->drawLine(rect.topLeft(), rect.topRight());
    }

    // 当前查找命中强调框或活动单元格精致 1.5px 靛蓝焦点框
    if (isCurrentMatch) {
        painter->setPen(QPen(p.accent, 1.6));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRectF(rect).adjusted(1.0, 1.0, -1.0, -1.0));
    } else if (hasFocus && isSelected) {
        painter->setPen(QPen(p.accent, 1.5));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(QRectF(rect).adjusted(0.75, 0.75, -0.75, -0.75));
    }

    // 2. 前景内容绘制
    const QRect contentRect = rect.adjusted(10, 0, -10, 0);
    const int align = index.data(Qt::TextAlignmentRole).toInt();

    if (isLoading) {
        const int barW = std::clamp(contentRect.width() * 6 / 10, 24, 96);
        const int barH = 8;
        const int barX = (align & Qt::AlignRight) ? (contentRect.right() - barW) : contentRect.left();
        const int barY = rect.center().y() - barH / 2;
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.border_hairline);
        painter->drawRoundedRect(QRect(barX, barY, barW, barH), 4.0, 4.0);
        painter->restore();
        return;
    }

    // _diff_status 列绘制语义胶囊徽章
    if (diff_highlight_mode_ && headerName == QStringLiteral("_diff_status") && !diffStatus.isEmpty()) {
        QColor pillBg = p.bg_subtle;
        QColor pillFg = p.text_secondary;
        QColor pillBorder = p.border_hairline;
        if (diffStatus == QStringLiteral("新增")) {
            pillBg = p.semantic_added_bg;
            pillFg = p.semantic_added;
            pillBorder = p.semantic_added;
        } else if (diffStatus == QStringLiteral("删除")) {
            pillBg = p.semantic_removed_bg;
            pillFg = p.semantic_removed;
            pillBorder = p.semantic_removed;
        } else if (diffStatus == QStringLiteral("变更")) {
            pillBg = p.semantic_changed_bg;
            pillFg = p.semantic_changed;
            pillBorder = p.semantic_changed;
        }
        pillBorder.setAlpha(110);

        const QFont badgeFont = tm.uiFont(11, true);
        painter->setFont(badgeFont);
        const QFontMetrics fm(badgeFont);
        const int pillW = std::min(contentRect.width(), fm.horizontalAdvance(diffStatus) + 14);
        const int pillH = 18;
        const QRect pillRect(contentRect.left(), rect.center().y() - pillH / 2, pillW, pillH);

        painter->setPen(QPen(pillBorder, 1.0));
        painter->setBrush(pillBg);
        painter->drawRoundedRect(pillRect, 9.0, 9.0);
        painter->setPen(pillFg);
        painter->drawText(pillRect, Qt::AlignCenter, diffStatus);
        painter->restore();
        return;
    }

    // NULL 值圆角浅灰胶囊（清晰区分空字符串 ""）
    if (isNull) {
        const QFont nullFont = tm.monoFont(10.0, false);
        painter->setFont(nullFont);
        const QString nullLabel = QStringLiteral("NULL");
        const QFontMetrics fm(nullFont);
        const int pillW = fm.horizontalAdvance(nullLabel) + 10;
        const int pillH = 16;
        int pillX = contentRect.left();
        if (align & Qt::AlignRight) {
            pillX = contentRect.right() - pillW;
        } else if (align & Qt::AlignHCenter) {
            pillX = contentRect.center().x() - pillW / 2;
        }
        pillX = std::max(contentRect.left(), pillX);
        const QRect pillRect(pillX, rect.center().y() - pillH / 2,
                             std::min(pillW, contentRect.width()), pillH);

        painter->setPen(Qt::NoPen);
        QColor pillBg = isDark ? QColor(255, 255, 255, 13) : QColor(15, 23, 42, 11);
        painter->setBrush(pillBg);
        painter->drawRoundedRect(pillRect, 4.0, 4.0);
        painter->setPen(p.text_muted);
        painter->drawText(pillRect, Qt::AlignCenter, nullLabel);
        painter->restore();
        return;
    }

    // 常规文本/精确等宽数值绘制
    const QVariant fontVar = index.data(Qt::FontRole);
    QFont cellFont = fontVar.isValid() ? qvariant_cast<QFont>(fontVar) : tm.uiFont(12);
    if (rollupLevel > 0 || isChangedCell) {
        cellFont.setWeight(QFont::DemiBold);
    }
    painter->setFont(cellFont);

    QColor textColor = p.text_primary;
    if (diff_highlight_mode_ && !diffStatus.isEmpty()) {
        if (diffStatus == QStringLiteral("新增")) {
            textColor = p.semantic_added;
        } else if (diffStatus == QStringLiteral("删除")) {
            textColor = p.semantic_removed;
        } else if (isChangedCell) {
            if (headerName.startsWith(QStringLiteral("新__"))) {
                textColor = p.semantic_changed;
            } else if (headerName.startsWith(QStringLiteral("旧__"))) {
                textColor = p.text_secondary;
            }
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
