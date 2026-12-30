#include "core/compiler_hints.hpp"
#include "core/sql_utils.hpp"
#include "tests/test_harness.hpp"
#include "ui/common/fast_format.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/common/motion.hpp"
#include "ui/common/ui_channel_scope.hpp"
#include "ui/grid/virtual_table_model.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QSignalSpy>
#include <QTest>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace aurry;
using namespace aurry::ui;

bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!pred() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
        QTest::qWait(4);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
    return pred();
}

// Minimal async engine supporting both exact-total and deferred-COUNT(*) modes + prefix cancel tracking
class AsyncProbeEngine final : public IQueryEngine {
public:
    AsyncProbeEngine() {
        worker_ = std::thread([this]() { loop(); });
    }
    ~AsyncProbeEngine() override {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    int64_t simulatedTotalRows = 120;
    bool deferTotalOnFullPage = true;
    std::atomic<int> countCalls{0};
    std::atomic<int> prefixCancelCalls{0};
    std::atomic<int> pageDelayMs{0};

    Result<void> open_scratch() override { return Result<void>::ok(); }
    Result<void> open_file(std::string_view) override { return Result<void>::ok(); }
    Result<void> save_as(std::string_view) override { return Result<void>::ok(); }
    Result<void> checkpoint() override { return Result<void>::ok(); }
    WorkspaceInfo workspace_info() const override { return WorkspaceInfo{}; }
    Result<QueryResultTable> execute_sync(std::string_view, int64_t) override {
        return QueryResultTable{};
    }
    Result<void> execute_ddl(std::string_view) override { return Result<void>::ok(); }

    Result<QueryPage> fetch_page_sync(std::string_view sql, int64_t offset, int64_t limit,
                                      bool compute_total) override {
        QueryPage page;
        const bool altSchema = (sql.find("ALT_SCHEMA") != std::string_view::npos);
        if (altSchema) {
            page.columns = {
                {"dept", "VARCHAR", LogicalCategory::Text, false, false},
                {"total_amt", "DOUBLE", LogicalCategory::Float, false, false},
            };
        } else {
            page.columns = {
                {"id", "VARCHAR", LogicalCategory::Text, false, true},
                {"amount", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
            };
        }
        page.offset = offset;
        const int64_t end = std::min(simulatedTotalRows, offset + limit);
        for (int64_t r = offset; r < end; ++r) {
            if (altSchema) {
                page.rows.push_back({
                    CellValue::from_text("D" + std::to_string(r)),
                    CellValue::from_text(std::to_string(r * 100), static_cast<double>(r * 100)),
                });
            } else {
                const double amt = static_cast<double>((r + 1) * 1250) + 0.50;
                page.rows.push_back({
                    CellValue::from_text("000" + std::to_string(r + 1)),
                    CellValue::from_text(std::to_string((r + 1) * 1250) + ".50", amt),
                });
            }
        }
        const bool full = static_cast<int64_t>(page.rows.size()) >= limit;
        if (!compute_total || (deferTotalOnFullPage && full)) {
            page.total_rows = -1;
        } else {
            page.total_rows = simulatedTotalRows;
        }
        page.elapsed_ms = 2.4;
        return page;
    }

    QueryHandle submit_query(QueryLane, std::string, std::string, int64_t,
                             std::function<void(Result<QueryResultTable>)> on_done) override {
        auto slot = std::make_shared<CancelSlot>();
        enqueue([slot, cb = std::move(on_done)]() {
            if (slot->is_cancelled()) {
                cb(Result<QueryResultTable>::err(ErrorCode::Cancelled, "cancelled"));
                return;
            }
            cb(QueryResultTable{});
        });
        return QueryHandle(slot);
    }

    QueryHandle submit_page(QueryLane, std::string, std::string sql, int64_t offset, int64_t limit,
                            bool compute_total,
                            std::function<void(Result<QueryPage>)> on_done) override {
        auto slot = std::make_shared<CancelSlot>();
        enqueue([this, slot, sql = std::move(sql), offset, limit, compute_total,
                 cb = std::move(on_done)]() {
            const int delay = pageDelayMs.load(std::memory_order_relaxed);
            if (delay > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(delay));
            }
            if (slot->is_cancelled()) {
                cb(Result<QueryPage>::err(ErrorCode::Cancelled, "cancelled"));
                return;
            }
            cb(fetch_page_sync(sql, offset, limit, compute_total));
        });
        return QueryHandle(slot);
    }

    QueryHandle submit_count_rows(QueryLane, std::string, std::string,
                                  std::function<void(Result<int64_t>)> on_done) override {
        auto slot = std::make_shared<CancelSlot>();
        enqueue([this, slot, cb = std::move(on_done)]() {
            if (slot->is_cancelled()) {
                cb(Result<int64_t>::err(ErrorCode::Cancelled, "cancelled"));
                return;
            }
            countCalls.fetch_add(1, std::memory_order_relaxed);
            cb(simulatedTotalRows);
        });
        return QueryHandle(slot);
    }

    void cancel_group(std::string_view) override {}
    void cancel_prefix(std::string_view) override {
        prefixCancelCalls.fetch_add(1, std::memory_order_relaxed);
    }

    Result<std::vector<ColumnSchema>> describe_sql(std::string_view) override {
        return std::vector<ColumnSchema>{};
    }
    Result<std::vector<RelationInfo>> list_relations() override {
        return std::vector<RelationInfo>{};
    }
    Result<int64_t> count_rows(std::string_view) override { return simulatedTotalRows; }
    Result<std::vector<ColumnBriefProfile>> profile_columns_brief(std::string_view,
                                                                  int32_t) override {
        return std::vector<ColumnBriefProfile>{};
    }
    Result<ColumnFullProfile> profile_column_full(std::string_view, std::string_view,
                                                  int32_t) override {
        return ColumnFullProfile{};
    }
    Result<JoinPreflightReport> analyze_join(std::string_view, std::string_view,
                                             const std::vector<JoinKeyPair>&,
                                             JoinType = JoinType::Left) override {
        return JoinPreflightReport{};
    }
    Result<ExplainNode> explain_analyze(std::string_view) override { return ExplainNode{}; }
    Result<std::unique_ptr<IRowAppender>> create_appender(std::string_view,
                                                          const std::vector<ColumnSchema>&,
                                                          bool) override {
        return Result<std::unique_ptr<IRowAppender>>::err(ErrorCode::InternalError, "unused");
    }
    Result<WorkspaceState> load_workspace_state() override { return WorkspaceState{}; }
    Result<void> save_workspace_state(const WorkspaceState&) override { return Result<void>::ok(); }
    std::string temp_directory() const override { return "/tmp"; }

private:
    void enqueue(std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            q_.push_back(std::move(fn));
        }
        cv_.notify_one();
    }

    void loop() {
        while (true) {
            std::function<void()> fn;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this]() { return stop_ || !q_.empty(); });
                if (stop_ && q_.empty()) break;
                fn = std::move(q_.front());
                q_.pop_front();
            }
            if (fn) fn();
        }
    }

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    bool stop_ = false;
    std::thread worker_;
};

void testCoreFastUtils() {
    // 1. TransparentStringHash heterogeneous lookup
    StringMap<int> map;
    map.emplace("revenue", 100);
    map.emplace("profit", 250);
    const std::string_view keySv = "revenue";
    auto it = map.find(keySv);
    AURRY_EXPECT_TRUE(it != map.end());
    AURRY_EXPECT_EQ(it->second, 100);

    // 2. Portable parse_double_ascii & parse_int64_ascii (zero <xlocale.h> in caller)
    auto d1 = parse_double_ascii("  -12,345.75  ", true);
    AURRY_EXPECT_TRUE(d1.has_value());
    AURRY_EXPECT_TRUE(std::abs(*d1 - (-12345.75)) < 1e-9);
    AURRY_EXPECT_FALSE(parse_double_ascii("12,345.75", false).has_value());
    AURRY_EXPECT_FALSE(parse_double_ascii("NaN", false).has_value());
    AURRY_EXPECT_FALSE(parse_double_ascii("inf", false).has_value());
    AURRY_EXPECT_FALSE(parse_double_ascii("12abc", false).has_value());

    auto i1 = parse_int64_ascii("  -9876543210  ");
    AURRY_EXPECT_TRUE(i1.has_value());
    AURRY_EXPECT_EQ(*i1, -9876543210LL);
    AURRY_EXPECT_FALSE(parse_int64_ascii("12.34").has_value());

    // 3. Zero-alloc std::to_chars integer grouping + delta formatting
    AURRY_EXPECT_EQ(formatIntGroupedQ(0).toStdString(), std::string("0"));
    AURRY_EXPECT_EQ(formatIntGroupedQ(1234567890LL).toStdString(), std::string("1,234,567,890"));
    AURRY_EXPECT_EQ(formatIntGroupedQ(-42000LL).toStdString(), std::string("-42,000"));
    AURRY_EXPECT_EQ(formatDeltaNumberQ(1500.0, true).toStdString(), std::string("+1,500"));
    AURRY_EXPECT_EQ(formatDeltaNumberQ(-1234.5, true).toStdString(), std::string("-1,234.50"));

    // 4. generate_id uniqueness & prefix without std::ostringstream
    const std::string id1 = generate_id("stp");
    const std::string id2 = generate_id("stp");
    AURRY_EXPECT_TRUE(id1.starts_with("stp_"));
    AURRY_EXPECT_TRUE(id1 != id2);
}

void testHiDpiAndMotionAndIconCache() {
    // 1. HiDPI device-pixel snapping across 1x, 1.25x, 1.5x, 1.75x, 2x, 3x
    for (qreal dpr : {1.0, 1.25, 1.5, 1.75, 2.0, 3.0}) {
        const qreal snappedEdge = snapToDevicePixel(13.3, dpr);
        const qreal physEdge = snappedEdge * dpr;
        AURRY_EXPECT_TRUE(std::abs(physEdge - std::round(physEdge)) < 1e-6);

        const qreal snappedHair = snapHairlineCoord(10.0, dpr);
        const qreal physCenter = snappedHair * dpr;
        AURRY_EXPECT_TRUE(std::abs(physCenter - (std::floor(physCenter) + 0.5)) < 1e-6);
    }

    // 2. Offscreen determinism: motionDuration() MUST be exact 0ms under QT_QPA_PLATFORM=offscreen!
    AURRY_EXPECT_TRUE(isReducedMotionEnabled());
    AURRY_EXPECT_EQ(motionDuration(160), 0);
    AURRY_EXPECT_EQ(motionDuration(kMotionToastMs), 0);

    // 3. QPixmapCache vector icon & BrandMark caching + fractional DPR support
    QPixmapCache::clear();
    const QColor col("#2E60DA");
    const QPixmap p1 = renderIconPixmap(IconId::Filter, col, 16, 1.55, 2.0);
    const QPixmap p2 = renderIconPixmap(IconId::Filter, col, 16, 1.55, 2.0);
    AURRY_EXPECT_FALSE(p1.isNull());
    AURRY_EXPECT_EQ(p1.width(), 32);
    AURRY_EXPECT_EQ(p1.cacheKey(), p2.cacheKey()); // Cache hit returns identical QPixmap!

    const QPixmap p15 = renderIconPixmap(IconId::Filter, col, 16, 1.55, 1.5);
    AURRY_EXPECT_EQ(p15.width(), 24);
    AURRY_EXPECT_TRUE(std::abs(p15.devicePixelRatio() - 1.5) < 1e-6);

    const QPixmap bmL1 = renderBrandMark(24, false, 2.0);
    const QPixmap bmL2 = renderBrandMark(24, false, 2.0);
    const QPixmap bmD = renderBrandMark(24, true, 2.0);
    AURRY_EXPECT_EQ(bmL1.cacheKey(), bmL2.cacheKey());
    AURRY_EXPECT_TRUE(bmL1.cacheKey() != bmD.cacheKey());

    // 4. ThemeManager Direction 2A OKLCH color preservation + O(1) QFont cache
    auto& tm = ThemeManager::instance();
    tm.setMode(ThemeMode::Light);
    AURRY_EXPECT_EQ(tm.palette().bg_chrome.name().toUpper().toStdString(), std::string("#F4F5F7"));
    AURRY_EXPECT_EQ(tm.palette().primary_bg.name().toUpper().toStdString(), std::string("#13161B"));
    AURRY_EXPECT_EQ(tm.palette().accent.name().toUpper().toStdString(), std::string("#2E60DA"));
    const QFont f1 = tm.monoFont(13.0, false);
    const QFont f2 = tm.monoFont(13.0, false);
    AURRY_EXPECT_TRUE(f1 == f2);

    // 5. AurryWorkspaceCard D12 deterministic progress + 4px top-seam repaint + zero-timer offscreen
    AurryWorkspaceCard card;
    card.resize(400, 240);
    card.setLoadingShimmer(true);
    AURRY_EXPECT_TRUE(card.isLoadingShimmerActive());
    AURRY_EXPECT_FALSE(card.grab().isNull());
    card.setLoadingProgress(0.42);
    AURRY_EXPECT_TRUE(std::abs(card.loadingProgress() - 0.42) < 1e-6);
    AURRY_EXPECT_FALSE(card.grab().isNull());
    card.setLoadingShimmer(false);
    AURRY_EXPECT_FALSE(card.isLoadingShimmerActive());
    AURRY_EXPECT_TRUE(card.loadingProgress() < 0.0);
}

void testUiChannelScopeConcurrencyStress() {
    AsyncProbeEngine engine;
    std::atomic<int> delivered{0};
    std::atomic<int> staleDelivered{0};

    // Rapid create / submit / cancel / destroy stress (120 scopes, 4 concurrent completions each)
    for (int iter = 0; iter < 120; ++iter) {
        auto owner = std::make_unique<QObject>();
        auto scope = std::make_unique<UiChannelScope>(owner.get(), &engine,
                                                      "stress_" + std::to_string(iter));

        const uint64_t staleGen = scope->nextGen("work");
        auto staleCb = scope->bind<int>("work", staleGen, [&staleDelivered](int) {
            staleDelivered.fetch_add(1, std::memory_order_relaxed);
        });

        const uint64_t liveGen = scope->nextGen("work");
        auto liveCb = scope->bind<int>("work", liveGen, [&delivered](int v) {
            delivered.fetch_add(v, std::memory_order_relaxed);
        });

        // Fire callbacks from detached worker threads simultaneously with scope destruction!
        std::thread t1([cb = std::move(staleCb)]() mutable { cb(1); });
        std::thread t2([cb = std::move(liveCb)]() mutable { cb(1); });

        if (iter % 2 == 0) {
            // Destroy scope & owner immediately while worker threads race to post!
            scope.reset();
            owner.reset();
        }
        t1.join();
        t2.join();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    AURRY_EXPECT_EQ(staleDelivered.load(), 0); // ZERO stale callbacks ever delivered!
    AURRY_EXPECT_TRUE(delivered.load() >= 50); // Surviving scopes received their callbacks cleanly
    AURRY_EXPECT_TRUE(engine.prefixCancelCalls.load() >= 120);
}

void testVirtualTableModelSwrAndFastSnapshot() {
    AsyncProbeEngine engine;
    engine.simulatedTotalRows = 120; // < 256 -> skips redundant COUNT(*)!

    VirtualTableModel model(&engine);
    QSignalSpy finSpy(&model, &VirtualTableModel::queryFinished);
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);

    model.setQuery(u"SELECT * FROM t1"_s, u"sheet_swr"_s);
    AURRY_EXPECT_TRUE(waitUntil([&]() { return finSpy.count() == 1; }));
    AURRY_EXPECT_EQ(model.totalRowCount(), 120LL);
    AURRY_EXPECT_EQ(engine.countCalls.load(), 0); // < 256 rows skipped COUNT(*)!
    AURRY_EXPECT_EQ(resetSpy.count(), 1);         // Single atomic reset (0 blank frames!)

    // Fast zero-QVariant CellPaintSnapshot
    CellPaintSnapshot snap;
    AURRY_EXPECT_TRUE(model.fillCellPaintSnapshot(0, 1, snap));
    AURRY_EXPECT_TRUE(snap.displayText != nullptr);
    AURRY_EXPECT_EQ(snap.displayText->toStdString(), std::string("1,250.50"));
    AURRY_EXPECT_TRUE(snap.hasNumericVal);
    AURRY_EXPECT_TRUE(std::abs(snap.numericVal - 1250.50) < 1e-6);

    // Same-schema re-query uses zero-flicker SWR in-place swap (ZERO modelReset!)
    engine.pageDelayMs.store(15);
    engine.simulatedTotalRows = 90;
    model.setQuery(u"SELECT * FROM t1 WHERE x > 1"_s, u"sheet_swr"_s);
    // While revalidating, stale 120 rows stay intact (ZERO blank flash!)
    AURRY_EXPECT_TRUE(model.isRevalidating());
    AURRY_EXPECT_EQ(model.rowCount(), 120);
    AURRY_EXPECT_TRUE(waitUntil([&]() { return finSpy.count() == 2; }));
    AURRY_EXPECT_FALSE(model.isRevalidating());
    AURRY_EXPECT_EQ(model.rowCount(), 90);
    AURRY_EXPECT_EQ(resetSpy.count(), 1); // Still 1 — zero reset on same-schema swap!

    // Live-Preview 0ms rollback restores exact committed snapshot
    engine.pageDelayMs.store(0);
    model.beginPreviewSession();
    engine.simulatedTotalRows = 30;
    model.setPreviewQuery(u"SELECT * FROM ALT_SCHEMA"_s, u"sheet_swr_preview"_s);
    AURRY_EXPECT_TRUE(waitUntil([&]() { return finSpy.count() == 3; }));
    AURRY_EXPECT_EQ(model.rowCount(), 30);
    AURRY_EXPECT_EQ(model.columnCount(), 2);

    model.revertPreview();
    AURRY_EXPECT_FALSE(model.isPreviewSessionActive());
    AURRY_EXPECT_EQ(model.rowCount(), 90);
    AURRY_EXPECT_EQ(model.columnCount(), 2);
    AURRY_EXPECT_EQ(model.columns()[0].name, std::string("id"));

    // Deferred COUNT(*) expansion when Page 0 fills 256 rows
    engine.simulatedTotalRows = 2000;
    QSignalSpy refinedSpy(&model, &VirtualTableModel::totalRowCountRefined);
    model.setQuery(u"SELECT * FROM big_t"_s, u"sheet_big"_s);
    AURRY_EXPECT_TRUE(waitUntil([&]() { return refinedSpy.count() == 1; }));
    AURRY_EXPECT_EQ(model.totalRowCount(), 2000LL);
    AURRY_EXPECT_EQ(engine.countCalls.load(), 1);

    // Viewport directional prefetch caches lookahead page
    model.notifyViewportRows(240, 255, +1);
    AURRY_EXPECT_TRUE(waitUntil([&]() { return model.isRowCached(256); }));

    // Paint GridCellDelegate offscreen to verify zero crash & fast path rendering
    GridCellDelegate delegate;
    QPixmap target(240, 40);
    target.setDevicePixelRatio(2.0);
    target.fill(Qt::white);
    QPainter painter(&target);
    QStyleOptionViewItem opt;
    opt.rect = QRect(0, 0, 120, 32);
    delegate.paint(&painter, opt, model.index(0, 1));
    painter.end();
}

} // namespace

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    testCoreFastUtils();
    testHiDpiAndMotionAndIconCache();
    testUiChannelScopeConcurrencyStress();
    testVirtualTableModelSwrAndFastSnapshot();

    return aurry_test_summary("test_cpp26_qt6");
}
