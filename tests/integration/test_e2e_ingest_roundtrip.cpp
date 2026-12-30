#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "ingest/xlsx_writer.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"

#include <iconv.h>
#include <sqlite3.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace aurry;
namespace fs = std::filesystem;

namespace {

struct ScopedTempDir {
    fs::path path;
    ScopedTempDir() {
        auto base = fs::temp_directory_path();
        path = base / ("aurry_e2e_ingest_" + generate_id("t"));
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write_bytes(const fs::path& p, const std::string& data) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    AURRY_EXPECT_TRUE(ofs.is_open());
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.close();
}

std::string read_bytes(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    AURRY_EXPECT_TRUE(ifs.is_open());
    return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

std::string convert_encoding(std::string_view utf8, const char* target_enc) {
    iconv_t cd = iconv_open(target_enc, "UTF-8");
    AURRY_EXPECT_TRUE(cd != reinterpret_cast<iconv_t>(-1));
    if (cd == reinterpret_cast<iconv_t>(-1)) return {};

    std::string in_buf(utf8);
    char* in_ptr = in_buf.data();
    size_t in_left = in_buf.size();

    std::string out(utf8.size() * 4 + 64, '\0');
    char* out_ptr = out.data();
    size_t out_left = out.size();

    size_t rc = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
    iconv_close(cd);
    AURRY_EXPECT_TRUE(rc != static_cast<size_t>(-1));
    AURRY_EXPECT_EQ(in_left, 0u);
    out.resize(out.size() - out_left);
    return out;
}

bool contains_str(const std::vector<std::string>& vec, std::string_view needle) {
    for (const auto& s : vec) {
        if (s == needle) return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// 1. 脏数据编码、前导废行、18位长编码/前导零保护与 DECIMAL(18,2) 精确汇总
// ----------------------------------------------------------------------------
void test_dirty_csv_encodings_and_precision(IQueryEngine* engine,
                                            IIngestService* ingest,
                                            const fs::path& dir) {
    // 1a. GB18030 / GBK 中文 CSV + 18 位身份证/银行卡号 + 前导零编码
    {
        const fs::path gbk_csv = dir / "records_gb18030.csv";
        const std::string utf8_content =
            "证件号,卡号,部门编码,部门名称,金额\n"
            "11010119900101123X,6222020200123456789,000123,华东研发中心,12345678901234.56\n"
            "110101199205064568,6222020200987654321,001099,华南运营部,0.01\n"
            "31010119881212001X,6222020200555666777,000007,西南服务中心,100.00\n";
        write_bytes(gbk_csv, convert_encoding(utf8_content, "GB18030"));

        auto prev = ingest->preview_file(gbk_csv.string());
        AURRY_EXPECT_TRUE(prev.has_value());
        AURRY_EXPECT_TRUE(prev->detected_encoding == FileEncoding::Gb18030 ||
                          prev->detected_encoding == FileEncoding::Gbk);
        AURRY_EXPECT_TRUE(contains_str(prev->protected_id_columns, "卡号"));
        AURRY_EXPECT_TRUE(contains_str(prev->protected_id_columns, "部门编码"));

        ImportRequest req;
        req.path = gbk_csv.string();
        req.target_name = "gbk_records";
        req.mode = ImportMode::ManagedTable;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, 3);

        auto q = engine->execute_sync(
            "SELECT \"证件号\", \"卡号\", \"部门编码\", \"部门名称\", \"金额\" "
            "FROM gbk_records ORDER BY \"部门编码\" ASC");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), 3u);
        AURRY_EXPECT_EQ(q->rows[0][2].text, std::string("000007"));
        AURRY_EXPECT_EQ(q->rows[1][0].text, std::string("11010119900101123X"));
        AURRY_EXPECT_EQ(q->rows[1][1].text, std::string("6222020200123456789"));
        AURRY_EXPECT_EQ(q->rows[1][2].text, std::string("000123"));
        AURRY_EXPECT_EQ(q->rows[1][3].text, std::string("华东研发中心"));

        // 验证 DECIMAL(w,s) 原生保留：直接 SUM("金额") 无需手动 CAST 即精确无浮点漂移
        auto gbk_desc = engine->describe_sql("SELECT \"金额\" FROM gbk_records");
        AURRY_EXPECT_TRUE(gbk_desc.has_value());
        AURRY_EXPECT_EQ(gbk_desc->size(), 1u);
        AURRY_EXPECT_TRUE((*gbk_desc)[0].duckdb_type.rfind("DECIMAL(", 0) == 0);
        auto sum_q = engine->execute_sync(
            "SELECT CAST(SUM(\"金额\") AS VARCHAR) AS total FROM gbk_records");
        AURRY_EXPECT_TRUE(sum_q.has_value());
        AURRY_EXPECT_EQ(sum_q->rows[0][0].text, std::string("12345678901334.57"));
    }

    // 1b. 大量 0.10 累加 DECIMAL(18,2) 精确验证（原生 DECIMAL 列直接 SUM 无 99.99999999999986 漂移）
    {
        const fs::path dec_csv = dir / "decimal_torture.csv";
        std::string body = "seq,amt\n";
        for (int i = 1; i <= 1000; ++i) {
            body += std::to_string(i) + ",0.10\n";
        }
        body += "1001,12345678901234.56\n";
        body += "1002,0.01\n";
        write_bytes(dec_csv, body);

        ImportRequest req;
        req.path = dec_csv.string();
        req.target_name = "decimal_torture";
        req.mode = ImportMode::ManagedTable;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, 1002);

        auto dec_desc = engine->describe_sql("SELECT amt FROM decimal_torture");
        AURRY_EXPECT_TRUE(dec_desc.has_value());
        AURRY_EXPECT_EQ(dec_desc->size(), 1u);
        AURRY_EXPECT_TRUE((*dec_desc)[0].duckdb_type.rfind("DECIMAL(", 0) == 0);

        auto sum_q = engine->execute_sync(
            "SELECT CAST(SUM(amt) AS VARCHAR) FROM decimal_torture");
        AURRY_EXPECT_TRUE(sum_q.has_value());
        AURRY_EXPECT_EQ(sum_q->rows[0][0].text, std::string("12345678901334.57"));
    }

    // 1c. UTF-8-BOM CSV（确保首列名不含残留 BOM 字节）
    {
        const fs::path bom_csv = dir / "utf8_bom.csv";
        std::string content = "\xEF\xBB\xBF";
        content += "编号,城市,数值\n000101,上海,88.50\n000102,北京,99.25\n";
        write_bytes(bom_csv, content);

        auto prev = ingest->preview_file(bom_csv.string());
        AURRY_EXPECT_TRUE(prev.has_value());
        AURRY_EXPECT_TRUE(prev->detected_encoding == FileEncoding::Utf8Bom);
        AURRY_EXPECT_EQ(prev->columns[0].name, std::string("编号"));

        ImportRequest req;
        req.path = bom_csv.string();
        req.target_name = "bom_tbl";
        req.mode = ImportMode::ManagedTable;
        AURRY_EXPECT_TRUE(ingest->import_data(req).has_value());
        auto q = engine->execute_sync("SELECT \"编号\", \"城市\" FROM bom_tbl ORDER BY \"编号\"");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), 2u);
        AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("000101"));
        AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("上海"));
    }

    // 1d. UTF-16LE TSV（含 FF FE BOM + 制表符分隔 + 中文与长编码）
    {
        const fs::path u16_tsv = dir / "utf16le_data.tsv";
        const std::string utf8_tsv =
            "账号\t名称\t额度\n"
            "6222020200123456789\t测试客户甲\t5000.00\n"
            "000123\t测试客户乙\t6000.50\n";
        std::string payload = std::string("\xFF\xFE", 2) + convert_encoding(utf8_tsv, "UTF-16LE");
        write_bytes(u16_tsv, payload);

        auto prev = ingest->preview_file(u16_tsv.string());
        AURRY_EXPECT_TRUE(prev.has_value());
        AURRY_EXPECT_TRUE(prev->detected_encoding == FileEncoding::Utf16Le);
        AURRY_EXPECT_EQ(prev->detected_delimiter, '\t');

        ImportRequest req;
        req.path = u16_tsv.string();
        req.target_name = "utf16_tbl";
        req.mode = ImportMode::ManagedTable;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, 2);

        auto q = engine->execute_sync("SELECT \"账号\", \"名称\" FROM utf16_tbl ORDER BY \"账号\"");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("000123"));
        AURRY_EXPECT_EQ(q->rows[1][0].text, std::string("6222020200123456789"));
        AURRY_EXPECT_EQ(q->rows[1][1].text, std::string("测试客户甲"));
    }

    // 1e. 前导废行 CSV（标题/导出时间/空行，自动嗅探 skip_rows）
    {
        const fs::path junk_csv = dir / "leading_junk.csv";
        const std::string content =
            "系统导出报表 - 2025年度汇总\n"
            "导出时间: 2025-12-31 18:00:00\n"
            "\n"
            "编码,产品名,单价,数量\n"
            "000123,精密传感器,299.50,10\n"
            "000456,工业控制器,1280.00,5\n"
            "000789,通信模块,450.25,8\n";
        write_bytes(junk_csv, content);

        auto prev = ingest->preview_file(junk_csv.string());
        AURRY_EXPECT_TRUE(prev.has_value());
        AURRY_EXPECT_EQ(prev->suggested_skip_rows, 3);
        AURRY_EXPECT_EQ(prev->columns.size(), 4u);
        AURRY_EXPECT_EQ(prev->columns[0].name, std::string("编码"));

        ImportRequest req;
        req.path = junk_csv.string();
        req.target_name = "junk_skipped";
        req.mode = ImportMode::ManagedTable;
        req.csv.skip_rows = prev->suggested_skip_rows;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, 3);
    }
}

// ----------------------------------------------------------------------------
// 2. 100% 离线多 Sheet .xlsx 写入 -> 预览 -> 导入 -> 查询 -> 导出 .xlsx -> 再导入闭环
// ----------------------------------------------------------------------------
void test_offline_multisheet_xlsx_roundtrip(IQueryEngine* engine,
                                            IIngestService* ingest,
                                            const fs::path& dir) {
    const fs::path src_xlsx = dir / "multi_sheet_src.xlsx";
    {
        XlsxWriter writer(src_xlsx.string());
        std::vector<ColumnSchema> cols1 = {
            ColumnSchema{"证件号", "VARCHAR", LogicalCategory::Text, false, true},
            ColumnSchema{"卡号", "VARCHAR", LogicalCategory::Text, false, true},
            ColumnSchema{"代码", "VARCHAR", LogicalCategory::Text, false, true},
            ColumnSchema{"城市", "VARCHAR", LogicalCategory::Text, true, false},
            ColumnSchema{"业务日期", "DATE", LogicalCategory::Date, true, false},
            ColumnSchema{"金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
            ColumnSchema{"备注", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("订单明细", cols1, true).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("11010119900101123X"),
            CellValue::from_text("6222020200123456789"),
            CellValue::from_text("000123"),
            CellValue::from_text("杭州 & 宁波 <华东>"),
            CellValue::from_text("2025-02-28"),
            CellValue::from_text("12500.50", 12500.50),
            CellValue::null_val(), // 稀疏 NULL
        }).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("310101199912310019"),
            CellValue::from_text("6222020200999888777"),
            CellValue::from_text("000456"),
            CellValue::from_text("成都"),
            CellValue::from_text("2024-02-29"), // 闰年日期
            CellValue::from_text("8800.00", 8800.00),
            CellValue::from_text("正常订单"),
        }).has_value());
        AURRY_EXPECT_TRUE(writer.end_sheet().has_value());

        std::vector<ColumnSchema> cols2 = {
            ColumnSchema{"区域", "VARCHAR", LogicalCategory::Text, false, false},
            ColumnSchema{"负责人", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("地区维表", cols2, true).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("华东"), CellValue::from_text("张明"),
        }).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("西南"), CellValue::from_text("李华"),
        }).has_value());
        AURRY_EXPECT_TRUE(writer.end_sheet().has_value());

        auto fin = writer.finish();
        AURRY_EXPECT_TRUE(fin.has_value());
        AURRY_EXPECT_EQ(*fin, 4);
    }

    // 预览应识别 2 个工作表
    auto prev = ingest->preview_file(src_xlsx.string());
    AURRY_EXPECT_TRUE(prev.has_value());
    AURRY_EXPECT_TRUE(prev->detected_format == SourceFormat::Xlsx);
    AURRY_EXPECT_EQ(prev->xlsx_sheets.size(), 2u);
    AURRY_EXPECT_EQ(prev->xlsx_sheets[0].name, std::string("订单明细"));
    AURRY_EXPECT_EQ(prev->xlsx_sheets[1].name, std::string("地区维表"));

    // 导入工作表 1 & 工作表 2
    ImportRequest r1;
    r1.path = src_xlsx.string();
    r1.target_name = "xlsx_orders";
    r1.format = SourceFormat::Xlsx;
    r1.xlsx.sheet_name = "订单明细";
    auto i1 = ingest->import_data(r1);
    AURRY_EXPECT_TRUE(i1.has_value());
    AURRY_EXPECT_EQ(i1->row_count, 2);

    ImportRequest r2;
    r2.path = src_xlsx.string();
    r2.target_name = "xlsx_dim";
    r2.format = SourceFormat::Xlsx;
    r2.xlsx.sheet_name = "地区维表";
    auto i2 = ingest->import_data(r2);
    AURRY_EXPECT_TRUE(i2.has_value());
    AURRY_EXPECT_EQ(i2->row_count, 2);

    // 导出为新 .xlsx 再重新导入校验闭环无损
    const fs::path exported_xlsx = dir / "roundtrip_out.xlsx";
    ExportRequest er;
    er.sql = "SELECT * FROM xlsx_orders ORDER BY \"代码\" ASC";
    er.output_path = exported_xlsx.string();
    er.format = ExportFormat::Xlsx;
    er.sheet_name = "导出核验";
    auto exp_res = ingest->export_data(er);
    AURRY_EXPECT_TRUE(exp_res.has_value());
    AURRY_EXPECT_EQ(exp_res->rows_exported, 2);

    ImportRequest r3;
    r3.path = exported_xlsx.string();
    r3.target_name = "xlsx_reimported";
    r3.format = SourceFormat::Xlsx;
    auto i3 = ingest->import_data(r3);
    AURRY_EXPECT_TRUE(i3.has_value());
    AURRY_EXPECT_EQ(i3->row_count, 2);

    auto q = engine->execute_sync(
        "SELECT \"证件号\", \"卡号\", \"代码\", \"城市\", CAST(\"业务日期\" AS VARCHAR), \"金额\", \"备注\" "
        "FROM xlsx_reimported ORDER BY \"代码\" ASC");
    AURRY_EXPECT_TRUE(q.has_value());
    AURRY_EXPECT_EQ(q->rows.size(), 2u);
    AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("11010119900101123X"));
    AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("6222020200123456789"));
    AURRY_EXPECT_EQ(q->rows[0][2].text, std::string("000123"));
    AURRY_EXPECT_EQ(q->rows[0][3].text, std::string("杭州 & 宁波 <华东>"));
    AURRY_EXPECT_EQ(q->rows[0][4].text, std::string("2025-02-28"));
    AURRY_EXPECT_TRUE(q->rows[0][6].is_null); // 稀疏 NULL 完整保留
    AURRY_EXPECT_EQ(q->rows[1][4].text, std::string("2024-02-29"));
    AURRY_EXPECT_EQ(q->rows[1][6].text, std::string("正常订单"));
}

// ----------------------------------------------------------------------------
// 3. 真实 .sqlite 只读导入 + 外部 .duckdb 只读导入（源文件零修改校验）
// ----------------------------------------------------------------------------
void test_sqlite_and_external_duckdb_readonly(IQueryEngine* engine,
                                              IIngestService* ingest,
                                              const fs::path& dir) {
    // 3a. 构造真实 .sqlite 数据库
    const fs::path sq_path = dir / "source_data.sqlite";
    {
        sqlite3* db = nullptr;
        AURRY_EXPECT_EQ(sqlite3_open(sq_path.string().c_str(), &db), SQLITE_OK);
        const char* ddl =
            "CREATE TABLE sq_orders (id INTEGER PRIMARY KEY, code TEXT, city TEXT, amt REAL);"
            "INSERT INTO sq_orders VALUES (1, '000123', '南京', 1200.50);"
            "INSERT INTO sq_orders VALUES (2, '6222020200123456789', '苏州', 3400.75);"
            "CREATE TABLE sq_meta (k TEXT, v TEXT);"
            "INSERT INTO sq_meta VALUES ('ver', '1.0');";
        char* errmsg = nullptr;
        int rc = sqlite3_exec(db, ddl, nullptr, nullptr, &errmsg);
        if (errmsg) sqlite3_free(errmsg);
        AURRY_EXPECT_EQ(rc, SQLITE_OK);
        sqlite3_close(db);
    }

    const auto sq_bytes_before = read_bytes(sq_path);
    const auto sq_size_before = fs::file_size(sq_path);
    const auto sq_mtime_before = fs::last_write_time(sq_path);

    auto sq_prev = ingest->preview_file(sq_path.string());
    AURRY_EXPECT_TRUE(sq_prev.has_value());
    AURRY_EXPECT_TRUE(sq_prev->detected_format == SourceFormat::Sqlite);
    AURRY_EXPECT_TRUE(contains_str(sq_prev->sub_tables, "sq_orders"));
    AURRY_EXPECT_TRUE(contains_str(sq_prev->sub_tables, "sq_meta"));

    ImportRequest sq_req;
    sq_req.path = sq_path.string();
    sq_req.target_name = "imported_sqlite_orders";
    sq_req.format = SourceFormat::Sqlite;
    sq_req.sub_table_name = "sq_orders";
    sq_req.mode = ImportMode::ManagedTable;
    auto sq_imp = ingest->import_data(sq_req);
    AURRY_EXPECT_TRUE(sq_imp.has_value());
    AURRY_EXPECT_EQ(sq_imp->row_count, 2);

    auto sq_q = engine->execute_sync(
        "SELECT code, city FROM imported_sqlite_orders ORDER BY id ASC");
    AURRY_EXPECT_TRUE(sq_q.has_value());
    AURRY_EXPECT_EQ(sq_q->rows[0][0].text, std::string("000123"));
    AURRY_EXPECT_EQ(sq_q->rows[0][1].text, std::string("南京"));
    AURRY_EXPECT_EQ(sq_q->rows[1][0].text, std::string("6222020200123456789"));

    // 断言 .sqlite 原文件字节、大小与 mtime 绝对零篡改
    AURRY_EXPECT_EQ(fs::file_size(sq_path), sq_size_before);
    AURRY_EXPECT_TRUE(fs::last_write_time(sq_path) == sq_mtime_before);
    AURRY_EXPECT_EQ(read_bytes(sq_path), sq_bytes_before);

    // 3b. 构造真实外部 .duckdb 文件并只读预览+导入
    const fs::path ext_ddb = dir / "external_source.duckdb";
    {
        auto tmp_eng = create_duckdb_engine();
        AURRY_EXPECT_TRUE(tmp_eng->execute_ddl(
            "CREATE TABLE ext_products AS SELECT * FROM (VALUES "
            "('P001', '核心模块', 1999.00), ('P002', '扩展组件', 599.50)) AS t(sku, title, price);")
                              .has_value());
        AURRY_EXPECT_TRUE(tmp_eng->save_as(ext_ddb.string()).has_value());
        AURRY_EXPECT_TRUE(tmp_eng->checkpoint().has_value());
    }

    const auto ddb_size_before = fs::file_size(ext_ddb);
    const auto ddb_mtime_before = fs::last_write_time(ext_ddb);

    auto ddb_prev = ingest->preview_file(ext_ddb.string());
    AURRY_EXPECT_TRUE(ddb_prev.has_value());
    AURRY_EXPECT_TRUE(ddb_prev->detected_format == SourceFormat::DuckDb);
    AURRY_EXPECT_TRUE(contains_str(ddb_prev->sub_tables, "ext_products"));

    ImportRequest ddb_req;
    ddb_req.path = ext_ddb.string();
    ddb_req.target_name = "imported_ext_products";
    ddb_req.format = SourceFormat::DuckDb;
    ddb_req.sub_table_name = "ext_products";
    ddb_req.mode = ImportMode::ManagedTable;
    auto ddb_imp = ingest->import_data(ddb_req);
    AURRY_EXPECT_TRUE(ddb_imp.has_value());
    AURRY_EXPECT_EQ(ddb_imp->row_count, 2);

    auto ddb_q = engine->execute_sync(
        "SELECT sku, title FROM imported_ext_products ORDER BY sku");
    AURRY_EXPECT_TRUE(ddb_q.has_value());
    AURRY_EXPECT_EQ(ddb_q->rows[0][1].text, std::string("核心模块"));

    AURRY_EXPECT_EQ(fs::file_size(ext_ddb), ddb_size_before);
    AURRY_EXPECT_TRUE(fs::last_write_time(ext_ddb) == ddb_mtime_before);
}

// ----------------------------------------------------------------------------
// 4. 文件夹多文件批量合并 (_source_file) + 外部零拷贝链接视图 vs 托管表（零修改校验）
// ----------------------------------------------------------------------------
void test_folder_batch_and_external_link_immutability(IQueryEngine* engine,
                                                      IIngestService* ingest,
                                                      const fs::path& dir) {
    const fs::path batch_dir = dir / "monthly_csvs";
    fs::create_directories(batch_dir);

    write_bytes(batch_dir / "2025_01.csv",
                "order_id,region,amount\n000001,华东,100.00\n000002,华南,200.00\n");
    // 列顺序互换 + GB18030 编码，验证 UNION ALL BY NAME + 自动转码
    write_bytes(batch_dir / "2025_02.csv",
                convert_encoding("region,amount,order_id\n华北,300.00,000003\n西南,400.00,000004\n",
                                 "GB18030"));
    write_bytes(batch_dir / "2025_03.csv",
                "order_id,region,amount\n000005,华东,500.00\n");

    FolderImportOptions fopts;
    fopts.glob_pattern = "*.csv";
    fopts.add_source_file_column = true;
    fopts.union_by_name = true;

    auto fprev = ingest->preview_folder(batch_dir.string(), fopts);
    AURRY_EXPECT_TRUE(fprev.has_value());
    AURRY_EXPECT_EQ(fprev->matched_files.size(), 3u);

    ImportRequest freq;
    freq.path = batch_dir.string();
    freq.target_name = "folder_union_all";
    freq.format = SourceFormat::FolderBatch;
    freq.mode = ImportMode::ManagedTable;
    freq.folder = fopts;
    auto fimp = ingest->import_data(freq);
    AURRY_EXPECT_TRUE(fimp.has_value());
    AURRY_EXPECT_EQ(fimp->row_count, 5);

    auto fq = engine->execute_sync(
        "SELECT COUNT(*), COUNT(DISTINCT \"_source_file\"), SUM(CAST(amount AS DECIMAL(18,2))) "
        "FROM folder_union_all");
    AURRY_EXPECT_TRUE(fq.has_value());
    AURRY_EXPECT_EQ(fq->rows[0][0].text, std::string("5"));
    AURRY_EXPECT_EQ(fq->rows[0][1].text, std::string("3"));
    AURRY_EXPECT_EQ(fq->rows[0][2].text, std::string("1500.00"));

    // 外部零拷贝链接视图 vs 托管表（校验源文件 bytes/size/mtime 绝不被修改）
    const fs::path immut_csv = dir / "immutable_source.csv";
    write_bytes(immut_csv,
                "acc_id,region,amount\n"
                "000123456789012345,华东,1000.25\n"
                "000987654321098765,华南,2000.75\n");

    const auto bytes_before = read_bytes(immut_csv);
    const auto size_before = fs::file_size(immut_csv);
    const auto mtime_before = fs::last_write_time(immut_csv);

    ImportRequest ext_req;
    ext_req.path = immut_csv.string();
    ext_req.target_name = "ext_link_view";
    ext_req.mode = ImportMode::ExternalView;
    auto ext_res = ingest->import_data(ext_req);
    AURRY_EXPECT_TRUE(ext_res.has_value());
    AURRY_EXPECT_TRUE(ext_res->mode == ImportMode::ExternalView);

    ImportRequest mgr_req = ext_req;
    mgr_req.target_name = "mgr_copy_table";
    mgr_req.mode = ImportMode::ManagedTable;
    auto mgr_res = ingest->import_data(mgr_req);
    AURRY_EXPECT_TRUE(mgr_res.has_value());
    AURRY_EXPECT_EQ(mgr_res->row_count, 2);

    auto ext_q = engine->execute_sync("SELECT acc_id, amount FROM ext_link_view ORDER BY acc_id");
    auto mgr_q = engine->execute_sync("SELECT acc_id, amount FROM mgr_copy_table ORDER BY acc_id");
    AURRY_EXPECT_TRUE(ext_q.has_value() && mgr_q.has_value());
    AURRY_EXPECT_EQ(ext_q->rows.size(), 2u);
    AURRY_EXPECT_EQ(ext_q->rows[0][0].text, std::string("000123456789012345"));
    AURRY_EXPECT_EQ(ext_q->rows[0][0].text, mgr_q->rows[0][0].text);

    auto rels = engine->list_relations();
    AURRY_EXPECT_TRUE(rels.has_value());
    bool saw_ext = false, saw_mgr = false;
    for (const auto& r : *rels) {
        if (r.name == "ext_link_view" && r.kind == RelationKind::ExternalView) saw_ext = true;
        if (r.name == "mgr_copy_table" && r.kind == RelationKind::Table) saw_mgr = true;
    }
    AURRY_EXPECT_TRUE(saw_ext);
    AURRY_EXPECT_TRUE(saw_mgr);

    AURRY_EXPECT_EQ(fs::file_size(immut_csv), size_before);
    AURRY_EXPECT_TRUE(fs::last_write_time(immut_csv) == mtime_before);
    AURRY_EXPECT_EQ(read_bytes(immut_csv), bytes_before);
}

// ----------------------------------------------------------------------------
// 5. 单文件 .aurrydb save_as -> close -> reopen 全量无损闭环
// ----------------------------------------------------------------------------
void test_aurrydb_save_close_reopen_roundtrip(IPipelineCompiler* compiler, const fs::path& dir) {
    const fs::path ws_file = dir / "full_project.aurrydb";
    const fs::path ext_csv = dir / "ws_ext_ref.csv";
    write_bytes(ext_csv, "k,v\nA,10\nB,20\n");

    WorkspaceState expected;
    expected.workspace_name = "全量闭环测试工程";
    expected.theme = "dark"; // legacy value normalized to "light" on save/load
    expected.thousand_sep_enabled = false;
    expected.active_sheet_id = "sheet_main";

    expected.sources.push_back(SourceDef{
        "src_1", "ws_orders", "managed", "csv", "/dummy/orders.csv", "{\"encoding\":\"utf8\"}"});

    SheetDef sh;
    sh.id = "sheet_main";
    sh.name = "订单多步分析";
    sh.pipeline.version = 1;
    sh.pipeline.source_relation = "ws_orders";
    FilterSpec fspec;
    fspec.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "100", "number"));
    sh.pipeline.steps.push_back(PipelineStep{"stp_1", StepKind::Filter, "金额>=100", true, fspec});
    AggregatePivotSpec aspec;
    aspec.mode = AggregateMode::GroupBy;
    aspec.group_by = {"region"};
    aspec.rollup = true;
    aspec.aggregations = {AggSpec{AggFunc::Sum, "amount", "总额", 0.95, ",", false}};
    sh.pipeline.steps.push_back(PipelineStep{"stp_2", StepKind::AggregatePivot, "区域汇总", true, aspec});
    sh.drill_state = DrillState{true, "hier_geo", 1, {DrillPathFilter{0, "大区", "华东", false}}};
    sh.view_state.frozen_columns = 2;
    sh.view_state.active_preview_step = 0;
    sh.view_state.show_chart = true;
    sh.view_state.chart = ChartSpec{ChartType::Bar, "region", "amount", "", "区域金额"};
    expected.sheets.push_back(sh);

    expected.hierarchies.push_back(DimensionHierarchy{
        "hier_geo", "地区层级", "ws_orders", HierarchyKind::ColumnPath,
        {HierarchyLevel{"大区", "region", ""}, HierarchyLevel{"城市", "city", ""}}, ""});
    expected.hierarchies.push_back(DimensionHierarchy{
        "hier_dt", "日期层级", "ws_orders", HierarchyKind::DatePart,
        {HierarchyLevel{"年", "", "year"}, HierarchyLevel{"月", "", "month"}}, "order_date"});

    expected.sql_tabs.push_back(SqlTabDef{
        "tab_1", "参数化统计", "SELECT * FROM ws_orders WHERE region = $r",
        {SqlParamDef{"r", "text", "华东"}}, 0});

    expected.bookmarks.push_back(BookmarkDef{
        "bm_1", "重点视图书签", "sheet", "sheet_main", "{\"note\":\"ok\"}"});

    // 保存并彻底关闭引擎 1
    {
        auto eng1 = create_duckdb_engine();
        auto ing1 = create_ingest_service(eng1.get());
        AURRY_EXPECT_TRUE(eng1->execute_ddl(
            "CREATE TABLE ws_orders AS SELECT * FROM (VALUES "
            "('华东', '上海', DATE '2025-01-10', 150.00), "
            "('华东', '南京', DATE '2025-02-15', 250.00), "
            "('华南', '深圳', DATE '2025-03-20', 80.00)) AS t(region, city, order_date, amount);")
                              .has_value());
        AURRY_EXPECT_TRUE(eng1->execute_ddl(
            "CREATE VIEW ws_orders_high AS SELECT * FROM ws_orders WHERE amount >= 100;")
                              .has_value());
        ImportRequest ext_r;
        ext_r.path = ext_csv.string();
        ext_r.target_name = "ws_ext_view";
        ext_r.mode = ImportMode::ExternalView;
        AURRY_EXPECT_TRUE(ing1->import_data(ext_r).has_value());

        AURRY_EXPECT_TRUE(eng1->save_workspace_state(expected).has_value());
        AURRY_EXPECT_TRUE(eng1->save_as(ws_file.string()).has_value());
        AURRY_EXPECT_TRUE(eng1->checkpoint().has_value());
    }

    // 用全新引擎 2 重新打开 .aurrydb 并逐项核验
    {
        auto eng2 = create_duckdb_engine();
        AURRY_EXPECT_TRUE(eng2->open_file(ws_file.string()).has_value());
        AURRY_EXPECT_FALSE(eng2->workspace_info().is_scratch);

        auto rels = eng2->list_relations();
        AURRY_EXPECT_TRUE(rels.has_value());
        bool has_tbl = false, has_view = false, has_ext = false;
        for (const auto& r : *rels) {
            if (r.name == "ws_orders" && r.kind == RelationKind::Table) has_tbl = true;
            if (r.name == "ws_orders_high" && r.kind == RelationKind::View) has_view = true;
            if (r.name == "ws_ext_view" && r.kind == RelationKind::ExternalView) has_ext = true;
        }
        AURRY_EXPECT_TRUE(has_tbl);
        AURRY_EXPECT_TRUE(has_view);
        AURRY_EXPECT_TRUE(has_ext);

        auto loaded_res = eng2->load_workspace_state();
        AURRY_EXPECT_TRUE(loaded_res.has_value());
        const auto& st = loaded_res.value();
        AURRY_EXPECT_EQ(st.workspace_name, expected.workspace_name);
        AURRY_EXPECT_EQ(st.theme, std::string("light"));
        AURRY_EXPECT_FALSE(st.thousand_sep_enabled);
        AURRY_EXPECT_EQ(st.active_sheet_id, std::string("sheet_main"));
        AURRY_EXPECT_EQ(st.sources.size(), 1u);
        AURRY_EXPECT_EQ(st.sheets.size(), 1u);
        AURRY_EXPECT_EQ(st.sheets[0].pipeline.steps.size(), 2u);
        AURRY_EXPECT_TRUE(st.sheets[0].drill_state.active);
        AURRY_EXPECT_EQ(st.sheets[0].drill_state.path_filters.size(), 1u);
        AURRY_EXPECT_EQ(st.sheets[0].view_state.frozen_columns, 2);
        AURRY_EXPECT_TRUE(st.sheets[0].view_state.show_chart);
        AURRY_EXPECT_EQ(st.hierarchies.size(), 2u);
        AURRY_EXPECT_EQ(st.sql_tabs.size(), 1u);
        AURRY_EXPECT_EQ(st.sql_tabs[0].params.size(), 1u);
        AURRY_EXPECT_EQ(st.sql_tabs[0].params[0].value, std::string("华东"));
        AURRY_EXPECT_EQ(st.bookmarks.size(), 1u);
        AURRY_EXPECT_EQ(st.bookmarks[0].title, std::string("重点视图书签"));

        // 校验恢复后的流水线可直接编译并在恢复的托管表上执行
        auto comp = compiler->compile(st.sheets[0].pipeline);
        AURRY_EXPECT_TRUE(comp.has_value());
        auto q = eng2->execute_sync(comp->sql);
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), 2u); // 华东 + ROLLUP总计
    }
}

// ----------------------------------------------------------------------------
// 6. 5,000,000 行规模性能压测 + 溢盘与严格零网络配置核验
// ----------------------------------------------------------------------------
void test_5m_scale_benchmark_and_offline_settings(IPipelineCompiler* compiler) {
    auto eng = create_duckdb_engine();
    AURRY_EXPECT_TRUE(eng->open_scratch().has_value());

    // 6a. 零网络气隙与外存溢盘设置核验
    auto cfg = eng->execute_sync(
        "SELECT name, value FROM duckdb_settings() "
        "WHERE name IN ('autoinstall_known_extensions', 'autoload_known_extensions', "
        "'temp_directory', 'memory_limit')");
    AURRY_EXPECT_TRUE(cfg.has_value());
    std::unordered_map<std::string, std::string> settings;
    for (const auto& r : cfg->rows) {
        settings[r[0].text] = r[1].text;
    }
    AURRY_EXPECT_EQ(settings["autoinstall_known_extensions"], std::string("false"));
    AURRY_EXPECT_EQ(settings["autoload_known_extensions"], std::string("false"));
    AURRY_EXPECT_TRUE(!settings["temp_directory"].empty());
    AURRY_EXPECT_TRUE(!settings["memory_limit"].empty());
    AURRY_EXPECT_TRUE(fs::exists(eng->temp_directory()));
    std::cout << "[5M Benchmark] DuckDB settings: autoinstall="
              << settings["autoinstall_known_extensions"]
              << ", autoload=" << settings["autoload_known_extensions"]
              << ", memory_limit=" << settings["memory_limit"]
              << ", temp_directory=" << settings["temp_directory"] << "\n";

    // 6b. 构建 5,000,000 行真实数据集
    auto t0 = std::chrono::steady_clock::now();
    AURRY_EXPECT_TRUE(eng->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE bench_5m AS
        SELECT
            i AS id,
            CASE (i % 6)
                WHEN 0 THEN '华东' WHEN 1 THEN '华南' WHEN 2 THEN '华北'
                WHEN 3 THEN '西南' WHEN 4 THEN '西北' ELSE '东北'
            END AS region,
            CASE ((i // 6) % 4)
                WHEN 0 THEN '电子' WHEN 1 THEN '办公' WHEN 2 THEN '配件' ELSE '服务'
            END AS category,
            CAST(ROUND(((i * 37) % 100000) / 100.0, 2) AS DECIMAL(18,2)) AS amount,
            CAST(1 + (i % 50) AS INTEGER) AS qty
        FROM range(1, 5000001) AS t(i);
    )SQL").has_value());
    auto t1 = std::chrono::steady_clock::now();
    double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    auto cnt = eng->count_rows("SELECT * FROM bench_5m");
    AURRY_EXPECT_TRUE(cnt.has_value());
    AURRY_EXPECT_EQ(*cnt, 5000000);

    // 6c. 中段分页 (offset=2,500,000, limit=200, with COUNT(*)) 与尾段分页 (offset=4,999,800, no COUNT)
    auto mid_t0 = std::chrono::steady_clock::now();
    auto mid_page = eng->fetch_page_sync("SELECT * FROM bench_5m", 2500000, 200, true);
    auto mid_t1 = std::chrono::steady_clock::now();
    double mid_ms = std::chrono::duration<double, std::milli>(mid_t1 - mid_t0).count();
    AURRY_EXPECT_TRUE(mid_page.has_value());
    AURRY_EXPECT_EQ(mid_page->rows.size(), 200u);
    AURRY_EXPECT_EQ(mid_page->total_rows, 5000000);
    AURRY_EXPECT_EQ(mid_page->rows[0][0].text, std::string("2500001"));

    auto tail_t0 = std::chrono::steady_clock::now();
    auto tail_page = eng->fetch_page_sync("SELECT * FROM bench_5m", 4999800, 200, false);
    auto tail_t1 = std::chrono::steady_clock::now();
    double tail_ms = std::chrono::duration<double, std::milli>(tail_t1 - tail_t0).count();
    AURRY_EXPECT_TRUE(tail_page.has_value());
    AURRY_EXPECT_EQ(tail_page->rows.size(), 200u);
    AURRY_EXPECT_EQ(tail_page->rows.back()[0].text, std::string("5000000"));

    // 6d. 500 万行 4 列迷你画像 (region, category, amount, qty)
    auto prof_t0 = std::chrono::steady_clock::now();
    auto profs = eng->profile_columns_brief(
        "SELECT region, category, amount, qty FROM bench_5m", 4);
    auto prof_t1 = std::chrono::steady_clock::now();
    double prof_ms = std::chrono::duration<double, std::milli>(prof_t1 - prof_t0).count();
    AURRY_EXPECT_TRUE(profs.has_value());
    AURRY_EXPECT_EQ(profs->size(), 4u);
    for (const auto& p : *profs) {
        AURRY_EXPECT_EQ(p.total_count, 5000000);
        AURRY_EXPECT_TRUE(!p.bins.empty());
    }

    // 6e. 500 万行多步 CTE 流水线 (Filter + Aggregate + Window PctOfGroup + Sort)
    PipelineDef pipe;
    pipe.source_relation = "bench_5m";
    FilterSpec f1;
    f1.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "200", "number"));
    pipe.steps.push_back(PipelineStep{"b1", StepKind::Filter, "金额>=200", true, f1});

    AggregatePivotSpec agg;
    agg.mode = AggregateMode::GroupBy;
    agg.group_by = {"region", "category"};
    agg.aggregations = {
        AggSpec{AggFunc::CountAll, "", "笔数", 0.95, ",", false},
        AggSpec{AggFunc::Sum, "amount", "总金额", 0.95, ",", false},
        AggSpec{AggFunc::Avg, "qty", "平均数量", 0.95, ",", false},
    };
    pipe.steps.push_back(PipelineStep{"b2", StepKind::AggregatePivot, "区域品类汇总", true, agg});

    ComputeWindowSpec cw;
    ComputeItem pct;
    pct.output_column = "区域占比";
    pct.mode = ComputeMode::Window;
    pct.window_func = WindowFunc::PctOfGroup;
    pct.target_column = "总金额";
    pct.partition_by = {"region"};
    cw.items.push_back(pct);
    pipe.steps.push_back(PipelineStep{"b3", StepKind::ComputeWindow, "区域占比", true, cw});

    SortSliceSpec ss;
    ss.sort_keys = {SortSpec{"总金额", false, false}};
    pipe.steps.push_back(PipelineStep{"b4", StepKind::SortSlice, "金额降序", true, ss});

    auto comp = compiler->compile(pipe);
    AURRY_EXPECT_TRUE(comp.has_value());

    auto cte_t0 = std::chrono::steady_clock::now();
    auto cte_res = eng->execute_sync(comp->sql, 1000);
    auto cte_t1 = std::chrono::steady_clock::now();
    double cte_ms = std::chrono::duration<double, std::milli>(cte_t1 - cte_t0).count();
    AURRY_EXPECT_TRUE(cte_res.has_value());
    AURRY_EXPECT_EQ(cte_res->rows.size(), 24u); // 6 regions x 4 categories

    std::cout << "[5M Benchmark] 5,000,000-row table build:        " << build_ms << " ms\n"
              << "[5M Benchmark] Mid page (offset=2.5M, w/ COUNT): " << mid_ms << " ms\n"
              << "[5M Benchmark] Tail page (offset=4.9998M):       " << tail_ms << " ms\n"
              << "[5M Benchmark] 4-col brief profile (5M rows):    " << prof_ms << " ms\n"
              << "[5M Benchmark] 4-step CTE (Filter+Agg+Win+Sort): " << cte_ms << " ms\n";
}

// ----------------------------------------------------------------------------
// 7. DuckDB sniff_csv 容错拒收表、20,480 行长编码扫描与复杂 CSV 方言端到端验证
// ----------------------------------------------------------------------------
void test_duckdb_sniff_csv_rejects_and_dialects(IQueryEngine* engine,
                                                IIngestService* ingest,
                                                const fs::path& dir) {
    // 7a. 异常行容错入库（store_rejects = true + 默认拒收表 + 自定义拒收表 + rejects_limit + ExternalView 拒绝）
    {
        const fs::path bad_csv = dir / "malformed_orders.csv";
        const std::string content =
            "id,city,amt\n"
            "1,北京,10.50\n"
            "2,上海,20.25,EXTRA_A\n"
            "3,深圳,30.00\n"
            "4,广州,40.75,EXTRA_C\n"
            "5,杭州,50.00\n";
        write_bytes(bad_csv, content);

        // ExternalView 禁止开启 store_rejects
        ImportRequest bad_view_req;
        bad_view_req.path = bad_csv.string();
        bad_view_req.target_name = "bad_view_rejects";
        bad_view_req.mode = ImportMode::ExternalView;
        bad_view_req.csv.store_rejects = true;
        auto bad_view_res = ingest->import_data(bad_view_req);
        AURRY_EXPECT_FALSE(bad_view_res.has_value());
        AURRY_EXPECT_EQ(static_cast<int>(bad_view_res.error().code),
                        static_cast<int>(ErrorCode::InvalidArgument));

        // ManagedTable 默认拒收表名 <target_name>_rejects
        ImportRequest req;
        req.path = bad_csv.string();
        req.target_name = "malformed_orders";
        req.mode = ImportMode::ManagedTable;
        req.csv.store_rejects = true;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, 3);
        AURRY_EXPECT_EQ(imp->rejected_row_count, 2);
        AURRY_EXPECT_EQ(imp->rejects_table_name, std::string("malformed_orders_rejects"));

        auto sum_q = engine->execute_sync(
            "SELECT CAST(SUM(amt) AS VARCHAR) FROM malformed_orders");
        AURRY_EXPECT_TRUE(sum_q.has_value());
        AURRY_EXPECT_EQ(sum_q->rows[0][0].text, std::string("90.50"));

        auto rej_q = engine->execute_sync("SELECT COUNT(*) FROM malformed_orders_rejects");
        AURRY_EXPECT_TRUE(rej_q.has_value());
        AURRY_EXPECT_EQ(rej_q->rows[0][0].text, std::string("2"));

        // 重复覆盖导入不应累加旧拒收行
        auto imp_again = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp_again.has_value());
        AURRY_EXPECT_EQ(imp_again->rejected_row_count, 2);

        // 自定义拒收表名 + rejects_limit = 1
        ImportRequest lim_req;
        lim_req.path = bad_csv.string();
        lim_req.target_name = "malformed_orders_lim";
        lim_req.mode = ImportMode::ManagedTable;
        lim_req.csv.store_rejects = true;
        lim_req.csv.rejects_table = "custom_order_rejects";
        lim_req.csv.rejects_limit = 1;
        auto lim_imp = ingest->import_data(lim_req);
        AURRY_EXPECT_TRUE(lim_imp.has_value());
        AURRY_EXPECT_EQ(lim_imp->row_count, 3);
        AURRY_EXPECT_EQ(lim_imp->rejects_table_name, std::string("custom_order_rejects"));
        AURRY_EXPECT_EQ(lim_imp->rejected_row_count, 1);
    }

    // 7b. 第 2,400 行（> 2,000 行且在 20,480 行采样窗内）才出现 18 位长编码与前导零编码，必须保持 VARCHAR
    {
        const fs::path late_id_csv = dir / "late_protected_ids.csv";
        std::string body = "seq,account_no,dept_code,amt\n";
        body.reserve(128 * 1024);
        for (int i = 1; i <= 2500; ++i) {
            if (i == 2400) {
                body += std::to_string(i) + ",110101199001011234,000789,12.50\n";
            } else {
                body += std::to_string(i) + "," + std::to_string(1000 + i) + "," +
                        std::to_string(10 + (i % 80)) + ",1.00\n";
            }
        }
        write_bytes(late_id_csv, body);

        auto prev = ingest->preview_file(late_id_csv.string());
        AURRY_EXPECT_TRUE(prev.has_value());
        AURRY_EXPECT_TRUE(contains_str(prev->protected_id_columns, "account_no"));
        AURRY_EXPECT_TRUE(contains_str(prev->protected_id_columns, "dept_code"));

        ImportRequest req;
        req.path = late_id_csv.string();
        req.target_name = "late_ids_tbl";
        req.mode = ImportMode::ManagedTable;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, 2500);

        auto desc = engine->describe_sql("SELECT account_no, dept_code, amt FROM late_ids_tbl");
        AURRY_EXPECT_TRUE(desc.has_value());
        AURRY_EXPECT_EQ((*desc)[0].duckdb_type, std::string("VARCHAR"));
        AURRY_EXPECT_EQ((*desc)[1].duckdb_type, std::string("VARCHAR"));
        AURRY_EXPECT_TRUE((*desc)[2].duckdb_type.rfind("DECIMAL(", 0) == 0);

        auto q = engine->execute_sync(
            "SELECT account_no, dept_code FROM late_ids_tbl WHERE seq = 2400");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), 1u);
        AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("110101199001011234"));
        AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("000789"));
    }

    // 7c. 反斜杠转义引号、跨越 512 KiB 边界的多行引号字段、注释行与非标准分隔符
    {
        // 反斜杠转义引号
        const fs::path bs_csv = dir / "backslash_escape.csv";
        write_bytes(bs_csv,
                    "id,note,amt\n"
                    "1,\"hello \\\"quoted\\\", world\",12.34\n"
                    "2,\"plain text\",56.78\n");

        auto bs_prev = ingest->preview_file(bs_csv.string());
        AURRY_EXPECT_TRUE(bs_prev.has_value());
        AURRY_EXPECT_EQ(bs_prev->columns.size(), 3u);
        AURRY_EXPECT_EQ(bs_prev->sample_rows.size(), 2u);
        AURRY_EXPECT_EQ(bs_prev->sample_rows[0][1].text, std::string("hello \"quoted\", world"));

        ImportRequest bs_req;
        bs_req.path = bs_csv.string();
        bs_req.target_name = "bs_escape_tbl";
        bs_req.mode = ImportMode::ManagedTable;
        auto bs_imp = ingest->import_data(bs_req);
        AURRY_EXPECT_TRUE(bs_imp.has_value());
        AURRY_EXPECT_EQ(bs_imp->row_count, 2);
        auto bs_q = engine->execute_sync("SELECT note, CAST(amt AS VARCHAR) FROM bs_escape_tbl ORDER BY id");
        AURRY_EXPECT_TRUE(bs_q.has_value());
        AURRY_EXPECT_EQ(bs_q->rows[0][0].text, std::string("hello \"quoted\", world"));
        AURRY_EXPECT_EQ(bs_q->rows[0][1].text, std::string("12.34"));

        // 跨越 512 KiB 边界的多行引号字段
        const fs::path ml_csv = dir / "multiline_over_512k.csv";
        std::string huge_note;
        huge_note.reserve(600 * 1024);
        for (int i = 0; i < 6000; ++i) {
            huge_note += "multiline_chunk_" + std::to_string(i) + "_0123456789abcdef0123456789abcdef"
                         "0123456789abcdef0123456789abcdef0123456789abcdef\n";
        }
        std::string ml_content = "id,note,amt\n1,\"" + huge_note + "\",100.50\n2,\"tail_row\",200.25\n";
        AURRY_EXPECT_TRUE(ml_content.size() > 512 * 1024);
        write_bytes(ml_csv, ml_content);

        auto ml_prev = ingest->preview_file(ml_csv.string());
        AURRY_EXPECT_TRUE(ml_prev.has_value());
        AURRY_EXPECT_EQ(ml_prev->columns.size(), 3u);
        AURRY_EXPECT_EQ(ml_prev->sample_rows.size(), 2u);
        AURRY_EXPECT_EQ(ml_prev->sample_rows[1][1].text, std::string("tail_row"));

        ImportRequest ml_req;
        ml_req.path = ml_csv.string();
        ml_req.target_name = "ml_512k_tbl";
        ml_req.mode = ImportMode::ManagedTable;
        auto ml_imp = ingest->import_data(ml_req);
        AURRY_EXPECT_TRUE(ml_imp.has_value());
        AURRY_EXPECT_EQ(ml_imp->row_count, 2);

        // 非标准分隔符 '^' + 注释行 '#'
        const fs::path caret_csv = dir / "caret_comment.csv";
        write_bytes(caret_csv,
                    "# generated header comment\n"
                    "code^label^amt\n"
                    "0001^alpha^10.25\n"
                    "# mid-file comment\n"
                    "0002^beta^20.75\n");

        CsvImportOptions caret_opts;
        caret_opts.comment_char = '#';
        auto c_prev = ingest->preview_file(caret_csv.string(), caret_opts);
        AURRY_EXPECT_TRUE(c_prev.has_value());
        AURRY_EXPECT_EQ(c_prev->detected_delimiter, '^');
        AURRY_EXPECT_EQ(c_prev->columns.size(), 3u);
        AURRY_EXPECT_EQ(c_prev->sample_rows.size(), 2u);

        ImportRequest c_req;
        c_req.path = caret_csv.string();
        c_req.target_name = "caret_comment_tbl";
        c_req.mode = ImportMode::ManagedTable;
        c_req.csv = caret_opts;
        auto c_imp = ingest->import_data(c_req);
        AURRY_EXPECT_TRUE(c_imp.has_value());
        AURRY_EXPECT_EQ(c_imp->row_count, 2);
        auto c_sum = engine->execute_sync(
            "SELECT CAST(SUM(amt) AS VARCHAR) FROM caret_comment_tbl");
        AURRY_EXPECT_TRUE(c_sum.has_value());
        AURRY_EXPECT_EQ(c_sum->rows[0][0].text, std::string("31.00"));
    }
}

} // namespace

int main() {
    ScopedTempDir tmp;
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    auto ingest = create_ingest_service(engine.get());
    auto compiler = create_pipeline_compiler();

    test_dirty_csv_encodings_and_precision(engine.get(), ingest.get(), tmp.path);
    test_offline_multisheet_xlsx_roundtrip(engine.get(), ingest.get(), tmp.path);
    test_sqlite_and_external_duckdb_readonly(engine.get(), ingest.get(), tmp.path);
    test_folder_batch_and_external_link_immutability(engine.get(), ingest.get(), tmp.path);
    test_aurrydb_save_close_reopen_roundtrip(compiler.get(), tmp.path);
    test_5m_scale_benchmark_and_offline_settings(compiler.get());
    test_duckdb_sniff_csv_rejects_and_dialects(engine.get(), ingest.get(), tmp.path);

    return aurry_test_summary("test_e2e_ingest_roundtrip");
}
