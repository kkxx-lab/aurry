#include "tests/test_harness.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/grid/long_text_drawer.hpp"
#include "ui/grid/profile_header_view.hpp"
#include "ui/grid/virtual_table_model.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPixmap>
#include <QSignalSpy>
#include <QSplitter>
#include <QTableView>
#include <QTest>
#include <QTimer>
#include <QVBoxLayout>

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

        // 18 位含前导零长编码（禁止千分位格式化）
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
            noteCell = CellValue::from_text(""); // 空字符串（用于校验与 NULL 胶囊的区分）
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

    Result<std::vector<ColumnBriefProfile>> profile_columns_brief(std::string_view,
                                                                  int32_t) override {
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
            pDate.bins.push_back({"2025-" + std::to_string(i + 1), months[i] * 900, "", ""});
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

    Result<ColumnFullProfile> profile_column_full(std::string_view, std::string_view colName,
                                                  int32_t) override {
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
                                             const std::vector<JoinKeyPair>&) override {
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
            // 箱线图结果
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
            // 散点图结果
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
            // 折线图结果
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
        // 默认柱状图结果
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

void renderVerificationScreenshot(MockQueryEngine& engine, ThemeMode mode,
                                  const QString& outputPath) {
    QFileInfo fi(outputPath);
    if (!fi.dir().exists()) return;

    auto& theme = ThemeManager::instance();
    theme.setMode(mode);

    QWidget window;
    window.resize(1360, 860);
    window.setStyleSheet(theme.buildStylesheet());

    auto* root = new QVBoxLayout(&window);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 精简顶部标题条（配备 Aurry v2 几何棱镜品牌徽标）
    auto* topBar = new QFrame(&window);
    const auto& p = theme.palette();
    topBar->setFixedHeight(44);
    topBar->setStyleSheet(
        QStringLiteral("QFrame { background-color: %1; border-bottom: 1px solid %2; }")
            .arg(p.bg_surface.name(), p.border_hairline.name()));
    auto* topLay = new QHBoxLayout(topBar);
    topLay->setContentsMargins(16, 0, 16, 0);
    topLay->setSpacing(10);

    auto* brandMark = new QLabel(topBar);
    brandMark->setPixmap(renderBrandMark(24, mode == ThemeMode::Dark));
    brandMark->setStyleSheet(QStringLiteral("border: none; background: transparent;"));
    topLay->addWidget(brandMark);

    auto* brand = new QLabel(QStringLiteral("Aurry"), topBar);
    brand->setFont(theme.uiFont(15, true));
    brand->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_primary.name()));
    topLay->addWidget(brand);

    auto* subtitle = new QLabel(
        QStringLiteral("/  销售明细表 · 10,000,000 行虚拟分页 · 冻结 2 列 · %1")
            .arg(mode == ThemeMode::Light ? QStringLiteral("Porcelain v2 浅色")
                                          : QStringLiteral("Obsidian v2 深色")),
        topBar);
    subtitle->setProperty("secondary", true);
    subtitle->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_secondary.name()));
    topLay->addWidget(subtitle);
    topLay->addStretch(1);

    auto* statsChip = new QLabel(QStringLiteral("选区: 未选择"), topBar);
    statsChip->setFont(theme.monoFont(11.5));
    statsChip->setStyleSheet(
        QStringLiteral("background-color: %1; color: %2; border: none; "
                       "border-radius: 6px; padding: 4px 10px;")
            .arg(p.bg_subtle.name(), p.text_secondary.name()));
    topLay->addWidget(statsChip);

    root->addWidget(topBar);

    auto* splitter = new QSplitter(Qt::Vertical, &window);
    splitter->setHandleWidth(1);

    auto* grid = new DataGridView(&engine, splitter);
    QObject::connect(grid, &DataGridView::selectionStatsChanged, [&](const SelectionStats& st) {
        if (st.cell_count == 0) {
            statsChip->setText(QStringLiteral("选区: 未选择"));
            return;
        }
        QString txt = QStringLiteral("选区: 计数 %1 · 非空 %2 · 去重 %3")
                          .arg(st.cell_count)
                          .arg(st.non_null_count)
                          .arg(st.distinct_count);
        if (st.sum.has_value()) {
            txt += QStringLiteral(" · 求和 %1").arg(QString::number(*st.sum, 'f', 2));
        }
        statsChip->setText(txt);
    });
    grid->setFrozenColumnCount(2);
    grid->setThousandSeparatorEnabled(true);
    grid->setQuery(QStringLiteral("SELECT * FROM sales_orders"), QStringLiteral("screenshot_grid"));

    auto* chart = new ExploratoryChartWidget(&engine, splitter);
    ChartSpec spec;
    spec.type = (mode == ThemeMode::Light) ? ChartType::Bar : ChartType::Boxplot;
    spec.x_column = "区域";
    spec.y_column = "成交金额";
    spec.title = (mode == ThemeMode::Light) ? "各区域成交金额汇总分布" : "各区域成交金额箱线图分布";
    chart->setChartSpec(spec);
    chart->setSourceQuery(QStringLiteral("SELECT * FROM sales_orders"),
                          MockQueryEngine::sampleColumns());

    splitter->addWidget(grid);
    splitter->addWidget(chart);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({520, 300});
    root->addWidget(splitter, 1);

    window.show();
    waitUntil([&]() { return grid->totalRowCount() == MockQueryEngine::kVirtualRows; }, 3000);
    // 等待异步列画像与图表数据全部完成
    QTest::qWait(140);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    // 选中一小块区域以展示精准选区高亮与实时统计（先设当前焦点再选区避免清空选区）
    if (auto* tv = grid->findChild<QTableView*>()) {
        if (auto* sm = tv->selectionModel(); sm && tv->model() && tv->model()->rowCount() > 6) {
            tv->setCurrentIndex(tv->model()->index(2, 3));
            QItemSelection sel(tv->model()->index(2, 3), tv->model()->index(5, 4));
            sm->select(sel, QItemSelectionModel::ClearAndSelect);
        }
    }
    // 在浅色截图中悬停第 2 根柱展示深色悬浮阴影 Tooltip + 垂直微光准星
    if (mode == ThemeMode::Light) {
        for (QObject* child : chart->children()) {
            if (auto* w = qobject_cast<QWidget*>(child); w && w->objectName().isEmpty() && w->height() > 160) {
                QTest::mouseMove(w, QPoint(static_cast<int>(w->width() * 0.28), w->height() / 2));
                break;
            }
        }
    }
    // 在 Obsidian 深色截图中同时展开右侧列详细画像抽屉（点击 成交金额 迷你分布区）
    if (mode == ThemeMode::Dark) {
        if (auto* hdr = grid->findChild<ProfileHeaderView*>()) {
            emit hdr->sectionProfileClicked(3);
            QTest::qWait(120);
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
    // 1. ThemeManager v2 & aurry_icons.hpp 测试
    // ========================================================================
    auto& theme = ThemeManager::instance();
    AURRY_EXPECT_TRUE(theme.mode() == ThemeMode::Light);
    AURRY_EXPECT_EQ(theme.palette().bg_canvas.name().toUpper().toStdString(), std::string("#F5F6F8"));
    AURRY_EXPECT_EQ(theme.palette().bg_surface.name().toUpper().toStdString(), std::string("#FFFFFF"));
    AURRY_EXPECT_EQ(theme.palette().accent.name().toUpper().toStdString(), std::string("#3B5BDB"));

    // 验证全部核心矢量图标与品牌棱镜徽标 2x HiDPI 渲染
    for (IconId id : {IconId::Table, IconId::ExternalView, IconId::Sheet, IconId::Hierarchy,
                      IconId::Branch, IconId::Database, IconId::SqlTerminal, IconId::TableDiff,
                      IconId::FolderOpen, IconId::Save, IconId::Import, IconId::Export,
                      IconId::Plus, IconId::Refresh, IconId::Search, IconId::Command,
                      IconId::Sun, IconId::Moon, IconId::Filter, IconId::ChartBar,
                      IconId::ChartLine, IconId::ChartScatter, IconId::ChartBox,
                      IconId::UploadCloud, IconId::Maximize}) {
        QPixmap pm = renderIconPixmap(id, theme.palette().text_primary, 16);
        AURRY_EXPECT_FALSE(pm.isNull());
        AURRY_EXPECT_EQ(pm.width(), 32);
        AURRY_EXPECT_FALSE(renderIcon(id, theme.palette().accent, 16).isNull());
    }
    QPixmap brandLight = renderBrandMark(28, false);
    QPixmap brandDark = renderBrandMark(56, true);
    AURRY_EXPECT_FALSE(brandLight.isNull());
    AURRY_EXPECT_EQ(brandLight.width(), 56);
    AURRY_EXPECT_FALSE(brandDark.isNull());
    AURRY_EXPECT_EQ(brandDark.width(), 112);

    QSignalSpy themeSpy(&theme, &ThemeManager::themeChanged);
    theme.toggle();
    AURRY_EXPECT_TRUE(theme.mode() == ThemeMode::Dark);
    AURRY_EXPECT_EQ(themeSpy.count(), 1);
    AURRY_EXPECT_EQ(theme.palette().bg_canvas.name().toUpper().toStdString(), std::string("#0D0F13"));
    AURRY_EXPECT_EQ(theme.palette().accent.name().toUpper().toStdString(), std::string("#5C7CFA"));

    const QString darkQss = theme.buildStylesheet();
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QPushButton[variant=\"primary\"]")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QPushButton[variant=\"accent\"]")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QPushButton[variant=\"ghost\"]")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QPushButton[variant=\"danger\"]")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QTableView")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QHeaderView")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QScrollBar:vertical")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QStatusBar")));
    AURRY_EXPECT_TRUE(darkQss.contains(QStringLiteral("QProgressBar")));

    theme.setMode(ThemeMode::Light);
    AURRY_EXPECT_TRUE(theme.mode() == ThemeMode::Light);
    AURRY_EXPECT_TRUE(theme.monoFont(12.5).fixedPitch());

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

    // 校验 18 位前导零编码不受千分位影响
    const QString id0 = model.data(model.index(0, 0), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(id0.toStdString(), std::string("000102025000000001"));

    // 校验 DECIMAL(18,2) 精确千分位格式化与开关切换
    const QString amt0Grouped = model.data(model.index(0, 3), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(amt0Grouped.toStdString(), std::string("1,250.50"));
    model.setThousandSeparatorEnabled(false);
    const QString amt0Raw = model.data(model.index(0, 3), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(amt0Raw.toStdString(), std::string("1250.50"));
    model.setThousandSeparatorEnabled(true);

    // 校验 NULL 与空字符串清晰区分
    // row 6: 成交金额 is NULL
    AURRY_EXPECT_TRUE(model.data(model.index(6, 3), GridRoles::IsNullRole).toBool());
    AURRY_EXPECT_EQ(model.data(model.index(6, 3), Qt::DisplayRole).toString().toStdString(),
                    std::string(""));
    // row 2: 渠道备注 is empty string "" (not NULL)
    AURRY_EXPECT_FALSE(model.data(model.index(2, 6), GridRoles::IsNullRole).toBool());
    AURRY_EXPECT_EQ(model.data(model.index(2, 6), Qt::DisplayRole).toString().toStdString(),
                    std::string(""));

    // 模拟跳转到千万行尾部（第 9,999,999 行）并连续访问 40 个不同页验证 LRU 恒定内存
    for (int pIdx = 1; pIdx <= 40; ++pIdx) {
        const int targetRow = (pIdx == 40) ? 9'999'999 : (pIdx * 1000);
        (void)model.data(model.index(targetRow, 0), Qt::DisplayRole);
        AURRY_EXPECT_TRUE(waitUntil([&]() { return model.isRowCached(targetRow); }, 2000));
    }
    AURRY_EXPECT_TRUE(model.cachedPageCount() <= VirtualTableModel::kMaxCachedPages);
    const QString lastId = model.data(model.index(9'999'999, 0), Qt::DisplayRole).toString();
    AURRY_EXPECT_EQ(lastId.toStdString(), std::string("000102025010000000"));

    // ========================================================================
    // 3. Static Mode + ROLLUP 汇总行 + 表对比语义差异高亮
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

    // ========================================================================
    // 4. ProfileHeaderView + ColumnProfileDrawer + LongTextDrawer 测试
    // ========================================================================
    ProfileHeaderView header;
    header.setColumns(MockQueryEngine::sampleColumns());
    header.setColumnProfiles(mockEngine.profile_columns_brief("", 64).value());
    header.setFrozenColumnCount(2);
    AURRY_EXPECT_EQ(header.sizeHint().height(), ProfileHeaderView::kHeaderHeight);

    ColumnProfileDrawer profileDrawer;
    QSignalSpy drawerFilterSpy(&profileDrawer, &ColumnProfileDrawer::quickFilterRequested);
    profileDrawer.setProfile(mockEngine.profile_column_full("", "成交金额", 20).value());
    profileDrawer.resize(340, 620);
    profileDrawer.show();
    QCoreApplication::processEvents();
    AURRY_EXPECT_EQ(profileDrawer.currentColumn().toStdString(), std::string("成交金额"));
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
    // 5. DataGridView 全功能集成测试（冻结列、选区聚合统计、剪贴板批量 IN、查找、钻取）
    // ========================================================================
    DataGridView grid(&mockEngine);
    grid.resize(1100, 560);
    grid.setFrozenColumnCount(2);
    AURRY_EXPECT_EQ(grid.frozenColumnCount(), 2);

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

    // 拖拽选区聚合统计验证（选中 金额 列全部 4 行：100.50, 200.00, NULL, 300.50）
    SelectionStats lastStats;
    QObject::connect(&grid, &DataGridView::selectionStatsChanged,
                     [&](const SelectionStats& st) { lastStats = st; });
    auto* mainTable = grid.findChild<QTableView*>();
    AURRY_EXPECT_TRUE(mainTable != nullptr);
    if (mainTable) {
        // 严格校验冻结前 2 列后，非冻结列 (col 2, 3) 保持可见且宽度正常（绝不被设为 0）
        for (int c = 0; c < 4; ++c) {
            AURRY_EXPECT_FALSE(mainTable->isColumnHidden(c));
            AURRY_EXPECT_TRUE(mainTable->columnWidth(c) >= 100);
        }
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

    // 选区 TSV 复制验证
    grid.copySelectionToClipboard();
    const QString copiedTsv = QApplication::clipboard()->text();
    AURRY_EXPECT_EQ(copiedTsv.toStdString(), std::string("100.50\n200.00\n\n300.50"));

    // 右键菜单 -> 从剪贴板粘贴列表批量 IN 筛选验证
    QApplication::clipboard()->setText(QStringLiteral("华东\n华南, 华北\t华东"));
    QString capturedFilterCol;
    FilterOp capturedFilterOp = FilterOp::Eq;
    QStringList capturedFilterVals;
    QObject::connect(&grid, &DataGridView::quickFilterRequested,
                     [&](const QString& col, FilterOp op, const QStringList& vals) {
                         capturedFilterCol = col;
                         capturedFilterOp = op;
                         capturedFilterVals = vals;
                     });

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
                    if (act->text().contains(QStringLiteral("剪贴板"))) {
                        act->trigger();
                        break;
                    }
                }
                menu->close();
            }
        });
        emit mainTable->customContextMenuRequested(cellRect.center());
        QCoreApplication::processEvents();
    }
    AURRY_EXPECT_EQ(capturedFilterCol.toStdString(), std::string("区域"));
    AURRY_EXPECT_TRUE(capturedFilterOp == FilterOp::InList);
    AURRY_EXPECT_EQ(capturedFilterVals.size(), 3);

    // 查找条验证
    grid.showFindBar();
    QCoreApplication::processEvents();
    if (auto* findEdit = grid.findChild<QLineEdit*>()) {
        findEdit->setText(QStringLiteral("首批交付"));
        QCoreApplication::processEvents();
    }

    // 钻取模式（穿透明细 & 层级下钻）验证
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
    // 6. ExploratoryChartWidget：4 种图表异步加载 + 点击下钻筛选 + PNG 导出
    // ========================================================================
    ExploratoryChartWidget chart(&mockEngine);
    chart.resize(920, 420);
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

    // 验证点击柱状图元素触发 drillFilterRequested
    QString chartDrillCol;
    QStringList chartDrillVals;
    QObject::connect(&chart, &ExploratoryChartWidget::drillFilterRequested,
                     [&](const QString& col, FilterOp, const QStringList& vals) {
                         chartDrillCol = col;
                         chartDrillVals = vals;
                     });
    // 查找内部画布控件并模拟鼠标悬停与点击第一根柱子
    for (QObject* child : chart.children()) {
        if (auto* w = qobject_cast<QWidget*>(child); w && w->objectName().isEmpty() && w->height() > 200) {
            const QPoint clickPt(140, w->height() / 2);
            QTest::mouseMove(w, clickPt);
            QTest::mouseClick(w, Qt::LeftButton, Qt::NoModifier, clickPt);
            QCoreApplication::processEvents();
            break;
        }
    }
    AURRY_EXPECT_EQ(chartDrillCol.toStdString(), std::string("区域"));
    AURRY_EXPECT_FALSE(chartDrillVals.isEmpty());

    // 依次验证 Line / Scatter / Boxplot 渲染无崩溃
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
    // 7. 生成 Porcelain Light v2 & Obsidian Dark v2 高清验证截图
    // ========================================================================
    const QString brainDir =
        QStringLiteral("/Users/kkxx/.gemini/antigravity/brain/b3d78707-c32a-4941-a9b0-e86a6f551c85");
    if (QDir(brainDir).exists()) {
        renderVerificationScreenshot(mockEngine, ThemeMode::Light,
                                     brainDir + QStringLiteral("/ui_grid_v2_porcelain_light.png"));
        renderVerificationScreenshot(mockEngine, ThemeMode::Dark,
                                     brainDir + QStringLiteral("/ui_grid_v2_obsidian_dark.png"));
    }

    return aurry_test_summary("test_ui_grid");
}
