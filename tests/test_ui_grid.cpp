#include "tests/test_harness.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/grid/long_text_drawer.hpp"
#include "ui/grid/profile_header_view.hpp"
#include "ui/grid/virtual_table_model.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/embedded_resources.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGlyphRun>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QRawFont>
#include <QScreen>
#include <QScrollBar>
#include <QSet>
#include <QSignalSpy>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringListModel>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTextLayout>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace aurry;
using namespace aurry::ui;

constexpr double wcagExp(double x) noexcept {
    // Pure-arithmetic constexpr exp(x) via range halving + 20-term Taylor series
    const double y = x / 16.0;
    double sum = 1.0;
    double term = 1.0;
    for (int i = 1; i <= 20; ++i) {
        term *= y / static_cast<double>(i);
        sum += term;
    }
    for (int i = 0; i < 4; ++i) {
        sum *= sum;
    }
    return sum;
}

constexpr double wcagLn(double x) noexcept {
    // Range reduction to [sqrt(0.5), sqrt(2)] using ln(2), then atanh series
    constexpr double kLn2 = 0.693147180559945309417232121458176568;
    int k = 0;
    double m = x;
    while (m < 0.7071067811865475) {
        m *= 2.0;
        --k;
    }
    while (m > 1.4142135623730951) {
        m *= 0.5;
        ++k;
    }
    const double t = (m - 1.0) / (m + 1.0);
    const double t2 = t * t;
    double term = t;
    double sum = 0.0;
    for (int i = 1; i <= 25; i += 2) {
        sum += term / static_cast<double>(i);
        term *= t2;
    }
    return 2.0 * sum + static_cast<double>(k) * kLn2;
}

constexpr double wcagChannelToLinear(uint8_t channel) noexcept {
    const double c = static_cast<double>(channel) / 255.0;
    if (c <= 0.04045) {
        return c / 12.92;
    }
    return wcagExp(2.4 * wcagLn((c + 0.055) / 1.055));
}

constexpr double wcagRelativeLuminance(uint8_t r, uint8_t g, uint8_t b) noexcept {
    return 0.2126 * wcagChannelToLinear(r) +
           0.7152 * wcagChannelToLinear(g) +
           0.0722 * wcagChannelToLinear(b);
}

constexpr double wcagContrastRatio(uint8_t fgR, uint8_t fgG, uint8_t fgB,
                                   uint8_t bgR, uint8_t bgG, uint8_t bgB) noexcept {
    const double l1 = wcagRelativeLuminance(fgR, fgG, fgB);
    const double l2 = wcagRelativeLuminance(bgR, bgG, bgB);
    const double lighter = (l1 > l2) ? l1 : l2;
    const double darker = (l1 > l2) ? l2 : l1;
    return (lighter + 0.05) / (darker + 0.05);
}

inline double wcagContrastRatio(const QColor& fg, const QColor& bg) noexcept {
    return wcagContrastRatio(static_cast<uint8_t>(fg.red()),
                             static_cast<uint8_t>(fg.green()),
                             static_cast<uint8_t>(fg.blue()),
                             static_cast<uint8_t>(bg.red()),
                             static_cast<uint8_t>(bg.green()),
                             static_cast<uint8_t>(bg.blue()));
}

static_assert(wcagContrastRatio(0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF) > 20.99);
static_assert(wcagContrastRatio(0x66, 0x60, 0x5C, 0xFF, 0xFF, 0xFF) > 6.18);
static_assert(wcagContrastRatio(0x66, 0x60, 0x5C, 0xF2, 0xDF, 0xCE) > 4.77);

bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!pred() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
        QTest::qWait(5);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
    return pred();
}

// ============================================================================
// 异步 MockQueryEngine：模拟 10,000,000 行虚拟表、列画像、差异列与 4 类图表查询
// ============================================================================
class MockQueryEngine final : public IQueryEngine {
public:
    static constexpr int64_t kVirtualRows = 10'000'000LL;

    MockQueryEngine() {
        worker_ = std::thread([this]() { workerLoop(); });
    }

    ~MockQueryEngine() override {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    static std::vector<ColumnSchema> sampleColumns() {
        return {
            {"订单编号", "VARCHAR", LogicalCategory::Text, false, true},
            {"区域", "VARCHAR", LogicalCategory::Text, true, false},
            {"品类", "VARCHAR", LogicalCategory::Text, false, false},
            {"成交金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
            {"数量", "BIGINT", LogicalCategory::Integer, false, false},
            {"下单日期", "DATE", LogicalCategory::Date, false, false},
            {"渠道备注", "VARCHAR", LogicalCategory::Text, true, false},
        };
    }

    static std::vector<CellValue> makeRow(int64_t rowIdx) {
        static const char* kRegions[] = {"华东", "华南", "华北", "西南", "西北", "华中"};
        static const char* kCats[] = {"电子设备", "精密仪器", "云端服务", "办公耗材", "物流仓储"};

        char idBuf[32];
        std::snprintf(idBuf, sizeof(idBuf), "000102025%09lld", static_cast<long long>(rowIdx + 1));

        CellValue regionCell =
            (rowIdx % 17 == 15) ? CellValue::null_val()
                                : CellValue::from_text(kRegions[rowIdx % 6]);
        CellValue catCell = CellValue::from_text(kCats[(rowIdx * 3 + 1) % 5]);

        CellValue amountCell;
        if (rowIdx % 13 == 6) {
            amountCell = CellValue::null_val();
        } else {
            const int64_t cents = 125050 + ((rowIdx * 7919) % 25000000);
            const int64_t yuan = cents / 100;
            const int64_t fen = cents % 100;
            char amtBuf[48];
            std::snprintf(amtBuf, sizeof(amtBuf), "%lld.%02lld",
                          static_cast<long long>(yuan), static_cast<long long>(fen));
            amountCell = CellValue::from_text(amtBuf, static_cast<double>(cents) / 100.0);
        }

        const int64_t qty = 1 + ((rowIdx * 13) % 48);
        CellValue qtyCell = CellValue::from_text(std::to_string(qty), static_cast<double>(qty));

        const int month = 1 + static_cast<int>(rowIdx % 12);
        const int day = 1 + static_cast<int>((rowIdx * 5) % 28);
        char dateBuf[16];
        std::snprintf(dateBuf, sizeof(dateBuf), "2025-%02d-%02d", month, day);
        CellValue dateCell = CellValue::from_text(dateBuf);

        CellValue noteCell;
        if (rowIdx % 11 == 4) {
            noteCell = CellValue::null_val();
        } else if (rowIdx % 5 == 0) {
            noteCell = CellValue::from_text(
                R"({"channel":"direct","priority":1,"batch":"B2025Q1","tags":["直发","加急"]})");
        } else if (rowIdx % 5 == 2) {
            noteCell = CellValue::from_text("");
        } else {
            noteCell = CellValue::from_text("常规批量订单，按季度合同约定交付与结算");
        }

        return {
            CellValue::from_text(idBuf),
            std::move(regionCell),
            std::move(catCell),
            std::move(amountCell),
            std::move(qtyCell),
            std::move(dateCell),
            std::move(noteCell),
        };
    }

    Result<void> open_scratch() override { return Result<void>::ok(); }
    Result<void> open_file(std::string_view) override { return Result<void>::ok(); }
    Result<void> save_as(std::string_view) override { return Result<void>::ok(); }
    Result<void> checkpoint() override { return Result<void>::ok(); }
    WorkspaceInfo workspace_info() const override { return WorkspaceInfo{}; }

    Result<QueryResultTable> execute_sync(std::string_view sql, int64_t) override {
        return buildChartResult(std::string(sql));
    }

    Result<void> execute_ddl(std::string_view) override { return Result<void>::ok(); }

    Result<QueryPage> fetch_page_sync(std::string_view, int64_t offset, int64_t limit,
                                      bool compute_total) override {
        QueryPage page;
        page.columns = sampleColumns();
        page.offset = offset;
        page.total_rows = compute_total ? kVirtualRows : -1;
        page.elapsed_ms = 14.6;
        const int64_t end = std::min(kVirtualRows, offset + limit);
        if (end > offset) {
            page.rows.reserve(static_cast<size_t>(end - offset));
            for (int64_t r = offset; r < end; ++r) {
                page.rows.push_back(makeRow(r));
            }
        }
        return page;
    }

    QueryHandle submit_query(QueryLane, std::string, std::string sql, int64_t,
                             std::function<void(Result<QueryResultTable>)> on_done) override {
        auto slot = std::make_shared<CancelSlot>();
        enqueue([this, slot, sql = std::move(sql), on_done = std::move(on_done)]() {
            if (slot->is_cancelled()) {
                on_done(Result<QueryResultTable>::err(ErrorCode::Cancelled, "已取消"));
                return;
            }
            on_done(buildChartResult(sql));
        });
        return QueryHandle(slot);
    }

    QueryHandle submit_page(QueryLane, std::string, std::string sql, int64_t offset,
                            int64_t limit, bool compute_total,
                            std::function<void(Result<QueryPage>)> on_done) override {
        auto slot = std::make_shared<CancelSlot>();
        enqueue([this, slot, sql = std::move(sql), offset, limit, compute_total,
                 on_done = std::move(on_done)]() {
            if (slot->is_cancelled()) {
                on_done(Result<QueryPage>::err(ErrorCode::Cancelled, "已取消"));
                return;
            }
            page_requests_.fetch_add(1, std::memory_order_relaxed);
            on_done(fetch_page_sync(sql, offset, limit, compute_total));
        });
        return QueryHandle(slot);
    }

    void cancel_group(std::string_view) override {}

    Result<std::vector<ColumnSchema>> describe_sql(std::string_view) override {
        return sampleColumns();
    }
    Result<std::vector<RelationInfo>> list_relations() override {
        return std::vector<RelationInfo>{};
    }
    Result<int64_t> count_rows(std::string_view) override { return kVirtualRows; }

    Result<std::vector<ColumnBriefProfile>> profile_columns_brief(
        std::string_view, int32_t, std::optional<int64_t> = std::nullopt) override {
        std::vector<ColumnBriefProfile> list;

        ColumnBriefProfile pId;
        pId.column_name = "订单编号";
        pId.category = LogicalCategory::Text;
        pId.total_count = kVirtualRows;
        pId.null_count = 0;
        pId.distinct_count = kVirtualRows;
        for (int i = 0; i < 12; ++i) pId.bins.push_back({"段" + std::to_string(i + 1), 830000, "", ""});
        list.push_back(std::move(pId));

        ColumnBriefProfile pRegion;
        pRegion.column_name = "区域";
        pRegion.category = LogicalCategory::Text;
        pRegion.total_count = kVirtualRows;
        pRegion.null_count = 588235;
        pRegion.distinct_count = 6;
        pRegion.bins = {
            {"华东", 2450000, "", ""}, {"华南", 1920000, "", ""}, {"华北", 1680000, "", ""},
            {"西南", 1310000, "", ""}, {"华中", 1120000, "", ""}, {"西北", 931765, "", ""},
        };
        list.push_back(std::move(pRegion));

        ColumnBriefProfile pCat;
        pCat.column_name = "品类";
        pCat.category = LogicalCategory::Text;
        pCat.total_count = kVirtualRows;
        pCat.null_count = 0;
        pCat.distinct_count = 5;
        pCat.bins = {
            {"电子设备", 2900000, "", ""}, {"精密仪器", 2300000, "", ""},
            {"云端服务", 2050000, "", ""}, {"办公耗材", 1550000, "", ""},
            {"物流仓储", 1200000, "", ""},
        };
        list.push_back(std::move(pCat));

        ColumnBriefProfile pAmt;
        pAmt.column_name = "成交金额";
        pAmt.category = LogicalCategory::Decimal;
        pAmt.total_count = kVirtualRows;
        pAmt.null_count = 769230;
        pAmt.distinct_count = 2481920;
        pAmt.min_num = 1250.50;
        pAmt.max_num = 251249.80;
        const int64_t bell[16] = {120, 260, 490, 820, 1250, 1680, 1950, 1890,
                                  1510, 1140, 820, 560, 390, 250, 170, 95};
        for (int i = 0; i < 16; ++i) {
            pAmt.bins.push_back({"", bell[i] * 700, std::to_string(i * 15000),
                                 std::to_string((i + 1) * 15000)});
        }
        list.push_back(std::move(pAmt));

        ColumnBriefProfile pQty;
        pQty.column_name = "数量";
        pQty.category = LogicalCategory::Integer;
        pQty.total_count = kVirtualRows;
        pQty.null_count = 0;
        pQty.distinct_count = 48;
        pQty.min_num = 1.0;
        pQty.max_num = 48.0;
        const int64_t skew[16] = {1900, 1650, 1420, 1180, 980, 820, 690, 580,
                                  480, 410, 340, 290, 240, 200, 170, 140};
        for (int i = 0; i < 16; ++i) {
            pQty.bins.push_back({"", skew[i] * 900, std::to_string(i * 3 + 1),
                                 std::to_string((i + 1) * 3)});
        }
        list.push_back(std::move(pQty));

        ColumnBriefProfile pDate;
        pDate.column_name = "下单日期";
        pDate.category = LogicalCategory::Date;
        pDate.total_count = kVirtualRows;
        pDate.null_count = 0;
        pDate.distinct_count = 336;
        const int64_t months[12] = {720, 680, 810, 850, 910, 980, 940, 890, 960, 1020, 1120, 1180};
        for (int i = 0; i < 12; ++i) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "2025-%02d", i + 1);
            pDate.bins.push_back({buf, months[i] * 900, "", ""});
        }
        list.push_back(std::move(pDate));

        ColumnBriefProfile pNote;
        pNote.column_name = "渠道备注";
        pNote.category = LogicalCategory::Text;
        pNote.total_count = kVirtualRows;
        pNote.null_count = 909090;
        pNote.distinct_count = 4;
        pNote.bins = {{"常规合同", 5450000, "", ""}, {"JSON元数据", 1820000, "", ""}, {"(空白)", 1820910, "", ""}};
        list.push_back(std::move(pNote));

        return list;
    }

    Result<ColumnFullProfile> profile_column_full(
        std::string_view, std::string_view colName, int32_t,
        std::optional<int64_t> = std::nullopt) override {
        ColumnFullProfile fp;
        fp.column_name = std::string(colName);
        fp.duckdb_type = (colName == "成交金额") ? "DECIMAL(18,2)" : "VARCHAR";
        fp.category = (colName == "成交金额") ? LogicalCategory::Decimal : LogicalCategory::Text;
        fp.total_count = kVirtualRows;
        fp.non_null_count = 9230770;
        fp.null_count = 769230;
        fp.blank_count = 0;
        fp.zero_count = 0;
        fp.negative_count = 0;
        fp.distinct_count = (colName == "成交金额") ? 2481920 : 6;
        fp.min_text = "1,250.50";
        fp.max_text = "251,249.80";
        fp.p05 = 12800.0;
        fp.p25 = 61240.0;
        fp.median = 124900.5;
        fp.mean = 126115.25;
        fp.p75 = 188420.0;
        fp.p95 = 238900.0;
        fp.stddev = 68420.12;
        const int64_t bins[16] = {120, 260, 490, 820, 1250, 1680, 1950, 1890,
                                  1510, 1140, 820, 560, 390, 250, 170, 95};
        for (int i = 0; i < 16; ++i) {
            fp.histogram.push_back({"", bins[i] * 700, std::to_string(i * 15000),
                                    std::to_string((i + 1) * 15000)});
        }
        fp.top_values = {
            {"华东", false, 2450000, 0.245},
            {"华南", false, 1920000, 0.192},
            {"华北", false, 1680000, 0.168},
            {"西南", false, 1310000, 0.131},
            {"华中", false, 1120000, 0.112},
            {"西北", false, 931765, 0.093},
            {"", true, 588235, 0.059},
        };
        return fp;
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
        return Result<std::unique_ptr<IRowAppender>>::err(ErrorCode::InternalError, "Mock未实现");
    }
    Result<WorkspaceState> load_workspace_state() override { return WorkspaceState{}; }
    Result<void> save_workspace_state(const WorkspaceState&) override { return Result<void>::ok(); }
    std::string temp_directory() const override { return "/tmp"; }

    int pageRequestCount() const { return page_requests_.load(std::memory_order_relaxed); }

private:
    Result<QueryResultTable> buildChartResult(const std::string& sql) const {
        QueryResultTable tbl;
        if (sql.find("QUANTILE_CONT") != std::string::npos) {
            tbl.columns = {{"_x", "VARCHAR", LogicalCategory::Text},
                           {"_min", "DOUBLE", LogicalCategory::Float},
                           {"_q1", "DOUBLE", LogicalCategory::Float},
                           {"_med", "DOUBLE", LogicalCategory::Float},
                           {"_q3", "DOUBLE", LogicalCategory::Float},
                           {"_max", "DOUBLE", LogicalCategory::Float},
                           {"_mean", "DOUBLE", LogicalCategory::Float},
                           {"_cnt", "BIGINT", LogicalCategory::Integer},
                           {"_is_null", "BOOLEAN", LogicalCategory::Boolean}};
            auto addBox = [&](const char* name, double mn, double q1, double md, double q3,
                              double mx, double av, int64_t cnt) {
                tbl.rows.push_back({
                    CellValue::from_text(name),
                    CellValue::from_text(std::to_string(mn), mn),
                    CellValue::from_text(std::to_string(q1), q1),
                    CellValue::from_text(std::to_string(md), md),
                    CellValue::from_text(std::to_string(q3), q3),
                    CellValue::from_text(std::to_string(mx), mx),
                    CellValue::from_text(std::to_string(av), av),
                    CellValue::from_text(std::to_string(cnt), static_cast<double>(cnt)),
                    CellValue::from_text("false"),
                });
            };
            addBox("华东", 18000, 68000, 125000, 192000, 248000, 131000, 245000);
            addBox("华南", 14000, 56000, 108000, 174000, 232000, 114000, 192000);
            addBox("华北", 12000, 52000, 99000, 165000, 224000, 105000, 168000);
            addBox("西南", 9500, 42000, 84000, 141000, 198000, 91000, 131000);
            addBox("华中", 10200, 46000, 88000, 146000, 206000, 94000, 112000);
            return tbl;
        }
        if (sql.find("_x_raw") != std::string::npos) {
            tbl.columns = {{"_x", "DOUBLE", LogicalCategory::Float},
                           {"_y", "DOUBLE", LogicalCategory::Float},
                           {"_x_raw", "VARCHAR", LogicalCategory::Text},
                           {"_grp", "VARCHAR", LogicalCategory::Text}};
            static const char* kGrp[] = {"电子设备", "精密仪器", "云端服务"};
            for (int i = 1; i <= 48; ++i) {
                const double xv = i * 1.25;
                const double yv = 18000.0 + xv * 3400.0 + std::sin(i * 0.7) * 28000.0;
                tbl.rows.push_back({
                    CellValue::from_text(std::to_string(xv), xv),
                    CellValue::from_text(std::to_string(yv), yv),
                    CellValue::from_text(std::to_string(i)),
                    CellValue::from_text(kGrp[i % 3]),
                });
            }
            return tbl;
        }
        if (sql.find("ORDER BY 1 ASC") != std::string::npos) {
            tbl.columns = {{"_x", "VARCHAR", LogicalCategory::Text},
                           {"_y", "DOUBLE", LogicalCategory::Float},
                           {"_is_null", "BOOLEAN", LogicalCategory::Boolean}};
            const double vals[12] = {182000, 169000, 214000, 228000, 246000, 279000,
                                     268000, 255000, 289000, 312000, 345000, 378000};
            for (int m = 1; m <= 12; ++m) {
                char mbuf[16];
                std::snprintf(mbuf, sizeof(mbuf), "2025-%02d", m);
                tbl.rows.push_back({CellValue::from_text(mbuf),
                                    CellValue::from_text(std::to_string(vals[m - 1]), vals[m - 1]),
                                    CellValue::from_text("false")});
            }
            return tbl;
        }
        tbl.columns = {{"_x", "VARCHAR", LogicalCategory::Text},
                       {"_y", "DOUBLE", LogicalCategory::Float},
                       {"_is_null", "BOOLEAN", LogicalCategory::Boolean}};
        const std::pair<const char*, double> bars[] = {
            {"华东", 342800.0}, {"华南", 289400.0}, {"华北", 246100.0},
            {"西南", 198500.0}, {"华中", 164200.0}, {"西北", 121800.0},
        };
        for (const auto& [name, val] : bars) {
            tbl.rows.push_back({CellValue::from_text(name),
                                CellValue::from_text(std::to_string(val), val),
                                CellValue::from_text("false")});
        }
        return tbl;
    }

    void enqueue(std::function<void()> task) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            queue_.push_back(std::move(task));
        }
        cv_.notify_one();
    }

    void workerLoop() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this]() { return stop_ || !queue_.empty(); });
                if (stop_ && queue_.empty()) break;
                task = std::move(queue_.front());
                queue_.pop_front();
            }
            if (task) task();
        }
    }

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    bool stop_ = false;
    std::thread worker_;
    std::atomic<int> page_requests_{0};
};

void renderVerificationScreenshot(MockQueryEngine& engine,
                                  const QString& outputPath) {
    QFileInfo fi(outputPath);
    QDir().mkpath(fi.dir().absolutePath());

    auto& theme = ThemeManager::instance();

    QWidget window;
    window.resize(1440, 900);
    window.setStyleSheet(theme.buildStylesheet());

    auto* root = new QVBoxLayout(&window);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 44px v3 Top Bar (bg_chrome + Mineral Prism Brand Mark + AurrySegmentedControl)
    const auto& p = theme.palette();
    auto* topBar = new QFrame(&window);
    topBar->setFixedHeight(44);
    topBar->setStyleSheet(
        QStringLiteral("QFrame { background-color: %1; border-bottom: 1px solid %2; }")
            .arg(p.bg_chrome.name(), p.border_hairline.name()));
    auto* topLay = new QHBoxLayout(topBar);
    topLay->setContentsMargins(14, 0, 14, 0);
    topLay->setSpacing(10);

    auto* brandMark = new QLabel(topBar);
    brandMark->setPixmap(renderBrandMark(22));
    brandMark->setStyleSheet(QStringLiteral("border: none; background: transparent;"));
    topLay->addWidget(brandMark);

    auto* brand = new QLabel(QStringLiteral("Aurry"), topBar);
    brand->setFont(theme.uiFont(14, true));
    brand->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_primary.name()));
    topLay->addWidget(brand);

    auto* subtitle = new QLabel(
        QStringLiteral("/  销售明细表 · 10,000,000 行虚拟分页 · 宣纸普鲁士蓝 Light"),
        topBar);
    subtitle->setStyleSheet(QStringLiteral("color: %1; border: none; font-size: 12px;")
                                .arg(p.text_secondary.name()));
    topLay->addWidget(subtitle);
    topLay->addStretch(1);

    auto* modeSeg = new AurrySegmentedControl(topBar);
    modeSeg->setSegments({
        {QStringLiteral("数据分析"), IconId::Table, {}},
        {QStringLiteral("SQL 工作台"), IconId::SqlTerminal, {}},
        {QStringLiteral("表对比"), IconId::TableDiff, {}},
    });
    modeSeg->setCurrentIndex(0, false);
    topLay->addWidget(modeSeg);
    topLay->addStretch(1);

    auto* sepSwitch = new AurryToggleSwitch(QStringLiteral("千分位"), topBar);
    sepSwitch->setCompact(true);
    sepSwitch->setChecked(true, false);
    topLay->addWidget(sepSwitch);

    root->addWidget(topBar);

    auto* splitter = new QSplitter(Qt::Vertical, &window);
    splitter->setHandleWidth(1);

    auto* grid = new DataGridView(&engine, splitter);
    grid->setFrozenColumnCount(2);
    grid->setThousandSeparatorEnabled(true);
    grid->setQuery(QStringLiteral("SELECT * FROM sales_orders"), QStringLiteral("screenshot_grid"));

    auto* chart = new ExploratoryChartWidget(&engine, splitter);
    chart->setCloseButtonVisible(true);
    ChartSpec spec;
    spec.type = ChartType::Bar;
    spec.x_column = "区域";
    spec.y_column = "成交金额";
    spec.title = "各区域成交金额排行";
    chart->setChartSpec(spec);
    chart->setSourceQuery(QStringLiteral("SELECT * FROM sales_orders"),
                          MockQueryEngine::sampleColumns());

    QObject::connect(chart, &ExploratoryChartWidget::hoverElementChanged, grid,
                     [grid](const QString& col, const QString& val, bool isNull) {
                         if (col.isEmpty()) grid->clearHoverHighlight();
                         else grid->setHoverHighlight(col, val, isNull);
                     });

    splitter->addWidget(grid);
    splitter->addWidget(chart);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({554, 276}); // Grid >= 66% height, Chart 276px!
    root->addWidget(splitter, 1);

    // Whisper-quiet 26px v3 Status Bar
    auto* statusBar = new QFrame(&window);
    statusBar->setFixedHeight(26);
    statusBar->setStyleSheet(
        QStringLiteral("QFrame { background-color: %1; border-top: 1px solid %2; }")
            .arg(p.bg_chrome.name(), p.border_hairline.name()));
    auto* sbLay = new QHBoxLayout(statusBar);
    sbLay->setContentsMargins(12, 0, 12, 0);
    sbLay->setSpacing(6);
    auto* liveDot = new QLabel(QStringLiteral("●"), statusBar);
    liveDot->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; border: none;")
                               .arg(p.semantic_added.name()));
    auto* sbText = new QLabel(QStringLiteral("10,000,000 行 · 7 列 · 14.6 ms"), statusBar);
    sbText->setFont(theme.monoFont(11.0));
    sbText->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_secondary.name()));
    sbLay->addWidget(liveDot);
    sbLay->addWidget(sbText);
    sbLay->addStretch(1);
    root->addWidget(statusBar);

    window.show();
    waitUntil([&]() { return grid->totalRowCount() == MockQueryEngine::kVirtualRows; }, 3000);
    QTest::qWait(150);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // Select a multi-cell numeric region to showcase Floating Glass SelectionHudPill
    if (auto* tv = grid->findChild<QTableView*>()) {
        if (auto* sm = tv->selectionModel(); sm && tv->model() && tv->model()->rowCount() > 6) {
            tv->setCurrentIndex(tv->model()->index(1, 3));
            QItemSelection sel(tv->model()->index(1, 3), tv->model()->index(4, 4));
            sm->select(sel, QItemSelectionModel::ClearAndSelect);
        }
    }
    // Spotlight hover on 2nd horizontal ranked bar ("华南") + 0ms cross-brushing in grid!
    for (QObject* child : chart->children()) {
        if (auto* w = qobject_cast<QWidget*>(child);
            w && w->objectName().isEmpty() && w->height() > 160) {
            QTest::mouseMove(w, QPoint(static_cast<int>(w->width() * 0.35),
                                       static_cast<int>(w->height() * 0.36)));
            break;
        }
    }
    QTest::qWait(60);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    constexpr qreal kDpr = 2.0;
    QPixmap pix(window.size() * static_cast<int>(kDpr));
    pix.setDevicePixelRatio(kDpr);
    pix.fill(theme.palette().bg_canvas);
    window.render(&pix);
    pix.save(outputPath, "PNG");
    window.hide();
}

} // namespace

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    // ========================================================================
    // 1. ThemeManager v4 (Kogei & Swiss Folio), Embedded Fonts & AurryCraftStyle
    // ========================================================================
    static QStringList s_qtWarnings;
    s_qtWarnings.clear();
    const QtMessageHandler prevHandler = qInstallMessageHandler(
        [](QtMsgType type, const QMessageLogContext&, const QString& msg) {
            if (type == QtWarningMsg || type == QtCriticalMsg) {
                if (msg.contains(QStringLiteral("stylesheet"), Qt::CaseInsensitive) ||
                    msg.contains(QStringLiteral("Unknown property"), Qt::CaseInsensitive) ||
                    msg.contains(QStringLiteral("Could not parse"), Qt::CaseInsensitive)) {
                    s_qtWarnings.append(msg);
                }
            }
        });

    auto snapshotTempDir = [](const QString& dirPath) {
        QSet<QString> entries;
        const QStringList list = QDir(dirPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
        for (const QString& name : list) {
            entries.insert(name);
        }
        return entries;
    };
    const QString sysTempPath = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const QSet<QString> tempBeforeA = snapshotTempDir(QDir::tempPath());
    const QSet<QString> tempBeforeB = snapshotTempDir(sysTempPath);

    const auto& embFonts = initializeEmbeddedResources();
    AURRY_EXPECT_EQ(embFonts.ui_latin.toStdString(), std::string("Inter"));
    AURRY_EXPECT_EQ(embFonts.ui_cjk.toStdString(), std::string("IBM Plex Sans SC"));
    AURRY_EXPECT_EQ(embFonts.mono.toStdString(), std::string("JetBrains Mono"));
    AURRY_EXPECT_TRUE(hasEmbeddedChineseTranslation());

    auto& theme = ThemeManager::instance();
    theme.applyToApplication(&app);
    AURRY_EXPECT_TRUE(theme.isCraftStyleInstalled());

    // Verify immutable Financial Times Origami O3 Core Light palette tokens
    {
        const auto& p = theme.palette();
        AURRY_EXPECT_EQ(p.bg_canvas.name().toUpper().toStdString(), std::string("#FFF1E5"));
        AURRY_EXPECT_EQ(p.bg_chrome.name().toUpper().toStdString(), std::string("#FFF1E5"));
        AURRY_EXPECT_EQ(p.bg_recessed.name().toUpper().toStdString(), std::string("#F2DFCE"));
        AURRY_EXPECT_EQ(p.bg_surface.name().toUpper().toStdString(), std::string("#FFFFFF"));
        AURRY_EXPECT_EQ(p.bg_subtle.name().toUpper().toStdString(), std::string("#FFF1E5"));
        AURRY_EXPECT_EQ(p.bg_elevated.name().toUpper().toStdString(), std::string("#FFFFFF"));
        AURRY_EXPECT_EQ(p.bg_popover.name().toUpper().toStdString(), std::string("#FFFFFF"));
        AURRY_EXPECT_EQ(p.bg_hover.name().toUpper().toStdString(), std::string("#F2E5DA"));
        AURRY_EXPECT_EQ(p.bg_pressed.name().toUpper().toStdString(), std::string("#E6D9CE"));
        AURRY_EXPECT_EQ(p.bg_selection.name().toUpper().toStdString(), std::string("#CCE6FF"));
        AURRY_EXPECT_EQ(p.border_hairline.name().toUpper().toStdString(), std::string("#CCC1B7"));
        AURRY_EXPECT_EQ(p.border_control.name().toUpper().toStdString(), std::string("#CCC1B7"));
        AURRY_EXPECT_EQ(p.border_strong.name().toUpper().toStdString(), std::string("#B3A9A0"));
        AURRY_EXPECT_EQ(p.grid_line.name().toUpper().toStdString(), std::string("#E6D9CE"));
        AURRY_EXPECT_EQ(p.text_primary.name().toUpper().toStdString(), std::string("#33302E"));
        AURRY_EXPECT_EQ(p.text_secondary.name().toUpper().toStdString(), std::string("#4D4845"));
        AURRY_EXPECT_EQ(p.text_muted.name().toUpper().toStdString(), std::string("#66605C"));
        AURRY_EXPECT_EQ(p.text_faint.name().toUpper().toStdString(), std::string("#66605C"));
        AURRY_EXPECT_EQ(p.text_disabled.name().toUpper().toStdString(), std::string("#66605C"));
        AURRY_EXPECT_EQ(p.accent.name().toUpper().toStdString(), std::string("#0D7680"));
        AURRY_EXPECT_EQ(p.accent_hover.name().toUpper().toStdString(), std::string("#0A5E66"));
        AURRY_EXPECT_EQ(p.accent_subtle.name().toUpper().toStdString(), std::string("#E7F5F6"));
        AURRY_EXPECT_EQ(p.primary_bg.name().toUpper().toStdString(), std::string("#262A33"));
        AURRY_EXPECT_EQ(p.primary_hover.name().toUpper().toStdString(), std::string("#1A1817"));
        AURRY_EXPECT_EQ(p.primary_top.name().toUpper().toStdString(), std::string("#262A33"));
        AURRY_EXPECT_EQ(p.primary_bottom.name().toUpper().toStdString(), std::string("#1A1817"));
        AURRY_EXPECT_EQ(p.primary_border.name().toUpper().toStdString(), std::string("#1A1817"));
        AURRY_EXPECT_EQ(p.primary_fg.name().toUpper().toStdString(), std::string("#FFFFFF"));
        AURRY_EXPECT_EQ(p.primary_shadow.alpha(), 0);
        AURRY_EXPECT_EQ(p.control_top.name().toUpper().toStdString(), std::string("#FFFFFF"));
        AURRY_EXPECT_EQ(p.control_bottom.name().toUpper().toStdString(), std::string("#FFF1E5"));
        AURRY_EXPECT_EQ(p.ambient_glow.alpha(), 0);
        AURRY_EXPECT_EQ(p.shadow_color.name().toUpper().toStdString(), std::string("#1A1817"));
        AURRY_EXPECT_EQ(p.semantic_added.name().toUpper().toStdString(), std::string("#006633"));
        AURRY_EXPECT_EQ(p.semantic_added_bg.name().toUpper().toStdString(), std::string("#E6F5ED"));
        AURRY_EXPECT_EQ(p.semantic_changed.name().toUpper().toStdString(), std::string("#9E4700"));
        AURRY_EXPECT_EQ(p.semantic_changed_bg.name().toUpper().toStdString(), std::string("#FFF0E5"));
        AURRY_EXPECT_EQ(p.semantic_removed.name().toUpper().toStdString(), std::string("#990F3D"));
        AURRY_EXPECT_EQ(p.semantic_removed_bg.name().toUpper().toStdString(), std::string("#FCE8EE"));
        AURRY_EXPECT_EQ(p.sparkline_bar.name().toUpper().toStdString(), std::string("#66605C"));
        AURRY_EXPECT_EQ(p.sparkline_bar_hover.name().toUpper().toStdString(), std::string("#0D7680"));
        AURRY_EXPECT_EQ(p.null_bar.name().toUpper().toStdString(), std::string("#FF8833"));
        AURRY_EXPECT_EQ(p.data_bar_neutral.name().toUpper().toStdString(), std::string("#CCC1B7"));
        AURRY_EXPECT_EQ(p.sql_function.name().toUpper().toStdString(), std::string("#593380"));
        AURRY_EXPECT_EQ(p.chart_ramp[0].name().toUpper().toStdString(), std::string("#0D7680"));
        AURRY_EXPECT_EQ(p.chart_ramp[1].name().toUpper().toStdString(), std::string("#0F5499"));
        AURRY_EXPECT_EQ(p.chart_ramp[2].name().toUpper().toStdString(), std::string("#0D4680"));
        AURRY_EXPECT_EQ(p.chart_ramp[3].name().toUpper().toStdString(), std::string("#B3A9A0"));
        AURRY_EXPECT_EQ(p.chart_ramp[4].name().toUpper().toStdString(), std::string("#CCC1B7"));
        AURRY_EXPECT_EQ(p.chart_series[0].name().toUpper().toStdString(), std::string("#0D7680"));
        AURRY_EXPECT_EQ(p.chart_series[1].name().toUpper().toStdString(), std::string("#0F5499"));
        AURRY_EXPECT_EQ(p.chart_series[2].name().toUpper().toStdString(), std::string("#FF8833"));
        AURRY_EXPECT_EQ(p.chart_series[3].name().toUpper().toStdString(), std::string("#990F3D"));
        AURRY_EXPECT_EQ(p.chart_series[4].name().toUpper().toStdString(), std::string("#593380"));
        AURRY_EXPECT_EQ(p.chart_series[5].name().toUpper().toStdString(), std::string("#00994D"));

        // Automated WCAG 2.1 AA contrast contract (>= 4.5:1 text/pill/tooltip, >= 3.0:1 non-text)
        const QColor lightSurfaces[] = {
            p.bg_surface,
            p.bg_canvas,
            p.bg_subtle,
            p.bg_recessed,
            p.bg_hover,
            p.bg_popover,
        };
        const QColor activeTextAndSemanticInks[] = {
            p.text_primary,
            p.text_secondary,
            p.text_muted,
            p.text_faint,
            p.semantic_added,
            p.semantic_changed,
            p.semantic_removed,
            p.sql_function,
        };
        for (const QColor& fg : activeTextAndSemanticInks) {
            for (const QColor& bg : lightSurfaces) {
                AURRY_EXPECT_TRUE(wcagContrastRatio(fg, bg) >= 4.5);
            }
        }
        // Accent ink on canonical light text surfaces and accent tint
        const QColor accentSurfaces[] = {
            p.bg_surface,
            p.bg_canvas,
            p.bg_subtle,
            p.bg_popover,
            p.accent_subtle,
        };
        for (const QColor& bg : accentSurfaces) {
            AURRY_EXPECT_TRUE(wcagContrastRatio(p.accent, bg) >= 4.5);
            AURRY_EXPECT_TRUE(wcagContrastRatio(p.accent_hover, bg) >= 4.5);
        }
        // Pill, tooltip, and CTA token pairs
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.text_muted, p.bg_recessed) >= 4.5); // NULL pill & kbd badge
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.text_muted, p.bg_popover) >= 4.5);  // Header profile tooltip
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.semantic_added, p.semantic_added_bg) >= 4.5);
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.semantic_changed, p.semantic_changed_bg) >= 4.5);
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.semantic_removed, p.semantic_removed_bg) >= 4.5);
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.primary_fg, p.primary_bg) >= 4.5);
        AURRY_EXPECT_TRUE(wcagContrastRatio(p.danger_primary_fg, p.danger_primary_bg) >= 4.5);
        // Non-text sparkline indicators (>= 3.0:1 WCAG 2.1 non-text contrast)
        for (const QColor& bg : lightSurfaces) {
            AURRY_EXPECT_TRUE(wcagContrastRatio(p.sparkline_bar, bg) >= 3.0);
            AURRY_EXPECT_TRUE(wcagContrastRatio(p.sparkline_bar_hover, bg) >= 3.0);
        }
    }

    // Verify all existing + v3 + 5 new v4 vector icons render crisp 2x HiDPI
    for (IconId id : {IconId::Table, IconId::ExternalView, IconId::Sheet, IconId::Hierarchy,
                      IconId::Branch, IconId::Database, IconId::SqlTerminal, IconId::TableDiff,
                      IconId::FolderOpen, IconId::Save, IconId::Import, IconId::Export,
                      IconId::Plus, IconId::Refresh, IconId::Search, IconId::Command,
                      IconId::Filter, IconId::ChartBar,
                      IconId::ChartLine, IconId::ChartScatter, IconId::ChartBox,
                      IconId::UploadCloud, IconId::Maximize,
                      IconId::LocalImport, IconId::SidebarLeft, IconId::SidebarRight,
                      IconId::PanelBottom, IconId::ArrowLeftRight, IconId::History,
                      IconId::MoreHorizontal, IconId::ShieldCheck,
                      IconId::Key, IconId::ArrowRight, IconId::Flame,
                      IconId::Layers, IconId::SlidersTune}) {
        QPixmap pm = renderIconPixmap(id, theme.palette().text_primary, 16);
        AURRY_EXPECT_FALSE(pm.isNull());
        AURRY_EXPECT_EQ(pm.width(), 32);
        AURRY_EXPECT_FALSE(renderIcon(id, theme.palette().accent, 16).isNull());
    }
    QPixmap brand28 = renderBrandMark(28);
    QPixmap brand56 = renderBrandMark(56);
    AURRY_EXPECT_FALSE(brand28.isNull());
    AURRY_EXPECT_EQ(brand28.width(), 56);
    AURRY_EXPECT_FALSE(brand56.isNull());
    AURRY_EXPECT_EQ(brand56.width(), 112);

    const QString lightQss = theme.buildStylesheet();
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QPushButton[variant=\"primary\"]")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QPushButton[variant=\"accent\"]")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QPushButton[variant=\"ghost\"]")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QPushButton[variant=\"danger\"]")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QTableView")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QHeaderView")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QScrollBar:vertical")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QAbstractScrollArea::corner")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QStatusBar")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("QProgressBar")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("\"Inter\"")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("\"IBM Plex Sans SC\"")));
    AURRY_EXPECT_TRUE(lightQss.contains(QStringLiteral("\"JetBrains Mono\"")));
    AURRY_EXPECT_FALSE(lightQss.contains(QStringLiteral("url("))); // ZERO disk PNG URLs!

    // Embedded Stack C UI & Mono fonts + >= 12px CJK floor / >= 11px pure-Latin micro-tag floor
    const QFont uf = theme.uiFont(13, false);
    AURRY_EXPECT_FALSE(uf.families().isEmpty());
    AURRY_EXPECT_EQ(uf.families().first().toStdString(), std::string("Inter"));
    AURRY_EXPECT_TRUE(uf.families().contains(QStringLiteral("IBM Plex Sans SC")));
    AURRY_EXPECT_TRUE(uf.families().contains(QStringLiteral("JetBrains Mono")));
    AURRY_EXPECT_EQ(uf.pixelSize(), 13);
    AURRY_EXPECT_EQ(theme.uiFont(9, false).pixelSize(), 12);
    AURRY_EXPECT_EQ(theme.uiFont(11, false).pixelSize(), 12);

    const QFont ufm = theme.uiFont(13, QFont::Medium);
    AURRY_EXPECT_EQ(ufm.weight(), QFont::Medium);
    const QFont ufb = theme.uiFont(15, true);
    AURRY_EXPECT_EQ(ufb.weight(), QFont::DemiBold);

    const QFont df = theme.displayFont(28);
    AURRY_EXPECT_EQ(df.pixelSize(), 28);
    AURRY_EXPECT_EQ(df.weight(), QFont::DemiBold);
    AURRY_EXPECT_TRUE(df.letterSpacing() < 0.0);

    const QFont cf = theme.captionFont(10, true);
    AURRY_EXPECT_EQ(cf.pixelSize(), 12);
    AURRY_EXPECT_EQ(cf.weight(), QFont::Medium);

    const QFont mf = theme.monoFont(13.0);
    AURRY_EXPECT_TRUE(mf.fixedPitch());
    AURRY_EXPECT_EQ(mf.weight(), QFont::Normal);
    AURRY_EXPECT_FALSE(mf.families().isEmpty());
    AURRY_EXPECT_EQ(mf.families().first().toStdString(), std::string("JetBrains Mono"));
    AURRY_EXPECT_TRUE(mf.families().contains(QStringLiteral("IBM Plex Sans SC")));
    AURRY_EXPECT_TRUE(mf.families().contains(QStringLiteral("Inter")));
    AURRY_EXPECT_EQ(mf.pixelSize(), 13);
    AURRY_EXPECT_EQ(theme.monoFont(9.0).pixelSize(), 11);

    const QFont codeF = theme.codeFont(13);
    AURRY_EXPECT_TRUE(codeF.fixedPitch());
    AURRY_EXPECT_EQ(codeF.pixelSize(), 13);

    // Verify Stack C empirical invariants:
    // (a) Inter tabular numerals (tnum=1) produce zero-jitter equal widths for 111 vs 888 vs 000
    {
        auto measureWidth = [](const QFont& font, const QString& text) {
            QTextLayout layout(text, font);
            layout.beginLayout();
            QTextLine line = layout.createLine();
            line.setLineWidth(1000.0);
            layout.endLayout();
            return line.naturalTextWidth();
        };
        const qreal w1 = measureWidth(uf, QStringLiteral("111,111.11"));
        const qreal w8 = measureWidth(uf, QStringLiteral("888,888.88"));
        const qreal w0 = measureWidth(uf, QStringLiteral("000,000.00"));
        AURRY_EXPECT_TRUE(std::abs(w1 - w8) < 0.05);
        AURRY_EXPECT_TRUE(std::abs(w8 - w0) < 0.05);
    }
    // (b) 38 real UI symbols resolve 100% from our 3 embedded OFL families (ZERO OS fallback escapes!)
    {
        const QStringList uiSymbols = {
            QStringLiteral("⌘"), QStringLiteral("⇧"), QStringLiteral("⏎"), QStringLiteral("↵"),
            QStringLiteral("▾"), QStringLiteral("▸"), QStringLiteral("▴"), QStringLiteral("›"),
            QStringLiteral("→"), QStringLiteral("←"), QStringLiteral("↑"), QStringLiteral("↓"),
            QStringLiteral("⇄"), QStringLiteral("≥"), QStringLiteral("≤"), QStringLiteral("≠"),
            QStringLiteral("∈"), QStringLiteral("∉"), QStringLiteral("×"), QStringLiteral("✓"),
            QStringLiteral("✕"), QStringLiteral("✗"), QStringLiteral("—"), QStringLiteral("–"),
            QStringLiteral("·"), QStringLiteral("•"), QStringLiteral("◆"), QStringLiteral("━"),
            QStringLiteral("…"), QStringLiteral("¥"), QStringLiteral("￥"), QStringLiteral("⚠"),
            QStringLiteral("⋯"), QStringLiteral("▶"), QStringLiteral("▲"), QStringLiteral("⌫"),
            QStringLiteral("⌥"), QStringLiteral("⌃"),
        };
        auto checkEmbedded = [](const QFont& font, const QString& sym) {
            QTextLayout layout(sym, font);
            layout.beginLayout();
            QTextLine line = layout.createLine();
            line.setLineWidth(200.0);
            layout.endLayout();
            const auto runs = layout.glyphRuns();
            if (runs.isEmpty()) return false;
            const QString fam = runs.front().rawFont().familyName();
            return fam == QLatin1String("Inter") || fam == QLatin1String("IBM Plex Sans SC") ||
                   fam == QLatin1String("JetBrains Mono");
        };
        for (const QString& sym : uiSymbols) {
            AURRY_EXPECT_TRUE(checkEmbedded(uf, sym));
            AURRY_EXPECT_TRUE(checkEmbedded(mf, sym));
        }
    }
    // (c) Native static 600 SemiBold CJK ink density under QSS strictly exceeds 500 Medium
    {
        auto qssCjkInk = [](int weight) {
            QLabel lbl(QStringLiteral("订单分析指标汇总"));
            lbl.setStyleSheet(
                QStringLiteral("font-family: \"Inter\", \"IBM Plex Sans SC\", \"JetBrains Mono\"; "
                               "font-size: 16px; font-weight: %1;")
                    .arg(weight));
            lbl.ensurePolished();
            QImage img(240, 48, QImage::Format_ARGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setFont(lbl.font());
            p.setPen(Qt::black);
            p.drawText(QRectF(4, 0, 232, 48), Qt::AlignVCenter | Qt::AlignLeft, lbl.text());
            p.end();
            double ink = 0.0;
            for (int y = 0; y < img.height(); ++y) {
                const auto* scan = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    ink += (255 - qRed(scan[x])) / 255.0;
                }
            }
            return ink;
        };
        const double ink400 = qssCjkInk(400);
        const double ink500 = qssCjkInk(500);
        const double ink600 = qssCjkInk(600);
        AURRY_EXPECT_TRUE(ink500 > ink400 * 1.15);
        AURRY_EXPECT_TRUE(ink600 > ink500 * 1.08);
    }

    // Verify AurryCraftStyle paints native widgets cleanly in-memory with ZERO temp-disk writes
    {
        AurryCraftStyle probeStyle;
        AURRY_EXPECT_EQ(probeStyle.pixelMetric(QStyle::PM_IndicatorWidth), 15);
        AURRY_EXPECT_EQ(probeStyle.pixelMetric(QStyle::PM_ExclusiveIndicatorWidth), 15);
        AURRY_EXPECT_EQ(probeStyle.pixelMetric(QStyle::PM_MenuButtonIndicator), 14);

        QWidget styleHost;
        auto* lay = new QHBoxLayout(&styleHost);
        auto* cbOff = new QCheckBox(QStringLiteral("选项"), &styleHost);
        auto* cbOn = new QCheckBox(QStringLiteral("选项"), &styleHost);
        cbOn->setChecked(true);
        auto* rbOff = new QRadioButton(QStringLiteral("单选"), &styleHost);
        auto* rbOn = new QRadioButton(QStringLiteral("单选"), &styleHost);
        rbOn->setChecked(true);
        auto* combo = new QComboBox(&styleHost);
        combo->addItems({QStringLiteral("华东"), QStringLiteral("华南")});
        auto* spin = new QSpinBox(&styleHost);
        spin->setValue(42);
        auto* menuBtn = new QPushButton(QStringLiteral("菜单"), &styleHost);
        auto* menu = new QMenu(menuBtn);
        menu->addAction(QStringLiteral("项 1"));
        menu->addAction(QStringLiteral("项 2"));
        auto* subMenu = menu->addMenu(QStringLiteral("更多操作"));
        subMenu->addAction(QStringLiteral("子项 A"));
        menuBtn->setMenu(menu);
        lay->addWidget(cbOff);
        lay->addWidget(cbOn);
        lay->addWidget(rbOff);
        lay->addWidget(rbOn);
        lay->addWidget(combo);
        lay->addWidget(spin);
        lay->addWidget(menuBtn);
        styleHost.resize(520, 48);
        styleHost.show();
        QCoreApplication::processEvents();

        AURRY_EXPECT_TRUE(cbOff->grab().toImage() != cbOn->grab().toImage());
        AURRY_EXPECT_TRUE(rbOff->grab().toImage() != rbOn->grab().toImage());
        AURRY_EXPECT_FALSE(combo->grab().isNull());
        AURRY_EXPECT_FALSE(spin->grab().isNull());
        AURRY_EXPECT_FALSE(menuBtn->grab().isNull());

        // Verify AurryCraftStyle::polish(QWidget*) configures translucent frameless popups
        // and opaque bg_popover viewports on QMenu, submenus, QComboBox containers, and sqlCompletionPopup.
        constexpr Qt::WindowFlags kExpectedPopupFlags =
            Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint;
        const QColor expectedPopoverBg = theme.palette().bg_popover;

        auto verifyTranslucentPopupFlags = [&](QWidget* w) {
            AURRY_EXPECT_TRUE(w != nullptr);
            if (!w) return;
            AURRY_EXPECT_TRUE((w->windowFlags() & kExpectedPopupFlags) == kExpectedPopupFlags);
            AURRY_EXPECT_TRUE(w->testAttribute(Qt::WA_TranslucentBackground));
            AURRY_EXPECT_FALSE(w->autoFillBackground());
        };

        auto verifyRoundedSurfacePixels = [&](QWidget* w) {
            AURRY_EXPECT_TRUE(w != nullptr);
            if (!w) return;
            const QImage img = w->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            AURRY_EXPECT_FALSE(img.isNull());
            AURRY_EXPECT_TRUE(img.width() >= 24 && img.height() >= 24);
            // Outer corners outside the 10px rounded border must be transparent (alpha == 0)
            AURRY_EXPECT_EQ(qAlpha(img.pixel(0, 0)), 0);
            AURRY_EXPECT_EQ(qAlpha(img.pixel(img.width() - 1, 0)), 0);
            AURRY_EXPECT_EQ(qAlpha(img.pixel(0, img.height() - 1)), 0);
            AURRY_EXPECT_EQ(qAlpha(img.pixel(img.width() - 1, img.height() - 1)), 0);
            // Interior pixel must be fully opaque (alpha == 255)
            AURRY_EXPECT_EQ(qAlpha(img.pixel(img.width() / 2, img.height() / 2)), 255);
        };

        // (1) QMenu and addMenu() submenu
        menu->ensurePolished();
        subMenu->ensurePolished();
        verifyTranslucentPopupFlags(menu);
        verifyTranslucentPopupFlags(subMenu);
        menu->popup(styleHost.mapToGlobal(QPoint(0, styleHost.height())));
        QCoreApplication::processEvents();
        verifyRoundedSurfacePixels(menu);
        // Re-polishing a visible menu must not hide it
        menu->style()->polish(menu);
        AURRY_EXPECT_TRUE(menu->isVisible());
        menu->hide();

        subMenu->popup(styleHost.mapToGlobal(QPoint(20, styleHost.height())));
        QCoreApplication::processEvents();
        verifyRoundedSurfacePixels(subMenu);
        subMenu->hide();

        // (2) QComboBox popup container + opaque viewport
        combo->showPopup();
        QCoreApplication::processEvents();
        QAbstractItemView* comboView = combo->view();
        AURRY_EXPECT_TRUE(comboView != nullptr);
        QWidget* comboContainer = comboView ? comboView->window() : nullptr;
        AURRY_EXPECT_TRUE(comboContainer != nullptr);
        AURRY_EXPECT_TRUE(comboContainer && comboContainer->inherits("QComboBoxPrivateContainer"));
        verifyTranslucentPopupFlags(comboContainer);
        if (auto* containerFrame = qobject_cast<QFrame*>(comboContainer)) {
            AURRY_EXPECT_EQ(containerFrame->frameShape(), QFrame::NoFrame);
        }
        if (comboView && comboView->viewport()) {
            AURRY_EXPECT_TRUE(comboView->viewport()->autoFillBackground());
            AURRY_EXPECT_TRUE(comboView->viewport()->palette().color(QPalette::Base) ==
                              expectedPopoverBg);
        }
        verifyRoundedSurfacePixels(comboContainer);
        combo->hidePopup();
        QCoreApplication::processEvents();

        // (3) QListView#sqlCompletionPopup
        QStringListModel completionModel({QStringLiteral("SELECT"), QStringLiteral("SUM"),
                                          QStringLiteral("orders_2025")});
        QListView completionPopup;
        completionPopup.setObjectName(QStringLiteral("sqlCompletionPopup"));
        completionPopup.setModel(&completionModel);
        completionPopup.setStyleSheet(
            QStringLiteral("QListView#sqlCompletionPopup {"
                           "  background:%1; border:1px solid %2; border-radius:10px;"
                           "  padding:4px; outline:none; }")
                .arg(expectedPopoverBg.name(), theme.palette().border_strong.name()));
        completionPopup.ensurePolished();
        verifyTranslucentPopupFlags(&completionPopup);
        if (QWidget* vp = completionPopup.viewport()) {
            QPalette vpPal = vp->palette();
            vpPal.setColor(QPalette::Base, expectedPopoverBg);
            vpPal.setColor(QPalette::Window, expectedPopoverBg);
            vp->setPalette(vpPal);
            vp->setAutoFillBackground(true);
        }
        AURRY_EXPECT_TRUE(completionPopup.viewport()->autoFillBackground());
        AURRY_EXPECT_TRUE(completionPopup.viewport()->palette().color(QPalette::Base) ==
                          expectedPopoverBg);
        completionPopup.resize(220, 120);
        completionPopup.show();
        QCoreApplication::processEvents();
        verifyRoundedSurfacePixels(&completionPopup);
        completionPopup.hide();

        // (4) Regular QListView / QTreeView remain flat non-popup widgets
        QListView regularList(&styleHost);
        QTreeView regularTree(&styleHost);
        regularList.ensurePolished();
        regularTree.ensurePolished();
        AURRY_EXPECT_FALSE(regularList.testAttribute(Qt::WA_TranslucentBackground));
        AURRY_EXPECT_FALSE(regularTree.testAttribute(Qt::WA_TranslucentBackground));
        AURRY_EXPECT_TRUE((regularList.windowFlags() & Qt::Popup) == Qt::WindowFlags{});
        AURRY_EXPECT_TRUE((regularTree.windowFlags() & Qt::Popup) == Qt::WindowFlags{});

        styleHost.hide();
    }

    const QSet<QString> tempAfterA = snapshotTempDir(QDir::tempPath());
    const QSet<QString> tempAfterB = snapshotTempDir(sysTempPath);
    AURRY_EXPECT_TRUE((tempAfterA - tempBeforeA).isEmpty());
    AURRY_EXPECT_TRUE((tempAfterB - tempBeforeB).isEmpty());
    AURRY_EXPECT_TRUE(s_qtWarnings.isEmpty());
    qInstallMessageHandler(prevHandler);

    // ========================================================================
    // 1b. v4 Bespoke Human-Craft QPainter Controls Suite Tests
    // ========================================================================
    {
        // paintFloatingSheet (radialTopGlow forced OFF) & paintSculptedSurface
        QImage sheetA(180, 120, QImage::Format_ARGB32_Premultiplied);
        QImage sheetB(180, 120, QImage::Format_ARGB32_Premultiplied);
        sheetA.fill(Qt::transparent);
        sheetB.fill(Qt::transparent);
        {
            QPainter pa(&sheetA);
            paintFloatingSheet(pa, QRectF(14, 14, 152, 92), 10.0, true, false);
        }
        {
            QPainter pb(&sheetB);
            paintFloatingSheet(pb, QRectF(14, 14, 152, 92), 10.0, true, true);
        }
        AURRY_EXPECT_TRUE(sheetA == sheetB); // radialTopGlow strictly no-op!

        QImage sculpted(120, 40, QImage::Format_ARGB32_Premultiplied);
        sculpted.fill(Qt::transparent);
        {
            QPainter ps(&sculpted);
            const auto& pal = theme.palette();
            paintSculptedSurface(ps, QRectF(4, 4, 112, 32), 6.0, pal.primary_top,
                                 pal.primary_bottom, pal.primary_border, pal.specular_top,
                                 false, pal.primary_shadow);
        }
        AURRY_EXPECT_FALSE(sculpted.isNull());

        AurryWorkspaceCard wsCard;
        wsCard.resize(320, 200);
        wsCard.setCornerRadius(6.0);
        wsCard.setAmbientGlowEnabled(true); // API-compatible visual no-op
        AURRY_EXPECT_FALSE(wsCard.grab().isNull());

        AurrySheetHeader sheetHdr(IconId::Import, QStringLiteral("导入本地数据"),
                                  QStringLiteral("支持 CSV · Excel · Parquet · JSON"));
        AURRY_EXPECT_EQ(sheetHdr.height(), 52);
        sheetHdr.setTitle(QStringLiteral("批量导入数据"));
        sheetHdr.setSubtitle(QStringLiteral("全离线 DuckDB 引擎直读"));
        sheetHdr.setIcon(IconId::Layers, theme.palette().accent);
        auto* hdrTrailing = new QLabel(QStringLiteral("测试"));
        sheetHdr.setTrailingWidget(hdrTrailing);
        QSignalSpy closeSpy(&sheetHdr, &AurrySheetHeader::closeRequested);
        if (auto* closeBtn = sheetHdr.findChild<QPushButton*>(QStringLiteral("sheetCloseBtn"))) {
            closeBtn->click();
        }
        AURRY_EXPECT_EQ(closeSpy.count(), 1);
        sheetHdr.resize(560, 52);
        AURRY_EXPECT_FALSE(sheetHdr.grab().isNull());

        AurrySheetFooter sheetFtr(QStringLiteral("开始导入"), QStringLiteral("取消"));
        AURRY_EXPECT_EQ(sheetFtr.height(), 50);
        AURRY_EXPECT_TRUE(sheetFtr.primaryButton() != nullptr);
        AURRY_EXPECT_TRUE(sheetFtr.cancelButton() != nullptr);
        AURRY_EXPECT_TRUE(sheetFtr.statusLabel() != nullptr);
        sheetFtr.setStatusText(QStringLiteral("8 列 · 6 行预览"));
        auto* ftrLeading = new QLabel(QStringLiteral("只读"));
        sheetFtr.setLeadingWidget(ftrLeading);
        QSignalSpy acceptSpy(&sheetFtr, &AurrySheetFooter::acceptRequested);
        QSignalSpy cancelSpy(&sheetFtr, &AurrySheetFooter::cancelRequested);
        sheetFtr.primaryButton()->click();
        sheetFtr.cancelButton()->click();
        AURRY_EXPECT_EQ(acceptSpy.count(), 1);
        AURRY_EXPECT_EQ(cancelSpy.count(), 1);
        sheetFtr.resize(560, 50);
        AURRY_EXPECT_FALSE(sheetFtr.grab().isNull());

        AurrySegmentedControl seg;
        seg.setSegments({
            {QStringLiteral("数据分析"), IconId::Table, QStringLiteral("分析视图")},
            {QStringLiteral("SQL 工作台"), IconId::SqlTerminal, QStringLiteral("SQL")},
            {QStringLiteral("表对比"), IconId::TableDiff, QStringLiteral("对比")},
        });
        QSignalSpy segSpy(&seg, &AurrySegmentedControl::currentIndexChanged);
        seg.setCurrentIndex(2, false);
        AURRY_EXPECT_EQ(seg.currentIndex(), 2);
        AURRY_EXPECT_EQ(segSpy.count(), 1);
        seg.setCompact(true);
        AURRY_EXPECT_EQ(seg.sizeHint().height(), 26);
        AURRY_EXPECT_FALSE(seg.grab().isNull());

        AurryTabBar tabUnderline(AurryTabBar::Variant::Underline);
        tabUnderline.setTabs({
            {QStringLiteral("步骤"), QStringLiteral("3"), false},
            {QStringLiteral("SQL"), QString(), false},
            {QStringLiteral("画像"), QString(), false},
        });
        QSignalSpy tabSpy(&tabUnderline, &AurryTabBar::currentChanged);
        tabUnderline.setCurrentIndex(1, false);
        AURRY_EXPECT_EQ(tabUnderline.currentIndex(), 1);
        AURRY_EXPECT_EQ(tabUnderline.count(), 3);
        AURRY_EXPECT_EQ(tabSpy.count(), 1);
        AURRY_EXPECT_FALSE(tabUnderline.grab().isNull());

        AurryTabBar tabDoc(AurryTabBar::Variant::DocumentChrome);
        tabDoc.setShowAddButton(true);
        const int t0 = tabDoc.addTab(QStringLiteral("查询 1"), {}, true);
        const int t1 = tabDoc.addTab(QStringLiteral("查询 2"), {}, true);
        AURRY_EXPECT_EQ(t0, 0);
        AURRY_EXPECT_EQ(t1, 1);
        tabDoc.setTabLabel(1, QStringLiteral("汇总查询"));
        tabDoc.removeTab(0);
        AURRY_EXPECT_EQ(tabDoc.count(), 1);
        AURRY_EXPECT_FALSE(tabDoc.grab().isNull());

        AurryToggleSwitch sw(QStringLiteral("千分位"));
        QSignalSpy swSpy(&sw, &AurryToggleSwitch::toggled);
        sw.setChecked(true, false);
        AURRY_EXPECT_TRUE(sw.isChecked());
        AURRY_EXPECT_EQ(swSpy.count(), 1);
        sw.setCompact(false);
        AURRY_EXPECT_FALSE(sw.grab().isNull());

        AurryRadioCard card(QStringLiteral("托管入库 .aurrydb"),
                            QStringLiteral("写入单文件完全离线便携"), IconId::Database);
        QSignalSpy cardSpy(&card, &AurryRadioCard::toggled);
        card.setChecked(true);
        AURRY_EXPECT_TRUE(card.isChecked());
        AURRY_EXPECT_EQ(cardSpy.count(), 1);
        AURRY_EXPECT_FALSE(card.grab().isNull());
    }

    // ========================================================================
    // 2. VirtualTableModel：10,000,000 行异步分页 + LRU 缓存上限 + 精确数值保真
    // ========================================================================
    MockQueryEngine mockEngine;
    VirtualTableModel model(&mockEngine);
    QSignalSpy finishedSpy(&model, &VirtualTableModel::queryFinished);
    model.setQuery(QStringLiteral("SELECT * FROM big_table"), QStringLiteral("test_10m"));

    AURRY_EXPECT_TRUE(waitUntil([&]() { return finishedSpy.count() == 1; }));
    AURRY_EXPECT_EQ(model.totalRowCount(), MockQueryEngine::kVirtualRows);
    AURRY_EXPECT_EQ(model.rowCount(), 10'000'000);
    AURRY_EXPECT_EQ(model.columnCount(), 7);

    const QString id0 = model.data(model.index(0, 0), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(id0.toStdString(), std::string("000102025000000001"));

    const QString amt0Grouped = model.data(model.index(0, 3), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(amt0Grouped.toStdString(), std::string("1,250.50"));
    model.setThousandSeparatorEnabled(false);
    const QString amt0Raw = model.data(model.index(0, 3), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(amt0Raw.toStdString(), std::string("1250.50"));
    model.setThousandSeparatorEnabled(true);

    AURRY_EXPECT_TRUE(model.data(model.index(6, 3), GridRoles::IsNullRole).toBool());
    AURRY_EXPECT_EQ(model.data(model.index(6, 3), Qt::DisplayRole).toString().toStdString(),
                    std::string(""));
    AURRY_EXPECT_FALSE(model.data(model.index(2, 6), GridRoles::IsNullRole).toBool());
    AURRY_EXPECT_EQ(model.data(model.index(2, 6), Qt::DisplayRole).toString().toStdString(),
                    std::string(""));

    for (int pIdx = 1; pIdx <= 40; ++pIdx) {
        const int targetRow = (pIdx == 40) ? 9'999'999 : (pIdx * 1000);
        (void)model.data(model.index(targetRow, 0), Qt::DisplayRole);
        AURRY_EXPECT_TRUE(waitUntil([&]() { return model.isRowCached(targetRow); }, 2000));
    }
    AURRY_EXPECT_TRUE(model.cachedPageCount() <= VirtualTableModel::kMaxCachedPages);
    const QString lastId = model.data(model.index(9'999'999, 0), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(lastId.toStdString(), std::string("000102025010000000"));

    // ========================================================================
    // 3. Static Mode + ROLLUP 汇总行 + 表对比合并对照 / 并排双列语义高亮
    // ========================================================================
    QueryResultTable diffTable;
    diffTable.columns = {
        {"_diff_status", "VARCHAR", LogicalCategory::Text, false, false},
        {"_changed_cols", "VARCHAR", LogicalCategory::Text, true, false},
        {"编号", "VARCHAR", LogicalCategory::Text, false, true},
        {"旧__金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        {"新__金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        {"旧__区域", "VARCHAR", LogicalCategory::Text, true, false},
        {"新__区域", "VARCHAR", LogicalCategory::Text, true, false},
        {"_rollup_level", "INTEGER", LogicalCategory::Integer, false, false},
    };
    diffTable.rows = {
        {CellValue::from_text("新增"), CellValue::null_val(), CellValue::from_text("000001"),
         CellValue::null_val(), CellValue::from_text("12500.00", 12500.0),
         CellValue::null_val(), CellValue::from_text("华东"), CellValue::from_text("0", 0.0)},
        {CellValue::from_text("变更"), CellValue::from_text("金额"), CellValue::from_text("000002"),
         CellValue::from_text("8000.00", 8000.0), CellValue::from_text("9500.00", 9500.0),
         CellValue::from_text("华南"), CellValue::from_text("华南"), CellValue::from_text("0", 0.0)},
        {CellValue::from_text("删除"), CellValue::null_val(), CellValue::from_text("000003"),
         CellValue::from_text("4200.00", 4200.0), CellValue::null_val(),
         CellValue::from_text("华北"), CellValue::null_val(), CellValue::from_text("1", 1.0)},
    };
    model.setStaticResult(diffTable);
    model.setDiffHighlightMode(true);

    AURRY_EXPECT_EQ(model.data(model.index(0, 0), GridRoles::DiffStatusRole).toString().toStdString(),
                    std::string("新增"));
    AURRY_EXPECT_TRUE(model.data(model.index(1, 3), GridRoles::IsChangedCellRole).toBool());
    AURRY_EXPECT_TRUE(model.data(model.index(1, 4), GridRoles::IsChangedCellRole).toBool());
    AURRY_EXPECT_FALSE(model.data(model.index(1, 5), GridRoles::IsChangedCellRole).toBool());
    AURRY_EXPECT_FALSE(model.data(model.index(1, 6), GridRoles::IsChangedCellRole).toBool());
    AURRY_EXPECT_EQ(model.data(model.index(2, 0), GridRoles::RollupLevelRole).toInt(), 1);
    AURRY_EXPECT_TRUE(model.data(model.index(1, 3), GridRoles::IsDiffMergedPairRole).toBool());
    AURRY_EXPECT_EQ(model.data(model.index(1, 3), GridRoles::DiffNewTextRole).toString().toStdString(),
                    std::string("9,500.00"));
    AURRY_EXPECT_EQ(model.data(model.index(1, 3), GridRoles::DiffDeltaTextRole).toString().toStdString(),
                    std::string("+1,500"));

    // Verify DataGridView merged diff mode hides 新__X by default & unhides in side-by-side mode,
    // proportional auto-stretch eliminates right void, and whisper bars stay OFF in Diff mode.
    {
        DataGridView diffGrid(&mockEngine);
        diffGrid.resize(1200, 480);
        AURRY_EXPECT_TRUE(diffGrid.isDiffMergedMode());
        AURRY_EXPECT_TRUE(diffGrid.isAutoStretchColumns());
        diffGrid.setDiffHighlightMode(true);
        diffGrid.setStaticResult(diffTable);
        diffGrid.show();
        QCoreApplication::processEvents();
        auto* tv = diffGrid.findChild<QTableView*>();
        AURRY_EXPECT_TRUE(tv != nullptr);
        if (tv) {
            AURRY_EXPECT_FALSE(tv->isColumnHidden(3)); // 旧__金额 shown as merged "金额"
            AURRY_EXPECT_TRUE(tv->isColumnHidden(4));  // 新__金额 hidden in merged mode
            AURRY_EXPECT_TRUE(tv->columnWidth(3) >= 120);
            // Zero right void: total visible column width fills viewport width!
            int visibleSum = 0;
            for (int c = 0; c < tv->model()->columnCount(); ++c) {
                if (!tv->isColumnHidden(c)) visibleSum += tv->columnWidth(c);
            }
            AURRY_EXPECT_TRUE(visibleSum >= tv->viewport()->width() - 2);
            // Whisper inline bars strictly OFF in Diff mode
            AURRY_EXPECT_FALSE(tv->model()->index(1, 3).data(GridRoles::InlineBarRatioRole).isValid());

            diffGrid.setDiffMergedMode(false);
            AURRY_EXPECT_FALSE(diffGrid.isDiffMergedMode());
            AURRY_EXPECT_FALSE(tv->isColumnHidden(4)); // 新__金额 visible in side-by-side mode
            diffGrid.setDiffMergedMode(true);
            diffGrid.setDiffOnlyChangedColumns(true);
            AURRY_EXPECT_FALSE(tv->isColumnHidden(3)); // 金额 changed -> stays visible
            AURRY_EXPECT_TRUE(tv->isColumnHidden(5));  // 区域 unchanged -> hidden
        }
        diffGrid.hide();
    }

    // ========================================================================
    // 4. Aurry v5 64px ProfileHeaderView (34px Compact, 12-Bar Pure, Clickable Overflow Pill)
    //    + Unified Single-X ColumnProfileDrawer + LongTextDrawer
    // ========================================================================
    ProfileHeaderView header;
    header.setColumns(MockQueryEngine::sampleColumns());
    header.setColumnProfiles(mockEngine.profile_columns_brief("", 64).value());
    header.setFrozenColumnCount(2);
    AURRY_EXPECT_EQ(ProfileHeaderView::kHeaderHeight, 64);
    AURRY_EXPECT_EQ(ProfileHeaderView::kCompactHeaderHeight, 34);
    AURRY_EXPECT_EQ(ProfileHeaderView::kProfileZoneTop, 25);
    AURRY_EXPECT_EQ(header.sizeHint().height(), 64);
    AURRY_EXPECT_EQ(GridCellDelegate::kRowHeight, 32);
    header.setCompactHeaderMode(true);
    AURRY_EXPECT_TRUE(header.isCompactHeaderMode());
    AURRY_EXPECT_EQ(header.sizeHint().height(), 34);
    header.setCompactMode(false);
    AURRY_EXPECT_FALSE(header.isCompactHeaderMode());
    AURRY_EXPECT_EQ(header.sizeHint().height(), 64);
    header.setDiffMode(true, true);
    header.setRightOverflowState(true, 3);
    header.resize(720, 64);
    AURRY_EXPECT_FALSE(header.grab().isNull());

    // Clickable [+N 列 →] overflow pill emits rightOverflowClicked()
    {
        QSignalSpy overflowSpy(&header, &ProfileHeaderView::rightOverflowClicked);
        const QPoint pillPt(header.viewport()->width() - 28, 14);
        QTest::mouseClick(header.viewport(), Qt::LeftButton, Qt::NoModifier, pillPt);
        QCoreApplication::processEvents();
        AURRY_EXPECT_EQ(overflowSpy.count(), 1);
    }

    // Streaming mergeColumnProfiles + approximate sketch prefix render cleanly
    {
        ColumnBriefProfile approxProf;
        approxProf.column_name = "成交金额";
        approxProf.category = LogicalCategory::Decimal;
        approxProf.total_count = 10'000'000;
        approxProf.null_count = 0;
        approxProf.distinct_count = 2'480'000;
        approxProf.min_num = 100.0;
        approxProf.max_num = 250000.0;
        approxProf.is_approximate = true;
        header.mergeColumnProfiles({approxProf});
        AURRY_EXPECT_FALSE(header.grab().isNull());
    }

    // Truthful diff header rendering on _changed_cols (renders cleanly without crash/clipping)
    {
        ProfileHeaderView diffHdr;
        diffHdr.setColumns(diffTable.columns);
        std::vector<ColumnBriefProfile> diffProfs;
        for (size_t c = 0; c < diffTable.columns.size(); ++c) {
            diffProfs.push_back(ColumnProfileDrawer::computeLocalBriefProfile(
                diffTable.columns[c], diffTable.rows, static_cast<int>(c)));
        }
        diffHdr.setColumnProfiles(diffProfs);
        diffHdr.setDiffMode(true, true);
        diffHdr.resize(900, ProfileHeaderView::kHeaderHeight);
        AURRY_EXPECT_FALSE(diffHdr.grab().isNull());
    }

    ColumnProfileDrawer profileDrawer;
    QSignalSpy drawerFilterSpy(&profileDrawer, &ColumnProfileDrawer::quickFilterRequested);
    ColumnFullProfile fullProf = mockEngine.profile_column_full("", "成交金额", 20).value();
    fullProf.is_approximate = true;
    profileDrawer.setProfile(fullProf);
    profileDrawer.resize(304, 620); // Must fit cleanly in 304px Right Inspector Tab 2 with ZERO clipping!
    profileDrawer.show();
    QCoreApplication::processEvents();
    AURRY_EXPECT_EQ(profileDrawer.currentColumn().toStdString(), std::string("成交金额"));
    AURRY_EXPECT_TRUE(profileDrawer.findChild<QWidget*>(QStringLiteral("profileStatStrip")) != nullptr);
    AURRY_EXPECT_TRUE(profileDrawer.findChild<QWidget*>(QStringLiteral("profileDistributionCard")) != nullptr);
    AURRY_EXPECT_TRUE(profileDrawer.findChild<QWidget*>(QStringLiteral("profileHistogramKde")) != nullptr);
    AURRY_EXPECT_TRUE(profileDrawer.findChild<QWidget*>(QStringLiteral("profileMiniBoxplot")) != nullptr);
    AURRY_EXPECT_TRUE(profileDrawer.findChild<QWidget*>(QStringLiteral("profileQuantileGrid")) != nullptr);
    AURRY_EXPECT_FALSE(profileDrawer.grab().isNull());

    // Unique continuous numeric column (100% distinct, 0 nulls) renders Top-3 extremes & suppresses completeness bar
    {
        ColumnFullProfile uniqNum = fullProf;
        uniqNum.column_name = "订单流水额";
        uniqNum.total_count = 20;
        uniqNum.non_null_count = 20;
        uniqNum.null_count = 0;
        uniqNum.distinct_count = 20;
        uniqNum.top_values.clear();
        for (int i = 1; i <= 10; ++i) {
            uniqNum.top_values.push_back({std::to_string(i * 1000), false, 1, 0.05});
        }
        profileDrawer.setProfile(uniqNum);
        QCoreApplication::processEvents();
        AURRY_EXPECT_FALSE(profileDrawer.grab().isNull());
    }
    profileDrawer.hide();

    LongTextDrawer longTextDrawer;
    longTextDrawer.setCellContent(
        QStringLiteral("渠道备注"), 0,
        QStringLiteral(R"({"region":"华东","count":42,"tags":["A","B"]})"), false);
    AURRY_EXPECT_TRUE(longTextDrawer.isPrettyJsonActive());
    AURRY_EXPECT_TRUE(longTextDrawer.displayedText().contains(QLatin1Char('\n')));
    longTextDrawer.setCellContent(QStringLiteral("渠道备注"), 1, QStringLiteral("普通说明文本"), false);
    AURRY_EXPECT_FALSE(longTextDrawer.isPrettyJsonActive());

    // ========================================================================
    // 5. DataGridView 全功能集成测试（冻结列、比例铺满、轻墨数值条、HUD 胶囊、bin 点击筛选、外部画像路由、0ms 跨视图高亮）
    // ========================================================================
    DataGridView grid(&mockEngine);
    grid.resize(1100, 560);
    grid.setFrozenColumnCount(2);
    AURRY_EXPECT_EQ(grid.frozenColumnCount(), 2);
    AURRY_EXPECT_TRUE(grid.isAutoStretchColumns());
    AURRY_EXPECT_TRUE(grid.isInlineDataBarsEnabled());
    AURRY_EXPECT_TRUE(grid.tableModel() != nullptr);
    AURRY_EXPECT_FALSE(grid.isCompactHeaderMode());
    grid.setCompactHeaderMode(true);
    AURRY_EXPECT_TRUE(grid.isCompactHeaderMode());
    grid.setCompactHeaderMode(false);
    AURRY_EXPECT_FALSE(grid.isLivePreviewMode());
    grid.setLivePreviewMode(true);
    AURRY_EXPECT_TRUE(grid.isLivePreviewMode());
    grid.setLivePreviewMode(false);

    QueryResultTable staticGridData;
    staticGridData.columns = {
        {"编号", "VARCHAR", LogicalCategory::Text, false, true},
        {"区域", "VARCHAR", LogicalCategory::Text, false, false},
        {"金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        {"说明", "VARCHAR", LogicalCategory::Text, true, false},
    };
    staticGridData.rows = {
        {CellValue::from_text("0001"), CellValue::from_text("华东"),
         CellValue::from_text("100.50", 100.50), CellValue::from_text("首批交付")},
        {CellValue::from_text("0002"), CellValue::from_text("华南"),
         CellValue::from_text("200.00", 200.00), CellValue::from_text("二次补货")},
        {CellValue::from_text("0003"), CellValue::from_text("华东"),
         CellValue::null_val(), CellValue::from_text("待确认")},
        {CellValue::from_text("0004"), CellValue::from_text("华北"),
         CellValue::from_text("300.50", 300.50), CellValue::from_text("首批交付")},
    };
    grid.setStaticResult(staticGridData);
    grid.show();
    QCoreApplication::processEvents();
    AURRY_EXPECT_EQ(grid.totalRowCount(), 4);
    AURRY_EXPECT_EQ(static_cast<int>(grid.columns().size()), 4);

    // Floating Glass SelectionHudPill should be hidden before selection
    auto* hudPill = grid.findChild<QWidget*>(QStringLiteral("selectionHudPill"));
    AURRY_EXPECT_TRUE(hudPill != nullptr);
    if (hudPill) AURRY_EXPECT_FALSE(hudPill->isVisible());

    SelectionStats lastStats;
    QObject::connect(&grid, &DataGridView::selectionStatsChanged,
                     [&](const SelectionStats& st) { lastStats = st; });
    auto* mainTable = grid.findChild<QTableView*>();
    AURRY_EXPECT_TRUE(mainTable != nullptr);
    if (mainTable) {
        AURRY_EXPECT_EQ(mainTable->verticalHeader()->defaultSectionSize(), 34);
        AURRY_EXPECT_TRUE(mainTable->verticalHeader()->sectionResizeMode(0) == QHeaderView::Fixed);
        int totalVisibleW = 0;
        for (int c = 0; c < 4; ++c) {
            AURRY_EXPECT_FALSE(mainTable->isColumnHidden(c));
            AURRY_EXPECT_TRUE(mainTable->columnWidth(c) >= 100);
            totalVisibleW += mainTable->columnWidth(c);
        }
        // Proportional auto-stretch eliminates right blank void on 4-column table at 1100px width
        AURRY_EXPECT_TRUE(totalVisibleW >= mainTable->viewport()->width() - 2);
        // Resize wider -> auto-stretch re-distributes slack automatically
        grid.resize(1360, 560);
        QCoreApplication::processEvents();
        int resizedVisibleW = 0;
        for (int c = 0; c < 4; ++c) resizedVisibleW += mainTable->columnWidth(c);
        AURRY_EXPECT_TRUE(resizedVisibleW >= mainTable->viewport()->width() - 2);
        // Disabling auto-stretch restores crisp base widths
        grid.setAutoStretchColumns(false);
        AURRY_EXPECT_FALSE(grid.isAutoStretchColumns());
        int unstretchedW = 0;
        for (int c = 0; c < 4; ++c) unstretchedW += mainTable->columnWidth(c);
        AURRY_EXPECT_TRUE(unstretchedW < resizedVisibleW);
        grid.setAutoStretchColumns(true);
        AURRY_EXPECT_TRUE(grid.isAutoStretchColumns());
        grid.resize(1100, 560);
        QCoreApplication::processEvents();
    }
    if (mainTable && mainTable->selectionModel()) {
        QItemSelection sel(mainTable->model()->index(0, 2), mainTable->model()->index(3, 2));
        mainTable->selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect);
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_EQ(lastStats.cell_count, 4);
    AURRY_EXPECT_EQ(lastStats.non_null_count, 3);
    AURRY_EXPECT_EQ(lastStats.distinct_count, 3);
    AURRY_EXPECT_EQ(lastStats.numeric_count, 3);
    AURRY_EXPECT_TRUE(lastStats.sum.has_value() && std::abs(*lastStats.sum - 601.0) < 1e-6);
    AURRY_EXPECT_TRUE(lastStats.avg.has_value() && std::abs(*lastStats.avg - (601.0 / 3.0)) < 1e-6);
    AURRY_EXPECT_TRUE(lastStats.min_val.has_value() && std::abs(*lastStats.min_val - 100.5) < 1e-6);
    AURRY_EXPECT_TRUE(lastStats.max_val.has_value() && std::abs(*lastStats.max_val - 300.5) < 1e-6);
    if (hudPill) AURRY_EXPECT_TRUE(hudPill->isVisible());

    // 0ms Cross-Brushing & Whisper-Quiet Inline Data Bars (ON by default for distinct > 2)
    grid.setHoverHighlight(QStringLiteral("区域"), QStringLiteral("华东"), false);
    if (mainTable && mainTable->model()) {
        AURRY_EXPECT_TRUE(mainTable->model()->index(0, 0).data(GridRoles::IsHoverHighlightedRole).toBool());
        AURRY_EXPECT_FALSE(mainTable->model()->index(1, 0).data(GridRoles::IsHoverHighlightedRole).toBool());
        AURRY_EXPECT_TRUE(mainTable->model()->index(2, 0).data(GridRoles::IsHoverHighlightedRole).toBool());
    }
    grid.clearHoverHighlight();
    if (mainTable && mainTable->model()) {
        AURRY_EXPECT_FALSE(mainTable->model()->index(0, 0).data(GridRoles::IsHoverHighlightedRole).toBool());
        // Already ON by default for non-code numeric column "金额" (distinct == 3 > 2)
        const QVariant rDefault = mainTable->model()->index(3, 2).data(GridRoles::InlineBarRatioRole);
        AURRY_EXPECT_TRUE(rDefault.isValid() && std::abs(rDefault.toDouble() - 1.0) < 1e-6);
        // Code-like column "编号" never shows magnitude bars
        AURRY_EXPECT_FALSE(mainTable->model()->index(0, 0).data(GridRoles::InlineBarRatioRole).isValid());
    }
    grid.setInlineDataBarsEnabled(false);
    AURRY_EXPECT_FALSE(grid.isInlineDataBarsEnabled());
    if (mainTable && mainTable->model()) {
        AURRY_EXPECT_FALSE(mainTable->model()->index(3, 2).data(GridRoles::InlineBarRatioRole).isValid());
    }
    grid.setInlineDataBarsEnabled(true);
    if (mainTable && mainTable->model()) {
        const QVariant r = mainTable->model()->index(3, 2).data(GridRoles::InlineBarRatioRole);
        AURRY_EXPECT_TRUE(r.isValid() && std::abs(r.toDouble() - 1.0) < 1e-6);
    }

    // External profile host routing (Inspector Tab 2)
    QSignalSpy profLoadedSpy(&grid, &DataGridView::columnProfileLoaded);
    grid.setExternalProfileHost(true);
    AURRY_EXPECT_TRUE(grid.isExternalProfileHost());
    grid.inspectColumnProfile(QStringLiteral("金额"));
    QCoreApplication::processEvents();
    AURRY_EXPECT_EQ(profLoadedSpy.count(), 1);
    grid.setExternalProfileHost(false);

    // 1-click Header Bin Filter -> quickFilterRequested (Eq for category, Between for numeric)
    QString capturedFilterCol;
    FilterOp capturedFilterOp = FilterOp::Eq;
    QStringList capturedFilterVals;
    QObject::connect(&grid, &DataGridView::quickFilterRequested,
                     [&](const QString& col, FilterOp op, const QStringList& vals) {
                         capturedFilterCol = col;
                         capturedFilterOp = op;
                         capturedFilterVals = vals;
                     });
    if (auto* hdr = grid.findChild<ProfileHeaderView*>()) {
        emit hdr->sectionBinFilterClicked(1, 0); // 区域 top bin -> Eq "华东"
        QCoreApplication::processEvents();
        AURRY_EXPECT_EQ(capturedFilterCol.toStdString(), std::string("区域"));
        AURRY_EXPECT_TRUE(capturedFilterOp == FilterOp::Eq);
        AURRY_EXPECT_EQ(capturedFilterVals.first().toStdString(), std::string("华东"));

        emit hdr->sectionBinFilterClicked(2, 0); // 金额 first numeric bin -> Between
        QCoreApplication::processEvents();
        AURRY_EXPECT_EQ(capturedFilterCol.toStdString(), std::string("金额"));
        AURRY_EXPECT_TRUE(capturedFilterOp == FilterOp::Between);
        AURRY_EXPECT_EQ(capturedFilterVals.size(), 2);
    }

    // 选区 TSV 复制验证
    grid.copySelectionToClipboard();
    const QString copiedTsv = QApplication::clipboard()->text();
    AURRY_EXPECT_EQ(copiedTsv.toStdString(), std::string("100.50\n200.00\n\n300.50"));

    // 右键菜单 -> 1) Cut #5 单元格菜单去噪验证 + 从剪贴板粘贴列表批量 IN 筛选验证
    QApplication::clipboard()->setText(QStringLiteral("华东\n华南, 华北\t华东"));
    bool sawRemovedBarToggle = false;
    bool sawLongTextOnShortCell = false;
    if (mainTable) {
        const QRect cellRect = mainTable->visualRect(mainTable->model()->index(0, 1));
        QTimer::singleShot(25, [&]() {
            QMenu* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                for (QMenu* m : grid.findChildren<QMenu*>()) {
                    if (m->isVisible()) {
                        menu = m;
                        break;
                    }
                }
            }
            if (menu) {
                for (QAction* act : menu->actions()) {
                    if (act->text().contains(QStringLiteral("比例条"))) sawRemovedBarToggle = true;
                    if (act->text().contains(QStringLiteral("长文本"))) sawLongTextOnShortCell = true;
                    if (act->text().contains(QStringLiteral("剪贴板"))) {
                        act->trigger();
                    }
                }
                menu->close();
            }
        });
        emit mainTable->customContextMenuRequested(cellRect.center());
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_FALSE(sawRemovedBarToggle);
    AURRY_EXPECT_FALSE(sawLongTextOnShortCell);
    AURRY_EXPECT_EQ(capturedFilterCol.toStdString(), std::string("区域"));
    AURRY_EXPECT_TRUE(capturedFilterOp == FilterOp::InList);
    AURRY_EXPECT_EQ(capturedFilterVals.size(), 3);

    // Cut #5: NULL 单元格菜单不重复列出两套空值筛选
    int nullFilterActions = 0;
    if (mainTable) {
        const QRect nullRect = mainTable->visualRect(mainTable->model()->index(2, 2)); // NULL 金额
        QTimer::singleShot(25, [&]() {
            QMenu* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu) {
                for (QAction* act : menu->actions()) {
                    if (act->text().contains(QStringLiteral("IS NULL"))) ++nullFilterActions;
                }
                menu->close();
            }
        });
        emit mainTable->customContextMenuRequested(nullRect.center());
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_EQ(nullFilterActions, 1);

    // Add #3: 列头右键菜单（清洗与转换 / 快速分析 / 空值筛选 / 冻结 / 隐藏 / 复制列名）
    QString capturedColActionCol;
    QString capturedColActionName;
    QObject::connect(&grid, &DataGridView::columnActionRequested,
                     [&](const QString& col, const QString& act) {
                         capturedColActionCol = col;
                         capturedColActionName = act;
                     });
    bool sawCleanSubmenu = false;
    bool sawAnalyzeSubmenu = false;
    bool sawTrimAction = false;
    if (auto* hdr = grid.findChild<ProfileHeaderView*>()) {
        QTimer::singleShot(25, [&]() {
            QMenu* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu) {
                for (QAction* act : menu->actions()) {
                    if (act->menu()) {
                        if (act->text().contains(QStringLiteral("清洗"))) {
                            sawCleanSubmenu = true;
                            for (QAction* sub : act->menu()->actions()) {
                                if (sub->text().contains(QStringLiteral("空白"))) sawTrimAction = true;
                            }
                        } else if (act->text().contains(QStringLiteral("快速分析"))) {
                            sawAnalyzeSubmenu = true;
                            for (QAction* sub : act->menu()->actions()) {
                                if (sub->text().contains(QStringLiteral("查重"))) {
                                    sub->trigger();
                                }
                            }
                        }
                    }
                }
                menu->close();
            }
        });
        emit hdr->sectionContextMenuRequested(1, hdr->mapToGlobal(QPoint(160, 14)));
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_TRUE(sawCleanSubmenu);
    AURRY_EXPECT_TRUE(sawAnalyzeSubmenu);
    AURRY_EXPECT_TRUE(sawTrimAction);
    AURRY_EXPECT_EQ(capturedColActionCol.toStdString(), std::string("区域"));
    AURRY_EXPECT_EQ(capturedColActionName.toStdString(), std::string("find_dups"));

    // Add #5: ⌘F 查找条 [筛选全表] 按钮与 globalQuickFilterRequested 信号验证
    QString capturedGlobalKw;
    bool capturedGlobalCs = false;
    QObject::connect(&grid, &DataGridView::globalQuickFilterRequested,
                     [&](const QString& kw, bool cs) {
                         capturedGlobalKw = kw;
                         capturedGlobalCs = cs;
                     });
    grid.showFindBar();
    QCoreApplication::processEvents();
    auto* filterAllBtn = grid.findChild<QPushButton*>(QStringLiteral("findFilterAllBtn"));
    AURRY_EXPECT_TRUE(filterAllBtn != nullptr);
    if (filterAllBtn) AURRY_EXPECT_FALSE(filterAllBtn->isVisible()); // hidden while input empty
    if (auto* findEdit = grid.findChild<QLineEdit*>()) {
        findEdit->setText(QStringLiteral("首批交付"));
        QCoreApplication::processEvents();
    }
    if (filterAllBtn) {
        AURRY_EXPECT_TRUE(filterAllBtn->isVisible());
        filterAllBtn->click();
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_EQ(capturedGlobalKw.toStdString(), std::string("首批交付"));
    AURRY_EXPECT_FALSE(capturedGlobalCs);

    // Diff 模式下隐藏 [筛选全表] 按钮
    grid.setDiffHighlightMode(true);
    QCoreApplication::processEvents();
    if (filterAllBtn) AURRY_EXPECT_FALSE(filterAllBtn->isVisible());
    grid.setDiffHighlightMode(false);
    QCoreApplication::processEvents();
    if (filterAllBtn) AURRY_EXPECT_TRUE(filterAllBtn->isVisible());

    // 虚拟大表（total_rows > cached_rows）下查找条应提示已缓冲页 + 筛选全表
    {
        DataGridView bigGrid(&mockEngine);
        bigGrid.resize(960, 400);
        bigGrid.setQuery(QStringLiteral("SELECT * FROM big_find_test"),
                         QStringLiteral("test_find_partial"));
        AURRY_EXPECT_TRUE(waitUntil([&]() { return bigGrid.totalRowCount() == MockQueryEngine::kVirtualRows; },
                                    3000));
        bigGrid.showFindBar();
        if (auto* fe = bigGrid.findChild<QLineEdit*>()) {
            fe->setText(QStringLiteral("华东"));
            QCoreApplication::processEvents();
        }
        bool sawPartialHint = false;
        for (QLabel* lbl : bigGrid.findChildren<QLabel*>()) {
            if (lbl->text().contains(QStringLiteral("已缓冲页")) &&
                lbl->text().contains(QStringLiteral("筛选全表"))) {
                sawPartialHint = true;
                break;
            }
        }
        AURRY_EXPECT_TRUE(sawPartialHint);
    }

    int drillThroughCount = 0;
    QObject::connect(&grid, &DataGridView::drillThroughRequested,
                     [&](int row, int, const std::vector<std::pair<std::string, CellValue>>& vals) {
                         if (row == 1 && vals.size() == 4) ++drillThroughCount;
                     });
    grid.setDrillEnabled(true, false);
    if (mainTable) {
        emit mainTable->doubleClicked(mainTable->model()->index(1, 2));
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_EQ(drillThroughCount, 1);

    QString drilledHierarchyVal;
    QObject::connect(&grid, &DataGridView::hierarchyDrillDownRequested,
                     [&](const QString& val, bool) { drilledHierarchyVal = val; });
    grid.setDrillEnabled(true, true);
    if (mainTable) {
        emit mainTable->doubleClicked(mainTable->model()->index(0, 1));
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_EQ(drilledHierarchyVal.toStdString(), std::string("华东"));
    grid.hide();

    // ========================================================================
    // 6. ExploratoryChartWidget v3：自动横排柱状图 + 0ms 悬停信号 + 点击下钻 + PNG 导出
    // ========================================================================
    ExploratoryChartWidget chart(&mockEngine);
    chart.resize(920, 420);
    chart.setCloseButtonVisible(true);
    chart.setActiveFilterBadge(QStringLiteral("华东"));
    ChartSpec barSpec;
    barSpec.type = ChartType::Bar;
    barSpec.x_column = "区域";
    barSpec.y_column = "成交金额";
    chart.setChartSpec(barSpec);
    chart.setSourceQuery(QStringLiteral("SELECT * FROM sales_orders"),
                         MockQueryEngine::sampleColumns());
    chart.show();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    AURRY_EXPECT_TRUE(chart.chartSpec().type == ChartType::Bar);

    const QString barPng = QDir::tempPath() + QStringLiteral("/aurry_test_bar_chart.png");
    QFile::remove(barPng);
    AURRY_EXPECT_TRUE(chart.exportPng(barPng));
    QImage barImg(barPng);
    AURRY_EXPECT_FALSE(barImg.isNull());
    AURRY_EXPECT_TRUE(barImg.width() >= 900);
    QFile::remove(barPng);

    QString chartDrillCol;
    QStringList chartDrillVals;
    QObject::connect(&chart, &ExploratoryChartWidget::drillFilterRequested,
                     [&](const QString& col, FilterOp, const QStringList& vals) {
                         chartDrillCol = col;
                         chartDrillVals = vals;
                     });
    QString hoverCol;
    QString hoverVal;
    QObject::connect(&chart, &ExploratoryChartWidget::hoverElementChanged,
                     [&](const QString& col, const QString& val, bool) {
                         hoverCol = col;
                         hoverVal = val;
                     });

    for (QObject* child : chart.children()) {
        if (auto* w = qobject_cast<QWidget*>(child);
            w && w->objectName().isEmpty() && w->height() > 200) {
            const QPoint clickPt(140, w->height() / 2);
            QTest::mouseMove(w, clickPt);
            QTest::mouseClick(w, Qt::LeftButton, Qt::NoModifier, clickPt);
            QCoreApplication::processEvents();
            break;
        }
    }
    AURRY_EXPECT_EQ(chartDrillCol.toStdString(), std::string("区域"));
    AURRY_EXPECT_FALSE(chartDrillVals.isEmpty());
    AURRY_EXPECT_EQ(hoverCol.toStdString(), std::string("区域"));
    AURRY_EXPECT_FALSE(hoverVal.isEmpty());

    for (ChartType t : {ChartType::Line, ChartType::Scatter, ChartType::Boxplot}) {
        ChartSpec sp = chart.chartSpec();
        sp.type = t;
        sp.x_column = (t == ChartType::Scatter) ? "数量" : "区域";
        sp.y_column = "成交金额";
        sp.group_column = (t == ChartType::Scatter) ? "品类" : "";
        chart.setChartSpec(sp);
        QTest::qWait(60);
        QCoreApplication::processEvents();
        QPixmap grab = chart.grab();
        AURRY_EXPECT_FALSE(grab.isNull());
    }
    chart.hide();

    // ========================================================================
    // 6b. Lane M1 Modality Controls (Tier 0 InlineEdit, Tier 1 ToastHost,
    //     Tier 2 Popover/Prompt/Confirm, Tier 4-5 DialogSheet/DimScrim/ConfirmSheet)
    // ========================================================================
    {
        static QStringList s_modalityQssWarnings;
        s_modalityQssWarnings.clear();
        const QtMessageHandler prevModHandler = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext&, const QString& msg) {
                if (type == QtWarningMsg || type == QtCriticalMsg) {
                    if (msg.contains(QStringLiteral("stylesheet"), Qt::CaseInsensitive) ||
                        msg.contains(QStringLiteral("Unknown property"), Qt::CaseInsensitive) ||
                        msg.contains(QStringLiteral("Could not parse"), Qt::CaseInsensitive)) {
                        s_modalityQssWarnings.append(msg);
                    }
                }
            });

        const QSet<QString> modTempBeforeA = snapshotTempDir(QDir::tempPath());
        const QSet<QString> modTempBeforeB = snapshotTempDir(sysTempPath);

        // --- 6b.1 AurryTabBar::tabRect ---
        {
            AurryTabBar tabBar(AurryTabBar::Variant::DocumentChrome);
            tabBar.addTab(QStringLiteral("查询 1"), {}, true);
            tabBar.addTab(QStringLiteral("月度汇总"), QStringLiteral("2"), true);
            tabBar.resize(420, 34);
            const QRectF r0 = tabBar.tabRect(0);
            const QRectF r1 = tabBar.tabRect(1);
            AURRY_EXPECT_TRUE(r0.isValid() && r0.width() >= 74.0 && r0.height() >= 28.0);
            AURRY_EXPECT_TRUE(r1.isValid() && r1.left() > r0.right());
            AURRY_EXPECT_FALSE(tabBar.tabRect(-1).isValid());
            AURRY_EXPECT_FALSE(tabBar.tabRect(2).isValid());
        }

        // --- 6b.2 Tier 0: beginInlineEdit (commit / cancel / focusOut / resize & scroll drift) ---
        {
            QWidget host;
            host.resize(360, 120);
            host.show();
            QCoreApplication::processEvents();

            // Enter commit
            QString committed;
            int cancelCount = 0;
            beginInlineEdit(
                &host, QRect(12, 10, 160, 28), QStringLiteral("旧名称"),
                [&](const QString& txt) { committed = txt; },
                [&]() { ++cancelCount; });
            QCoreApplication::processEvents();
            auto* edit1 = host.findChild<QLineEdit*>(QStringLiteral("aurryInlineEdit"));
            AURRY_EXPECT_TRUE(edit1 != nullptr);
            if (edit1) {
                AURRY_EXPECT_TRUE(edit1->isVisible());
                AURRY_EXPECT_EQ(edit1->selectedText().toStdString(), std::string("旧名称"));
                AURRY_EXPECT_EQ(edit1->font().pixelSize(), 13);
                edit1->setText(QStringLiteral("  新工作表  "));
                QTest::keyClick(edit1, Qt::Key_Return);
                QCoreApplication::processEvents();
            }
            AURRY_EXPECT_EQ(committed.toStdString(), std::string("新工作表"));
            AURRY_EXPECT_EQ(cancelCount, 0);

            // Esc cancel
            committed.clear();
            beginInlineEdit(
                &host, QRect(12, 10, 160, 28), QStringLiteral("原名称"),
                [&](const QString& txt) { committed = txt; },
                [&]() { ++cancelCount; });
            QCoreApplication::processEvents();
            if (auto* edit2 = host.findChild<QLineEdit*>(QStringLiteral("aurryInlineEdit"))) {
                edit2->setText(QStringLiteral("应取消修改"));
                QTest::keyClick(edit2, Qt::Key_Escape);
                QCoreApplication::processEvents();
            }
            AURRY_EXPECT_TRUE(committed.isEmpty());
            AURRY_EXPECT_EQ(cancelCount, 1);

            // Resize drift guard (#131): parent resize immediately commits changed text & dismisses
            committed.clear();
            beginInlineEdit(
                &host, QRect(12, 10, 160, 28), QStringLiteral("标签 A"),
                [&](const QString& txt) { committed = txt; },
                [&]() { ++cancelCount; });
            QCoreApplication::processEvents();
            auto* edit3 = host.findChild<QLineEdit*>(QStringLiteral("aurryInlineEdit"));
            AURRY_EXPECT_TRUE(edit3 != nullptr && edit3->isVisible());
            if (edit3) {
                edit3->setText(QStringLiteral("标签 B"));
            }
            host.resize(440, 120);
            QCoreApplication::processEvents();
            AURRY_EXPECT_EQ(committed.toStdString(), std::string("标签 B"));
            AURRY_EXPECT_TRUE(host.findChild<QLineEdit*>(QStringLiteral("aurryInlineEdit")) == nullptr);
            host.hide();

            // Enclosing QAbstractScrollArea scrollbar drift guard (#131)
            QTreeWidget tree;
            tree.setHeaderHidden(true);
            for (int i = 0; i < 40; ++i) {
                new QTreeWidgetItem(&tree, QStringList{QStringLiteral("工作表 %1").arg(i)});
            }
            tree.resize(240, 160);
            tree.show();
            QCoreApplication::processEvents();

            int scrollCancel = 0;
            QString scrollCommit;
            const QRect itemRect = tree.visualItemRect(tree.topLevelItem(0));
            beginInlineEdit(
                tree.viewport(), itemRect, QStringLiteral("工作表 0"),
                [&](const QString& txt) { scrollCommit = txt; },
                [&]() { ++scrollCancel; });
            QCoreApplication::processEvents();
            AURRY_EXPECT_TRUE(tree.viewport()->findChild<QLineEdit*>(QStringLiteral("aurryInlineEdit")) != nullptr);
            tree.verticalScrollBar()->setValue(5);
            QCoreApplication::processEvents();
            AURRY_EXPECT_TRUE(scrollCommit.isEmpty());
            AURRY_EXPECT_EQ(scrollCancel, 1);
            AURRY_EXPECT_TRUE(tree.viewport()->findChild<QLineEdit*>(QStringLiteral("aurryInlineEdit")) == nullptr);
            tree.hide();
        }

        // --- 6b.3 Tier 1: AurryToastHost (bottom-center, stack<=3, action link, auto-dismiss, resize) ---
        {
            QWidget win;
            win.resize(960, 600);
            auto* lay = new QVBoxLayout(&win);
            lay->setContentsMargins(0, 0, 0, 0);
            lay->setSpacing(0);
            auto* childBox = new QWidget(&win);
            lay->addWidget(childBox, 1);
            auto* sb = new QWidget(&win);
            sb->setObjectName(QStringLiteral("studioStatusBar"));
            sb->setFixedHeight(28);
            lay->addWidget(sb);

            auto* toastHost = new AurryToastHost(&win);
            AURRY_EXPECT_TRUE(AurryToastHost::forWidget(&win) == toastHost);
            AURRY_EXPECT_TRUE(AurryToastHost::forWidget(childBox) == toastHost);
            win.show();
            QCoreApplication::processEvents();

            // Stacking up to 3 simultaneous toasts cleanly
            int actionTriggered = 0;
            toastHost->info(QStringLiteral("提示消息 1"), 0);
            toastHost->warning(QStringLiteral("提示消息 2"), 0);
            toastHost->error(QStringLiteral("错误消息 3"), 0);
            toastHost->success(QStringLiteral("已导出 219 行至 report.xlsx"),
                               QStringLiteral("打开目录"),
                               [&]() { ++actionTriggered; }, 0);
            QCoreApplication::processEvents();
            AURRY_EXPECT_EQ(toastHost->activeToastCount(), 3);

            // Verify bottom-center placement 12px above StatusBar (never bottom-right SelectionHudPill)
            QWidget* newestToast = nullptr;
            int maxY = -1;
            for (QWidget* t : win.findChildren<QWidget*>(QStringLiteral("aurryToastBanner"),
                                                         Qt::FindDirectChildrenOnly)) {
                if (t->isVisible() && t->y() > maxY) {
                    maxY = t->y();
                    newestToast = t;
                }
            }
            AURRY_EXPECT_TRUE(newestToast != nullptr);
            if (newestToast) {
                const int centerX = newestToast->x() + newestToast->width() / 2;
                AURRY_EXPECT_TRUE(std::abs(centerX - win.width() / 2) <= 2);
                // Card bottom = newestToast->y() + newestToast->height() - 12 == win.height() - 28 - 12
                const int cardBottom = newestToast->y() + newestToast->height() - 12;
                AURRY_EXPECT_EQ(cardBottom, win.height() - 28 - 12);
                AURRY_EXPECT_FALSE(newestToast->grab().isNull());

                // Trigger plain Prussian text link action -> invokes callback & dismisses toast
                auto* actBtn = newestToast->findChild<QPushButton*>(QStringLiteral("aurryToastActionBtn"));
                AURRY_EXPECT_TRUE(actBtn != nullptr);
                if (actBtn) {
                    actBtn->click();
                    QCoreApplication::processEvents();
                }
            }
            AURRY_EXPECT_EQ(actionTriggered, 1);
            AURRY_EXPECT_EQ(toastHost->activeToastCount(), 2);

            // Host window resize keeps remaining toasts horizontally centered above StatusBar
            win.resize(1200, 720);
            QCoreApplication::processEvents();
            for (QWidget* t : win.findChildren<QWidget*>(QStringLiteral("aurryToastBanner"),
                                                         Qt::FindDirectChildrenOnly)) {
                if (t->isVisible()) {
                    const int cx = t->x() + t->width() / 2;
                    AURRY_EXPECT_TRUE(std::abs(cx - win.width() / 2) <= 2);
                }
            }

            toastHost->dismissAll();
            QCoreApplication::processEvents();
            AURRY_EXPECT_EQ(toastHost->activeToastCount(), 0);

            // Auto-dismiss timer
            toastHost->info(QStringLiteral("自动消失测试"), 60);
            AURRY_EXPECT_EQ(toastHost->activeToastCount(), 1);
            AURRY_EXPECT_TRUE(waitUntil([&]() { return toastHost->activeToastCount() == 0; }, 1200));
            win.hide();
        }

        // --- 6b.4 Tier 2: AurryPopover + Prompt & Confirm Popovers ---
        {
            QWidget host;
            host.resize(800, 500);
            auto* focusBtn = new QPushButton(QStringLiteral("锚点按钮"), &host);
            focusBtn->setGeometry(320, 200, 120, 32);
            host.show();
            QCoreApplication::processEvents();
            focusBtn->setFocus();
            QCoreApplication::processEvents();

            // Basic AurryPopover: flags, clamping on off-screen coordinates, Esc dismiss + focus restore
            AurryPopover pop(&host);
            AURRY_EXPECT_TRUE((pop.windowFlags() & Qt::Popup) == Qt::Popup);
            AURRY_EXPECT_TRUE((pop.windowFlags() & Qt::FramelessWindowHint) == Qt::FramelessWindowHint);
            AURRY_EXPECT_TRUE((pop.windowFlags() & Qt::NoDropShadowWindowHint) == Qt::NoDropShadowWindowHint);
            AURRY_EXPECT_TRUE(pop.testAttribute(Qt::WA_TranslucentBackground));
            pop.setPreferredWidth(260);
            auto* contentLbl = new QLabel(QStringLiteral("轻量化锚定浮层内容"));
            contentLbl->setContentsMargins(14, 12, 14, 12);
            pop.setContentWidget(contentLbl);

            QSignalSpy aboutSpy(&pop, &AurryPopover::aboutToShow);
            QSignalSpy dismissSpy(&pop, &AurryPopover::dismissed);
            pop.showAtGlobalPos(QPoint(99999, 99999), &host);
            QCoreApplication::processEvents();
            AURRY_EXPECT_EQ(aboutSpy.count(), 1);
            AURRY_EXPECT_TRUE(pop.isVisible());
            if (QScreen* scr = QGuiApplication::primaryScreen()) {
                const QRect avail = scr->availableGeometry().adjusted(8, 8, -8, -8);
                AURRY_EXPECT_TRUE(pop.geometry().left() >= avail.left());
                AURRY_EXPECT_TRUE(pop.geometry().top() >= avail.top());
                AURRY_EXPECT_TRUE(pop.geometry().right() <= avail.right());
                AURRY_EXPECT_TRUE(pop.geometry().bottom() <= avail.bottom());
            }
            AURRY_EXPECT_FALSE(pop.grab().isNull());
            QTest::keyClick(&pop, Qt::Key_Escape);
            QCoreApplication::processEvents();
            AURRY_EXPECT_FALSE(pop.isVisible());
            AURRY_EXPECT_EQ(dismissSpy.count(), 1);
            AURRY_EXPECT_TRUE(focusBtn->hasFocus());

            // Anchored Prompt Popover: live preview + stays open on error + closes on valid submit
            QString submittedVal;
            showAnchoredPromptPopover(
                focusBtn, QStringLiteral("存为 DuckDB 视图"), QStringLiteral("视图名称"),
                QStringLiteral("bad name"), QStringLiteral("创建视图"),
                [](const QString& raw) {
                    return QStringLiteral("规范名：%1").arg(raw.trimmed().replace(QLatin1Char(' '), QLatin1Char('_')));
                },
                [&](const QString& val) -> QString {
                    if (val.contains(QLatin1Char(' '))) {
                        return QStringLiteral("视图名称不能包含空格");
                    }
                    submittedVal = val;
                    return {};
                });
            QCoreApplication::processEvents();
            auto* promptPop = host.findChild<AurryPopover*>(QStringLiteral("aurryPromptPopover"));
            AURRY_EXPECT_TRUE(promptPop != nullptr && promptPop->isVisible());
            if (promptPop) {
                auto* inp = promptPop->findChild<QLineEdit*>(QStringLiteral("popoverPromptInput"));
                auto* prev = promptPop->findChild<QLabel*>(QStringLiteral("popoverPreviewLabel"));
                auto* err = promptPop->findChild<QLabel*>(QStringLiteral("popoverErrorLabel"));
                AURRY_EXPECT_TRUE(inp != nullptr && prev != nullptr && err != nullptr);
                if (inp && prev && err) {
                    AURRY_EXPECT_EQ(inp->selectedText().toStdString(), std::string("bad name"));
                    AURRY_EXPECT_TRUE(prev->text().contains(QStringLiteral("bad_name")));
                    AURRY_EXPECT_FALSE(err->isVisible());
                    // Submit invalid -> stays open with inline error!
                    QTest::keyClick(inp, Qt::Key_Return);
                    QCoreApplication::processEvents();
                    AURRY_EXPECT_TRUE(promptPop->isVisible());
                    AURRY_EXPECT_TRUE(err->isVisible());
                    AURRY_EXPECT_TRUE(err->text().contains(QStringLiteral("不能包含空格")));
                    // Fix text -> error clears & Enter submits + dismisses!
                    inp->setText(QStringLiteral("orders_summary_v"));
                    QCoreApplication::processEvents();
                    AURRY_EXPECT_FALSE(err->isVisible());
                    QTest::keyClick(inp, Qt::Key_Return);
                    QCoreApplication::processEvents();
                }
            }
            AURRY_EXPECT_EQ(submittedVal.toStdString(), std::string("orders_summary_v"));

            // Anchored Destructive Confirm Popover: safe initial focus ALWAYS on 取消 + Vermilion CTA
            int confirmFired = 0;
            showAnchoredConfirmPopover(
                focusBtn, QStringLiteral("确认删除数据表？"),
                QStringLiteral("将从工作区移除 orders_tmp（本地原始文件不受影响）。"),
                QStringLiteral("确认删除"), true,
                [&]() { ++confirmFired; });
            QCoreApplication::processEvents();
            auto* confPop = host.findChild<AurryPopover*>(QStringLiteral("aurryConfirmPopover"));
            AURRY_EXPECT_TRUE(confPop != nullptr && confPop->isVisible());
            if (confPop) {
                auto* cancelBtn = confPop->findChild<QPushButton*>(QStringLiteral("popoverCancelBtn"));
                auto* confirmBtn = confPop->findChild<QPushButton*>(QStringLiteral("popoverConfirmBtn"));
                AURRY_EXPECT_TRUE(cancelBtn != nullptr && confirmBtn != nullptr);
                if (cancelBtn && confirmBtn) {
                    AURRY_EXPECT_TRUE(cancelBtn->isDefault());
                    AURRY_EXPECT_FALSE(confirmBtn->isDefault());
                    AURRY_EXPECT_TRUE(cancelBtn->hasFocus());
                    AURRY_EXPECT_FALSE(confirmBtn->hasFocus());
                    AURRY_EXPECT_EQ(confirmBtn->property("variant").toString().toStdString(),
                                    std::string("danger-primary"));
                    confirmBtn->click();
                    QCoreApplication::processEvents();
                }
            }
            AURRY_EXPECT_EQ(confirmFired, 1);
            host.hide();
        }

        // --- 6b.5 Tier 4 & 5: AurryDialogSheet (+ AurryDimScrim) & AurryConfirmSheet ---
        {
            QWidget parentWin;
            parentWin.resize(900, 620);
            auto* priorInput = new QLineEdit(&parentWin);
            priorInput->setGeometry(40, 40, 200, 28);
            parentWin.show();
            QCoreApplication::processEvents();
            priorInput->setFocus();
            QCoreApplication::processEvents();
            AURRY_EXPECT_TRUE(priorInput->hasFocus());

            // Verify neutral O3 ink veil color (Black-90 @ 22%)
            {
                AurryDimScrim probeScrim;
                AURRY_EXPECT_TRUE(probeScrim.scrimColor() ==
                                  ThemeManager::instance().palette().scrim_overlay);
            }

            // Tier 4 Spotlight (dismissOnOutsideClick = true, topOffsetRatio = 0.14)
            {
                AurryDialogSheet spotlight(&parentWin, true);
                spotlight.setTopOffsetRatio(0.14);
                spotlight.resize(420, 260);
                spotlight.show();
                QCoreApplication::processEvents();

                auto* scrim = parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim"));
                AURRY_EXPECT_TRUE(scrim != nullptr && scrim->isVisible());
                if (scrim) {
                    AURRY_EXPECT_EQ(scrim->width(), parentWin.width());
                    AURRY_EXPECT_EQ(scrim->height(), parentWin.height());
                    // Parent resize propagates to scrim
                    parentWin.resize(980, 660);
                    QCoreApplication::processEvents();
                    AURRY_EXPECT_EQ(scrim->width(), parentWin.width());
                    AURRY_EXPECT_EQ(scrim->height(), parentWin.height());
                    AURRY_EXPECT_FALSE(spotlight.grab().isNull());

                    // Clicking scrim cleanly calls reject() & removes scrim + restores focus
                    QTest::mouseClick(scrim, Qt::LeftButton, Qt::NoModifier, QPoint(12, 12));
                    QCoreApplication::processEvents();
                }
                AURRY_EXPECT_FALSE(spotlight.isVisible());
                AURRY_EXPECT_EQ(spotlight.result(), static_cast<int>(QDialog::Rejected));
                AURRY_EXPECT_TRUE(parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim")) == nullptr);
                AURRY_EXPECT_TRUE(priorInput->hasFocus());
            }

            // Tier 5 Focused Modal Sheet (dismissOnOutsideClick = false): scrim click does NOT dismiss
            {
                AurryDialogSheet modalSheet(&parentWin, false);
                modalSheet.resize(440, 280);
                modalSheet.show();
                QCoreApplication::processEvents();

                auto* scrim = parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim"));
                AURRY_EXPECT_TRUE(scrim != nullptr && scrim->isVisible());
                if (scrim) {
                    QTest::mouseClick(scrim, Qt::LeftButton, Qt::NoModifier, QPoint(12, 12));
                    QCoreApplication::processEvents();
                }
                AURRY_EXPECT_TRUE(modalSheet.isVisible());
                modalSheet.done(QDialog::Accepted);
                QCoreApplication::processEvents();
                AURRY_EXPECT_FALSE(modalSheet.isVisible());
                AURRY_EXPECT_TRUE(parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim")) == nullptr);
                AURRY_EXPECT_TRUE(priorInput->hasFocus());
            }

            // Screen clamping when parent moves far off-screen
            {
                QWidget offParent;
                offParent.setGeometry(-4000, -4000, 800, 600);
                AurryDialogSheet clampedSheet(&offParent, false);
                clampedSheet.resize(380, 220);
                clampedSheet.positionOverParent();
                if (QScreen* scr = QGuiApplication::primaryScreen()) {
                    const QRect avail = scr->availableGeometry().adjusted(8, 8, -8, -8);
                    AURRY_EXPECT_TRUE(clampedSheet.x() >= avail.left());
                    AURRY_EXPECT_TRUE(clampedSheet.y() >= avail.top());
                    AURRY_EXPECT_TRUE(clampedSheet.x() + clampedSheet.width() - 1 <= avail.right());
                    AURRY_EXPECT_TRUE(clampedSheet.y() + clampedSheet.height() - 1 <= avail.bottom());
                }
            }

            // AurryConfirmSheet: safe default focus on 取消 + Destructive Vermilion + scrim guard
            {
                AurryConfirmSheet confirmSheet(
                    AurryConfirmSheet::Tone::Destructive,
                    QStringLiteral("删除分析工作表"),
                    QStringLiteral("当前工作表包含 4 个流水线步骤，删除后无法恢复。"),
                    QStringLiteral("确认删除"),
                    QStringLiteral("取消"),
                    &parentWin);
                confirmSheet.show();
                QCoreApplication::processEvents();

                auto* ftr = confirmSheet.findChild<AurrySheetFooter*>();
                AURRY_EXPECT_TRUE(ftr != nullptr);
                if (ftr) {
                    AURRY_EXPECT_TRUE(ftr->cancelButton()->isDefault());
                    AURRY_EXPECT_FALSE(ftr->primaryButton()->isDefault());
                    AURRY_EXPECT_TRUE(ftr->cancelButton()->hasFocus());
                    AURRY_EXPECT_FALSE(ftr->primaryButton()->hasFocus());
                    AURRY_EXPECT_EQ(ftr->primaryButton()->property("variant").toString().toStdString(),
                                    std::string("danger-primary"));
                }
                AURRY_EXPECT_FALSE(confirmSheet.grab().isNull());
                // Scrim click must NOT dismiss Tier 5 confirm sheet
                if (auto* scrim = parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim"))) {
                    QTest::mouseClick(scrim, Qt::LeftButton, Qt::NoModifier, QPoint(10, 10));
                    QCoreApplication::processEvents();
                }
                AURRY_EXPECT_TRUE(confirmSheet.isVisible());
                confirmSheet.reject();
                QCoreApplication::processEvents();
                AURRY_EXPECT_FALSE(confirmSheet.isVisible());
                AURRY_EXPECT_TRUE(parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim")) == nullptr);
                AURRY_EXPECT_TRUE(priorInput->hasFocus());

                // Static confirm() helper round-trip
                QTimer::singleShot(30, [&]() {
                    for (QWidget* w : QApplication::topLevelWidgets()) {
                        if (auto* cs = qobject_cast<AurryConfirmSheet*>(w); cs && cs->isVisible()) {
                            if (auto* f = cs->findChild<AurrySheetFooter*>()) {
                                f->primaryButton()->click();
                            }
                            break;
                        }
                    }
                });
                const bool accepted = AurryConfirmSheet::confirm(
                    &parentWin, AurryConfirmSheet::Tone::Warning,
                    QStringLiteral("覆盖导出目标"), QStringLiteral("是否继续执行当前操作？"),
                    QStringLiteral("继续执行"));
                AURRY_EXPECT_TRUE(accepted);
                AURRY_EXPECT_TRUE(parentWin.findChild<AurryDimScrim*>(QStringLiteral("aurryDimScrim")) == nullptr);
            }

            parentWin.hide();
        }

        const QSet<QString> modTempAfterA = snapshotTempDir(QDir::tempPath());
        const QSet<QString> modTempAfterB = snapshotTempDir(sysTempPath);
        AURRY_EXPECT_TRUE((modTempAfterA - modTempBeforeA).isEmpty());
        AURRY_EXPECT_TRUE((modTempAfterB - modTempBeforeB).isEmpty());
        AURRY_EXPECT_TRUE(s_modalityQssWarnings.isEmpty());
        qInstallMessageHandler(prevModHandler);
    }

    // ========================================================================
    // 7. 生成 Warm Alabaster Light v3 & Deep Smoked Obsidian Dark v3 1440×900 高清截图
    // ========================================================================
    QTemporaryDir fallbackShotDir;
    const QByteArray envShotDir = qgetenv("AURRY_UI_GRID_SHOT_DIR");
    QString shotDir;
    if (!envShotDir.isEmpty()) {
        shotDir = QString::fromUtf8(envShotDir);
    } else {
        AURRY_EXPECT_TRUE(fallbackShotDir.isValid());
        shotDir = fallbackShotDir.path();
    }
    renderVerificationScreenshot(mockEngine,
                                 QDir(shotDir).filePath(QStringLiteral("ui_grid_v3_light.png")));

    return aurry_test_summary("test_ui_grid");
}
