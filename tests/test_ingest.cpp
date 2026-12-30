#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "ingest/csv_sniffer.hpp"
#include "ingest/encoding_detector.hpp"
#include "ingest/export_service.hpp"
#include "ingest/ingest_factory.hpp"
#include "ingest/ingest_service.hpp"
#include "ingest/xlsx_reader.hpp"
#include "ingest/xlsx_writer.hpp"
#include "tests/test_harness.hpp"

#include <sqlite3.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct TempDirScope {
    fs::path dir;
    TempDirScope() {
        auto id = aurry::generate_id("aurry_test_ingest");
        dir = fs::temp_directory_path() / id;
        fs::create_directories(dir);
    }
    ~TempDirScope() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void write_bytes(const fs::path& p, std::string_view data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string read_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// ============================================================================
// 1. EncodingDetector 单元测试（UTF-8 / BOM / GB18030 / GBK / UTF-16LE / 256KB 跨块边界）
// ============================================================================
void test_encoding_detector(const fs::path& tmp) {
    using namespace aurry;

    // UTF-8 无 BOM 中文
    std::string utf8_sample = "编号,城市,金额\n000123,北京市朝阳区,1234.56\n000124,上海市浦东新区,9876.50\n";
    auto d_utf8 = EncodingDetector::detect_from_bytes(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(utf8_sample.data()),
                                 utf8_sample.size()));
    AURRY_EXPECT_EQ(static_cast<int>(d_utf8.encoding), static_cast<int>(FileEncoding::Utf8));
    AURRY_EXPECT_TRUE(d_utf8.valid_utf8);
    AURRY_EXPECT_TRUE(d_utf8.has_non_ascii);

    // UTF-8 BOM
    std::string utf8_bom = std::string("\xEF\xBB\xBF", 3) + utf8_sample;
    auto d_bom = EncodingDetector::detect_from_bytes(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(utf8_bom.data()),
                                 utf8_bom.size()));
    AURRY_EXPECT_EQ(static_cast<int>(d_bom.encoding), static_cast<int>(FileEncoding::Utf8Bom));
    AURRY_EXPECT_EQ(d_bom.bom_bytes, static_cast<size_t>(3));

    // GB18030 中文（含 4 字节扩展字符 / €）
    std::string utf8_gb_rich = "代码,地区名称,币种说明\n001,四川省成都市,金额€100\n002,广东省深圳市,测试汉字𠀀\n";
    auto gb_bytes_res = EncodingDetector::transcode_from_utf8(utf8_gb_rich, FileEncoding::Gb18030);
    AURRY_EXPECT_TRUE(gb_bytes_res.has_value());
    auto d_gb = EncodingDetector::detect_from_bytes(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(gb_bytes_res->data()),
                                 gb_bytes_res->size()));
    AURRY_EXPECT_EQ(static_cast<int>(d_gb.encoding), static_cast<int>(FileEncoding::Gb18030));
    AURRY_EXPECT_FALSE(d_gb.valid_utf8);

    // UTF-16LE 带 BOM
    auto u16le_res = EncodingDetector::transcode_from_utf8(utf8_sample, FileEncoding::Utf16Le, true);
    AURRY_EXPECT_TRUE(u16le_res.has_value());
    auto d_u16le = EncodingDetector::detect_from_bytes(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(u16le_res->data()),
                                 u16le_res->size()));
    AURRY_EXPECT_EQ(static_cast<int>(d_u16le.encoding), static_cast<int>(FileEncoding::Utf16Le));

    // UTF-16BE 带 BOM
    auto u16be_res = EncodingDetector::transcode_from_utf8(utf8_sample, FileEncoding::Utf16Be, true);
    AURRY_EXPECT_TRUE(u16be_res.has_value());
    auto d_u16be = EncodingDetector::detect_from_bytes(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(u16be_res->data()),
                                 u16be_res->size()));
    AURRY_EXPECT_EQ(static_cast<int>(d_u16be.encoding), static_cast<int>(FileEncoding::Utf16Be));

    // 关键压力测试：超过 256KB 分块边界（在 262143/262144 字节处刻意截断双字节中文）的流式 GB18030 转码
    std::string expected_big_utf8;
    expected_big_utf8.reserve(900000);
    // 单行奇数长度 ASCII + 中文，保证多次跨过 256KB 边界产生半个汉字
    const std::string line = "A,杭州市西湖区数据中心,110101199001011234,000123,88.50\n";
    while (expected_big_utf8.size() < 700000) {
        expected_big_utf8 += line;
    }
    auto big_gb_res = EncodingDetector::transcode_from_utf8(expected_big_utf8, FileEncoding::Gb18030);
    AURRY_EXPECT_TRUE(big_gb_res.has_value());
    AURRY_EXPECT_TRUE(big_gb_res->size() > EncodingDetector::kStreamChunkBytes * 2);

    fs::path big_gb_path = tmp / "big_gb18030.csv";
    fs::path big_utf8_out = tmp / "big_utf8_out.csv";
    write_bytes(big_gb_path, *big_gb_res);

    auto det_file = EncodingDetector::detect_from_file(big_gb_path.string());
    AURRY_EXPECT_TRUE(det_file.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(det_file->encoding), static_cast<int>(FileEncoding::Gb18030));

    int progress_calls = 0;
    auto tr_res = EncodingDetector::transcode_file_to_utf8(
        big_gb_path.string(), big_utf8_out.string(), FileEncoding::Auto,
        [&](double, std::string_view) {
            ++progress_calls;
            return true;
        });
    AURRY_EXPECT_TRUE(tr_res.has_value());
    AURRY_EXPECT_TRUE(progress_calls >= 2);
    AURRY_EXPECT_EQ(read_bytes(big_utf8_out), expected_big_utf8);
    // 验证源文件字节未发生任何变更
    AURRY_EXPECT_EQ(read_bytes(big_gb_path), *big_gb_res);

    // 同样验证 >512KB UTF-16LE 跨 256KB 分块流式转码无损（含 BOM 自动剥离）
    auto big_u16_res = EncodingDetector::transcode_from_utf8(expected_big_utf8, FileEncoding::Utf16Le, true);
    AURRY_EXPECT_TRUE(big_u16_res.has_value());
    AURRY_EXPECT_TRUE(big_u16_res->size() > EncodingDetector::kStreamChunkBytes * 2);
    fs::path big_u16_path = tmp / "big_utf16le.csv";
    fs::path big_u16_out = tmp / "big_utf16le_out.csv";
    write_bytes(big_u16_path, *big_u16_res);
    auto tr_u16 = EncodingDetector::transcode_file_to_utf8(
        big_u16_path.string(), big_u16_out.string(), FileEncoding::Auto);
    AURRY_EXPECT_TRUE(tr_u16.has_value());
    AURRY_EXPECT_EQ(read_bytes(big_u16_out), expected_big_utf8);
}

// ============================================================================
// 2. CsvSniffer 单元测试（RFC4180 多行引号、分隔符、跳过杂乱标题行、长编码/前导零保护）
// ============================================================================
void test_csv_sniffer() {
    using namespace aurry;

    // 含前导 3 行说明/空行、引号内逗号与换行、18 位编号、前导零编码
    const std::string messy_csv =
        "2025年度通用交易明细表\n"
        "导出时间：2025-12-31\n"
        "\n"
        "id_card,area_code,city,amount,qty,order_date,remark\n"
        "110101199001011234,000123,北京,12345.67,10,2025-03-14,\"含逗号,且含\n多行说明\"\n"
        "6222021234567890123,010234,上海,88.50,5,2025-03-15,\"引号\"\"转义\"\"正常\"\n";

    auto sniff = CsvSniffer::sniff_utf8(messy_csv);
    AURRY_EXPECT_EQ(sniff.delimiter, ',');
    AURRY_EXPECT_EQ(sniff.skip_rows, 3);
    AURRY_EXPECT_EQ(sniff.columns.size(), static_cast<size_t>(7));
    AURRY_EXPECT_EQ(sniff.sample_rows.size(), static_cast<size_t>(2));

    // 验证长编码与前导零强制保护为 VARCHAR + is_code_like = true
    AURRY_EXPECT_EQ(sniff.columns[0].name, std::string("id_card"));
    AURRY_EXPECT_EQ(sniff.columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_TRUE(sniff.columns[0].is_code_like);

    AURRY_EXPECT_EQ(sniff.columns[1].name, std::string("area_code"));
    AURRY_EXPECT_EQ(sniff.columns[1].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_TRUE(sniff.columns[1].is_code_like);

    // 验证正常数值、整数、日期仍准确推断
    AURRY_EXPECT_EQ(static_cast<int>(sniff.columns[3].category), static_cast<int>(LogicalCategory::Decimal));
    AURRY_EXPECT_EQ(static_cast<int>(sniff.columns[4].category), static_cast<int>(LogicalCategory::Integer));
    AURRY_EXPECT_EQ(static_cast<int>(sniff.columns[5].category), static_cast<int>(LogicalCategory::Date));

    // 验证 RFC 4180 多行字段与双引号转义解析无误
    AURRY_EXPECT_EQ(sniff.sample_rows[0][6].text, std::string("含逗号,且含\n多行说明"));
    AURRY_EXPECT_EQ(sniff.sample_rows[1][6].text, std::string("引号\"转义\"正常"));

    // 分隔符自动识别：分号与竖线
    auto semi = CsvSniffer::sniff_utf8("k;v;c\n1;2;3\n4;5;6\n");
    AURRY_EXPECT_EQ(semi.delimiter, ';');
    auto pipe = CsvSniffer::sniff_utf8("k|v|c\n1|2|3\n4|5|6\n");
    AURRY_EXPECT_EQ(pipe.delimiter, '|');
}

// ============================================================================
// 3. XlsxWriter -> XlsxReader 纯 C++26 多表往返测试（中文、长编码、日期、稀疏 NULL）
// ============================================================================
void test_xlsx_writer_reader_roundtrip(const fs::path& tmp) {
    using namespace aurry;

    fs::path xlsx_path = tmp / "multi_sheet.xlsx";
    {
        XlsxWriter writer(xlsx_path.string());

        std::vector<ColumnSchema> cols1 = {
            {"编码", "VARCHAR", LogicalCategory::Text, true, true},
            {"长账号", "VARCHAR", LogicalCategory::Text, true, true},
            {"地区", "VARCHAR", LogicalCategory::Text, true, false},
            {"金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
            {"日期", "DATE", LogicalCategory::Date, true, false},
            {"有效", "BOOLEAN", LogicalCategory::Boolean, true, false},
            {"备注", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("销售明细", cols1, true).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("000123"),
            CellValue::from_text("110101199001011234"),
            CellValue::from_text("华东<区>&\"测试\""),
            CellValue::from_text("12345.67"),
            CellValue::from_text("2025-03-14"),
            CellValue::from_text("true"),
            CellValue::from_text(" 首尾空格保留 "),
        }).has_value());
        // 第二行含稀疏 NULL（第 3 列、第 4 列、第 6 列为空）与 Lotus 1-2-3 历史日期边界 1900-02-28
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("010234"),
            CellValue::from_text("6222021234567890123"),
            CellValue::null_val(),
            CellValue::null_val(),
            CellValue::from_text("1900-02-28"),
            CellValue::null_val(),
            CellValue::from_text("单引号'正常"),
        }).has_value());
        AURRY_EXPECT_TRUE(writer.end_sheet().has_value());

        std::vector<ColumnSchema> cols2 = {
            {"区域码", "VARCHAR", LogicalCategory::Text, true, true},
            {"名称", "VARCHAR", LogicalCategory::Text, true, false},
            {"排序", "BIGINT", LogicalCategory::Integer, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("地区映射", cols2, true).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("001"),
            CellValue::from_text("华东"),
            CellValue::from_text("1"),
        }).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue::from_text("002"),
            CellValue::from_text("华南"),
            CellValue::from_text("2"),
        }).has_value());

        auto fin = writer.finish();
        AURRY_EXPECT_TRUE(fin.has_value());
        AURRY_EXPECT_EQ(*fin, static_cast<int64_t>(4));
    }

    auto reader_res = XlsxReader::open(xlsx_path.string());
    AURRY_EXPECT_TRUE(reader_res.has_value());
    auto& reader = *reader_res;
    AURRY_EXPECT_EQ(reader.sheets().size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(reader.sheets()[0].name, std::string("销售明细"));
    AURRY_EXPECT_EQ(reader.sheets()[1].name, std::string("地区映射"));

    // 预览工作表 1
    XlsxImportOptions opt1;
    opt1.sheet_name = "销售明细";
    auto p1 = reader.preview_sheet(opt1, 100);
    AURRY_EXPECT_TRUE(p1.has_value());
    AURRY_EXPECT_EQ(p1->columns.size(), static_cast<size_t>(7));
    AURRY_EXPECT_EQ(p1->sample_rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_TRUE(p1->columns[0].is_code_like);
    AURRY_EXPECT_TRUE(p1->columns[1].is_code_like);
    AURRY_EXPECT_EQ(p1->sample_rows[0][0].text, std::string("000123"));
    AURRY_EXPECT_EQ(p1->sample_rows[0][1].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(p1->sample_rows[0][2].text, std::string("华东<区>&\"测试\""));
    AURRY_EXPECT_EQ(p1->sample_rows[0][3].text, std::string("12345.67"));
    AURRY_EXPECT_EQ(p1->sample_rows[0][4].text, std::string("2025-03-14"));
    AURRY_EXPECT_EQ(p1->sample_rows[0][5].text, std::string("true"));
    AURRY_EXPECT_EQ(p1->sample_rows[0][6].text, std::string(" 首尾空格保留 "));
    // 验证稀疏 NULL 还原
    AURRY_EXPECT_TRUE(p1->sample_rows[1][2].is_null);
    AURRY_EXPECT_TRUE(p1->sample_rows[1][3].is_null);
    AURRY_EXPECT_EQ(p1->sample_rows[1][4].text, std::string("1900-02-28"));
    AURRY_EXPECT_TRUE(p1->sample_rows[1][5].is_null);
    AURRY_EXPECT_EQ(p1->sample_rows[1][6].text, std::string("单引号'正常"));

    // 预览工作表 2
    XlsxImportOptions opt2;
    opt2.sheet_name = "地区映射";
    auto p2 = reader.preview_sheet(opt2, 100);
    AURRY_EXPECT_TRUE(p2.has_value());
    AURRY_EXPECT_EQ(p2->sample_rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(p2->sample_rows[0][0].text, std::string("001"));
    AURRY_EXPECT_EQ(p2->sample_rows[1][1].text, std::string("华南"));
}

// ============================================================================
// 4. 构造含 sharedStrings + 1904 日期系统 + 稀疏坐标跳跃(A -> D) 的合成 .xlsx 验证解析健壮性
// ============================================================================
void test_xlsx_shared_strings_and_1904_dates(const fs::path& tmp) {
    using namespace aurry;

    // 手动构建一个最小无压缩(Store) ZIP，包含 sharedStrings.xml、date1904="1" 与稀疏列跳跃
    auto make_store_zip = [](const fs::path& out_path,
                             const std::vector<std::pair<std::string, std::string>>& files) {
        std::string zip;
        std::string cd;
        auto push_u16 = [](std::string& s, uint16_t v) {
            s.push_back(static_cast<char>(v & 0xFF));
            s.push_back(static_cast<char>((v >> 8) & 0xFF));
        };
        auto push_u32 = [](std::string& s, uint32_t v) {
            s.push_back(static_cast<char>(v & 0xFF));
            s.push_back(static_cast<char>((v >> 8) & 0xFF));
            s.push_back(static_cast<char>((v >> 16) & 0xFF));
            s.push_back(static_cast<char>((v >> 24) & 0xFF));
        };
        for (const auto& [name, content] : files) {
            uint32_t off = static_cast<uint32_t>(zip.size());
            uint32_t crc = static_cast<uint32_t>(
                crc32(0L, reinterpret_cast<const Bytef*>(content.data()),
                      static_cast<uInt>(content.size())));
            uint32_t sz = static_cast<uint32_t>(content.size());
            push_u32(zip, 0x04034b50u);
            push_u16(zip, 20);
            push_u16(zip, 0);
            push_u16(zip, 0); // Store
            push_u16(zip, 0);
            push_u16(zip, 0);
            push_u32(zip, crc);
            push_u32(zip, sz);
            push_u32(zip, sz);
            push_u16(zip, static_cast<uint16_t>(name.size()));
            push_u16(zip, 0);
            zip += name;
            zip += content;

            push_u32(cd, 0x02014b50u);
            push_u16(cd, 20);
            push_u16(cd, 20);
            push_u16(cd, 0);
            push_u16(cd, 0);
            push_u16(cd, 0);
            push_u16(cd, 0);
            push_u32(cd, crc);
            push_u32(cd, sz);
            push_u32(cd, sz);
            push_u16(cd, static_cast<uint16_t>(name.size()));
            push_u16(cd, 0);
            push_u16(cd, 0);
            push_u16(cd, 0);
            push_u16(cd, 0);
            push_u32(cd, 0);
            push_u32(cd, off);
            cd += name;
        }
        uint32_t cd_off = static_cast<uint32_t>(zip.size());
        zip += cd;
        push_u32(zip, 0x06054b50u);
        push_u16(zip, 0);
        push_u16(zip, 0);
        push_u16(zip, static_cast<uint16_t>(files.size()));
        push_u16(zip, static_cast<uint16_t>(files.size()));
        push_u32(zip, static_cast<uint32_t>(cd.size()));
        push_u32(zip, cd_off);
        push_u16(zip, 0);
        write_bytes(out_path, zip);
    };

    fs::path p = tmp / "shared_1904.xlsx";
    // 在 1904 日期系统中：24107 = 1970-01-01，24107 + 20161 = 44268 = 2025-03-14
    make_store_zip(p, {
        {"xl/workbook.xml",
         "<workbook><workbookPr date1904=\"1\"/><sheets>"
         "<sheet name=\"表一\" sheetId=\"1\" r:id=\"rId1\"/>"
         "</sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels",
         "<Relationships><Relationship Id=\"rId1\" Target=\"worksheets/sheet1.xml\"/></Relationships>"},
        {"xl/sharedStrings.xml",
         "<sst>"
         "<si><t>标题占位行</t></si>"
         "<si><t>编号</t></si>"
         "<si><t>城市</t></si>"
         "<si><t>日期</t></si>"
         "<si><t>尾列</t></si>"
         "<si><r><t>富文本</t></r><r><t>拼接</t></r></si>"
         "</sst>"},
        {"xl/styles.xml",
         "<styleSheet><cellXfs count=\"2\">"
         "<xf numFmtId=\"0\"/><xf numFmtId=\"14\"/>"
         "</cellXfs></styleSheet>"},
        {"xl/worksheets/sheet1.xml",
         "<worksheet><sheetData>"
         "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c></row>"
         "<row r=\"2\"><c r=\"A2\" t=\"s\"><v>1</v></c><c r=\"B2\" t=\"s\"><v>2</v></c>"
         "<c r=\"C2\" t=\"s\"><v>3</v></c><c r=\"D2\" t=\"s\"><v>4</v></c></row>"
         "<row r=\"3\"><c r=\"A3\" t=\"str\"><v>000888</v></c>"
         "<c r=\"C3\" s=\"1\"><v>44268</v></c>"
         "<c r=\"D3\" t=\"s\"><v>5</v></c></row>"
         "</sheetData></worksheet>"},
    });

    auto r = XlsxReader::open(p.string());
    AURRY_EXPECT_TRUE(r.has_value());
    XlsxImportOptions opts;
    opts.skip_rows = 1; // 跳过第 1 行标题占位
    opts.has_header = true;
    auto prev = r->preview_sheet(opts, 50);
    AURRY_EXPECT_TRUE(prev.has_value());
    AURRY_EXPECT_EQ(prev->columns.size(), static_cast<size_t>(4));
    AURRY_EXPECT_EQ(prev->columns[0].name, std::string("编号"));
    AURRY_EXPECT_EQ(prev->sample_rows.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(prev->sample_rows[0][0].text, std::string("000888"));
    AURRY_EXPECT_TRUE(prev->sample_rows[0][1].is_null); // B3 稀疏缺失 -> NULL
    AURRY_EXPECT_EQ(prev->sample_rows[0][2].text, std::string("2025-03-14")); // 1904 日期准确还原
    AURRY_EXPECT_EQ(prev->sample_rows[0][3].text, std::string("富文本拼接")); // 富文本 <r><t> 合并
}

// ============================================================================
// 5. 端到端全格式 IIngestService 测试（使用真实 DuckDB 2.0 引擎）
// ============================================================================
void test_full_ingest_and_export_with_real_engine(const fs::path& tmp) {
    using namespace aurry;

    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine != nullptr);
    auto open_res = engine->open_scratch();
    AURRY_EXPECT_TRUE(open_res.has_value());

    auto ingest = create_ingest_service(engine.get());
    AURRY_EXPECT_TRUE(ingest != nullptr);

    // ------------------------------------------------------------------------
    // 5.1 UTF-8 BOM CSV + 杂乱前导行 + 18 位长编码 & 前导零保护（Managed + ExternalView）
    // ------------------------------------------------------------------------
    fs::path utf8_bom_csv = tmp / "orders_utf8_bom.csv";
    {
        std::string content =
            std::string("\xEF\xBB\xBF", 3) +
            "通用订单导出表\n"
            "生成日期: 2025-06-01\n"
            "account_no,region_code,city,amount,order_date\n"
            "110101199001011234,000123,北京,1500.25,2025-05-01\n"
            "6222021234567890123,010234,上海,2800.75,2025-05-02\n"
            "11010119900101999X,000999,深圳,320.00,2025-05-03\n";
        write_bytes(utf8_bom_csv, content);
    }

    auto prev_bom = ingest->preview_file(utf8_bom_csv.string());
    AURRY_EXPECT_TRUE(prev_bom.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_bom->detected_encoding), static_cast<int>(FileEncoding::Utf8Bom));
    AURRY_EXPECT_EQ(prev_bom->suggested_skip_rows, 2);
    AURRY_EXPECT_TRUE(prev_bom->supports_external_view);
    AURRY_EXPECT_EQ(prev_bom->protected_id_columns.size(), static_cast<size_t>(2));

    // 托管入库
    ImportRequest req_csv;
    req_csv.path = utf8_bom_csv.string();
    req_csv.target_name = "t_orders_bom";
    req_csv.mode = ImportMode::ManagedTable;
    auto imp_csv = ingest->import_data(req_csv);
    AURRY_EXPECT_TRUE(imp_csv.has_value());
    AURRY_EXPECT_EQ(imp_csv->row_count, static_cast<int64_t>(3));
    AURRY_EXPECT_EQ(imp_csv->column_count, 5);

    auto q_csv = engine->execute_sync(
        "SELECT account_no, region_code, city, amount FROM \"t_orders_bom\" ORDER BY region_code");
    AURRY_EXPECT_TRUE(q_csv.has_value());
    AURRY_EXPECT_EQ(q_csv->rows.size(), static_cast<size_t>(3));
    AURRY_EXPECT_EQ(q_csv->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_csv->columns[1].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_csv->rows[0][0].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(q_csv->rows[0][1].text, std::string("000123"));
    AURRY_EXPECT_EQ(q_csv->rows[0][2].text, std::string("北京"));

    // 外部零拷贝链接视图（验证 types={'...':'VARCHAR'} 同样生效）
    ImportRequest req_view = req_csv;
    req_view.target_name = "v_orders_bom";
    req_view.mode = ImportMode::ExternalView;
    auto imp_view = ingest->import_data(req_view);
    AURRY_EXPECT_TRUE(imp_view.has_value());
    auto q_view = engine->execute_sync("SELECT account_no, region_code FROM \"v_orders_bom\" WHERE region_code = '010234'");
    AURRY_EXPECT_TRUE(q_view.has_value());
    AURRY_EXPECT_EQ(q_view->rows.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(q_view->rows[0][0].text, std::string("6222021234567890123"));

    // ------------------------------------------------------------------------
    // 5.2 GB18030/GBK 中文 CSV 预览与托管流式转码入库
    // ------------------------------------------------------------------------
    fs::path gbk_csv = tmp / "records_gbk.csv";
    {
        std::string utf8_src =
            "编码,省份,城市,数值\n"
            "000301,江苏省,南京市,420.5\n"
            "000302,浙江省,杭州市,915.0\n";
        auto gb_data = EncodingDetector::transcode_from_utf8(utf8_src, FileEncoding::Gb18030);
        AURRY_EXPECT_TRUE(gb_data.has_value());
        write_bytes(gbk_csv, *gb_data);
    }

    auto prev_gbk = ingest->preview_file(gbk_csv.string());
    AURRY_EXPECT_TRUE(prev_gbk.has_value());
    AURRY_EXPECT_FALSE(prev_gbk->supports_external_view);
    AURRY_EXPECT_EQ(prev_gbk->columns[0].name, std::string("编码"));
    AURRY_EXPECT_EQ(prev_gbk->sample_rows[0][2].text, std::string("南京市"));

    // 非 UTF-8 拒绝 ExternalView
    ImportRequest req_gbk_view;
    req_gbk_view.path = gbk_csv.string();
    req_gbk_view.target_name = "v_gbk_should_fail";
    req_gbk_view.mode = ImportMode::ExternalView;
    auto bad_gbk_view = ingest->import_data(req_gbk_view);
    AURRY_EXPECT_FALSE(bad_gbk_view.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(bad_gbk_view.error().code),
                    static_cast<int>(ErrorCode::InvalidArgument));

    // 托管流式入库
    ImportRequest req_gbk;
    req_gbk.path = gbk_csv.string();
    req_gbk.target_name = "t_records_gbk";
    req_gbk.mode = ImportMode::ManagedTable;
    auto imp_gbk = ingest->import_data(req_gbk);
    AURRY_EXPECT_TRUE(imp_gbk.has_value());
    AURRY_EXPECT_EQ(imp_gbk->row_count, static_cast<int64_t>(2));

    auto q_gbk = engine->execute_sync("SELECT \"编码\", \"城市\" FROM \"t_records_gbk\" ORDER BY \"编码\"");
    AURRY_EXPECT_TRUE(q_gbk.has_value());
    AURRY_EXPECT_EQ(q_gbk->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_gbk->rows[0][0].text, std::string("000301"));
    AURRY_EXPECT_EQ(q_gbk->rows[0][1].text, std::string("南京市"));
    AURRY_EXPECT_EQ(q_gbk->rows[1][1].text, std::string("杭州市"));

    // ------------------------------------------------------------------------
    // 5.3 UTF-16LE TSV 预览与托管导入
    // ------------------------------------------------------------------------
    fs::path u16_tsv = tmp / "items_utf16le.tsv";
    {
        std::string utf8_tsv =
            "sku\t名称\t库存\n"
            "009001\t无线键盘\t35\n"
            "009002\t高刷显示器\t12\n";
        auto u16 = EncodingDetector::transcode_from_utf8(utf8_tsv, FileEncoding::Utf16Le, true);
        AURRY_EXPECT_TRUE(u16.has_value());
        write_bytes(u16_tsv, *u16);
    }

    auto prev_tsv = ingest->preview_file(u16_tsv.string());
    AURRY_EXPECT_TRUE(prev_tsv.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_tsv->detected_encoding), static_cast<int>(FileEncoding::Utf16Le));
    AURRY_EXPECT_EQ(prev_tsv->detected_delimiter, '\t');

    ImportRequest req_tsv;
    req_tsv.path = u16_tsv.string();
    req_tsv.target_name = "t_items_u16";
    req_tsv.mode = ImportMode::ManagedTable;
    auto imp_tsv = ingest->import_data(req_tsv);
    AURRY_EXPECT_TRUE(imp_tsv.has_value());
    AURRY_EXPECT_EQ(imp_tsv->row_count, static_cast<int64_t>(2));

    auto q_tsv = engine->execute_sync("SELECT sku, \"名称\", \"库存\" FROM \"t_items_u16\" ORDER BY sku");
    AURRY_EXPECT_TRUE(q_tsv.has_value());
    AURRY_EXPECT_EQ(q_tsv->rows[0][0].text, std::string("009001"));
    AURRY_EXPECT_EQ(q_tsv->rows[0][1].text, std::string("无线键盘"));
    AURRY_EXPECT_EQ(q_tsv->rows[1][2].text, std::string("12"));

    // ------------------------------------------------------------------------
    // 5.4 多工作表 .xlsx 通过 IIngestService + IRowAppender 导入 DuckDB
    // ------------------------------------------------------------------------
    fs::path xlsx_in = tmp / "multi_sheet.xlsx"; // 已在测试 3 中生成
    auto prev_xlsx = ingest->preview_file(xlsx_in.string());
    AURRY_EXPECT_TRUE(prev_xlsx.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_xlsx->detected_format), static_cast<int>(SourceFormat::Xlsx));
    AURRY_EXPECT_EQ(prev_xlsx->xlsx_sheets.size(), static_cast<size_t>(2));

    ImportRequest req_xlsx;
    req_xlsx.path = xlsx_in.string();
    req_xlsx.target_name = "t_xlsx_sales";
    req_xlsx.mode = ImportMode::ManagedTable;
    req_xlsx.xlsx.sheet_name = "销售明细";
    auto imp_xlsx = ingest->import_data(req_xlsx);
    AURRY_EXPECT_TRUE(imp_xlsx.has_value());
    AURRY_EXPECT_EQ(imp_xlsx->row_count, static_cast<int64_t>(2));
    AURRY_EXPECT_EQ(imp_xlsx->column_count, 7);

    auto q_xlsx = engine->execute_sync(
        "SELECT \"编码\", \"长账号\", \"地区\", \"金额\", \"日期\", \"有效\" "
        "FROM \"t_xlsx_sales\" ORDER BY \"编码\"");
    AURRY_EXPECT_TRUE(q_xlsx.has_value());
    AURRY_EXPECT_EQ(q_xlsx->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_xlsx->rows[0][0].text, std::string("000123"));
    AURRY_EXPECT_EQ(q_xlsx->rows[0][1].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(q_xlsx->rows[0][2].text, std::string("华东<区>&\"测试\""));
    AURRY_EXPECT_EQ(q_xlsx->rows[0][3].text, std::string("12345.67"));
    AURRY_EXPECT_EQ(q_xlsx->rows[0][4].text, std::string("2025-03-14"));
    AURRY_EXPECT_TRUE(q_xlsx->rows[1][2].is_null);
    AURRY_EXPECT_TRUE(q_xlsx->rows[1][3].is_null);
    AURRY_EXPECT_EQ(q_xlsx->rows[1][4].text, std::string("1900-02-28"));

    // ------------------------------------------------------------------------
    // 5.5 真实 SQLite 数据库（100% 离线 SQLite3::SQLite3）预览与流式入库
    // ------------------------------------------------------------------------
    fs::path sqlite_path = tmp / "source_data.sqlite";
    {
        sqlite3* db = nullptr;
        AURRY_EXPECT_EQ(sqlite3_open(sqlite_path.string().c_str(), &db), SQLITE_OK);
        const char* ddl =
            "CREATE TABLE accounts (acc_id TEXT, code TEXT, owner TEXT, balance REAL, cnt INTEGER);"
            "INSERT INTO accounts VALUES ('110101199001011234', '000456', '张三', 1024.5, 3);"
            "INSERT INTO accounts VALUES ('6222021234567890123', '000789', NULL, 2048.25, 7);"
            "CREATE TABLE regions (rid INTEGER, rname TEXT);"
            "INSERT INTO regions VALUES (1, '华北'), (2, '西南');";
        char* err = nullptr;
        AURRY_EXPECT_EQ(sqlite3_exec(db, ddl, nullptr, nullptr, &err), SQLITE_OK);
        if (err) sqlite3_free(err);
        sqlite3_close(db);
    }
    const std::string sqlite_bytes_before = read_bytes(sqlite_path);

    auto prev_sql = ingest->preview_file(sqlite_path.string());
    AURRY_EXPECT_TRUE(prev_sql.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_sql->detected_format), static_cast<int>(SourceFormat::Sqlite));
    AURRY_EXPECT_EQ(prev_sql->sub_tables.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(prev_sql->sub_tables[0], std::string("accounts"));
    AURRY_EXPECT_EQ(prev_sql->sub_tables[1], std::string("regions"));

    ImportRequest req_sql;
    req_sql.path = sqlite_path.string();
    req_sql.target_name = "t_sqlite_accounts";
    req_sql.sub_table_name = "accounts";
    req_sql.mode = ImportMode::ManagedTable;
    auto imp_sql = ingest->import_data(req_sql);
    AURRY_EXPECT_TRUE(imp_sql.has_value());
    AURRY_EXPECT_EQ(imp_sql->row_count, static_cast<int64_t>(2));

    auto q_sql = engine->execute_sync(
        "SELECT acc_id, code, owner, balance, cnt FROM \"t_sqlite_accounts\" ORDER BY code");
    AURRY_EXPECT_TRUE(q_sql.has_value());
    AURRY_EXPECT_EQ(q_sql->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_sql->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_sql->columns[1].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_sql->rows[0][0].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(q_sql->rows[0][1].text, std::string("000456"));
    AURRY_EXPECT_EQ(q_sql->rows[0][2].text, std::string("张三"));
    AURRY_EXPECT_TRUE(q_sql->rows[1][2].is_null);
    // 验证 SQLite 源文件严格只读未变更
    AURRY_EXPECT_EQ(read_bytes(sqlite_path), sqlite_bytes_before);

    // ------------------------------------------------------------------------
    // 5.6 外部 DuckDB 文件只读 ATTACH 预览与导入
    // ------------------------------------------------------------------------
    fs::path ext_ddb_path = tmp / "external_source.duckdb";
    {
        auto ext_engine = create_duckdb_engine();
        AURRY_EXPECT_TRUE(ext_engine->open_scratch().has_value());
        AURRY_EXPECT_TRUE(ext_engine->execute_ddl(
            "CREATE TABLE ext_products AS SELECT 1 AS pid, '精密传感器' AS pname, 199.90 AS price "
            "UNION ALL SELECT 2, '工业网关', 899.00").has_value());
        AURRY_EXPECT_TRUE(ext_engine->save_as(ext_ddb_path.string()).has_value());
        AURRY_EXPECT_TRUE(ext_engine->checkpoint().has_value());
    }

    auto prev_ddb = ingest->preview_file(ext_ddb_path.string());
    AURRY_EXPECT_TRUE(prev_ddb.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_ddb->detected_format), static_cast<int>(SourceFormat::DuckDb));
    AURRY_EXPECT_EQ(prev_ddb->sub_tables.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(prev_ddb->sub_tables[0], std::string("ext_products"));

    ImportRequest req_ddb;
    req_ddb.path = ext_ddb_path.string();
    req_ddb.target_name = "t_from_ext_ddb";
    req_ddb.sub_table_name = "ext_products";
    req_ddb.mode = ImportMode::ManagedTable;
    auto imp_ddb = ingest->import_data(req_ddb);
    AURRY_EXPECT_TRUE(imp_ddb.has_value());
    AURRY_EXPECT_EQ(imp_ddb->row_count, static_cast<int64_t>(2));

    auto q_ddb = engine->execute_sync("SELECT pname FROM \"t_from_ext_ddb\" ORDER BY pid");
    AURRY_EXPECT_TRUE(q_ddb.has_value());
    AURRY_EXPECT_EQ(q_ddb->rows[0][0].text, std::string("精密传感器"));

    // ------------------------------------------------------------------------
    // 5.7 导出全格式测试（CSV UTF-8-BOM / CSV UTF-8 / CSV GB18030 / XLSX / Parquet / JSON / NDJSON / SQL）
    // ------------------------------------------------------------------------
    const std::string exp_sql = "SELECT * FROM \"t_orders_bom\" ORDER BY region_code;";

    // (a) CSV UTF-8-BOM 导出
    fs::path out_csv_bom = tmp / "export_utf8_bom.csv";
    ExportRequest er_bom{exp_sql, out_csv_bom.string(), ExportFormat::CsvUtf8Bom, "", "", true};
    auto r_bom = ingest->export_data(er_bom);
    AURRY_EXPECT_TRUE(r_bom.has_value());
    AURRY_EXPECT_EQ(r_bom->rows_exported, static_cast<int64_t>(3));
    std::string bom_bytes = read_bytes(out_csv_bom);
    AURRY_EXPECT_TRUE(bom_bytes.size() >= 3 &&
                      static_cast<uint8_t>(bom_bytes[0]) == 0xEF &&
                      static_cast<uint8_t>(bom_bytes[1]) == 0xBB &&
                      static_cast<uint8_t>(bom_bytes[2]) == 0xBF);
    AURRY_EXPECT_TRUE(bom_bytes.find("110101199001011234") != std::string::npos);
    AURRY_EXPECT_TRUE(bom_bytes.find("000123") != std::string::npos);
    AURRY_EXPECT_TRUE(bom_bytes.find("北京") != std::string::npos);

    // (b) CSV 纯 UTF-8（无 BOM）导出
    fs::path out_csv_utf8 = tmp / "export_utf8.csv";
    ExportService exp_svc(engine.get());
    auto r_u8 = exp_svc.export_csv_with_encoding(exp_sql, out_csv_utf8.string(), FileEncoding::Utf8);
    AURRY_EXPECT_TRUE(r_u8.has_value());
    AURRY_EXPECT_EQ(r_u8->rows_exported, static_cast<int64_t>(3));
    std::string u8_bytes = read_bytes(out_csv_utf8);
    AURRY_EXPECT_FALSE(u8_bytes.size() >= 3 && static_cast<uint8_t>(u8_bytes[0]) == 0xEF);

    // (c) CSV GB18030/GBK 导出并往返验证
    fs::path out_csv_gbk = tmp / "export_gbk.csv";
    ExportRequest er_gbk{exp_sql, out_csv_gbk.string(), ExportFormat::CsvGbk, "", "", true};
    auto r_gbk = ingest->export_data(er_gbk);
    AURRY_EXPECT_TRUE(r_gbk.has_value());
    AURRY_EXPECT_EQ(r_gbk->rows_exported, static_cast<int64_t>(3));
    auto det_exp_gbk = EncodingDetector::detect_from_file(out_csv_gbk.string());
    AURRY_EXPECT_TRUE(det_exp_gbk.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(det_exp_gbk->encoding), static_cast<int>(FileEncoding::Gb18030));
    auto gbk_prev_back = ingest->preview_file(out_csv_gbk.string());
    AURRY_EXPECT_TRUE(gbk_prev_back.has_value());
    AURRY_EXPECT_EQ(gbk_prev_back->sample_rows[0][2].text, std::string("北京"));

    // (d) XLSX 导出并往返读取验证长编码保真
    fs::path out_xlsx = tmp / "export_result.xlsx";
    ExportRequest er_xlsx{exp_sql, out_xlsx.string(), ExportFormat::Xlsx, "订单结果", "", true};
    auto r_xlsx = ingest->export_data(er_xlsx);
    AURRY_EXPECT_TRUE(r_xlsx.has_value());
    AURRY_EXPECT_EQ(r_xlsx->rows_exported, static_cast<int64_t>(3));
    auto r_xlsx_back = XlsxReader::open(out_xlsx.string());
    AURRY_EXPECT_TRUE(r_xlsx_back.has_value());
    AURRY_EXPECT_EQ(r_xlsx_back->sheets()[0].name, std::string("订单结果"));
    auto p_xlsx_back = r_xlsx_back->preview_sheet();
    AURRY_EXPECT_TRUE(p_xlsx_back.has_value());
    AURRY_EXPECT_EQ(p_xlsx_back->sample_rows.size(), static_cast<size_t>(3));
    AURRY_EXPECT_EQ(p_xlsx_back->sample_rows[0][0].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(p_xlsx_back->sample_rows[0][1].text, std::string("000123"));
    AURRY_EXPECT_EQ(p_xlsx_back->sample_rows[0][2].text, std::string("北京"));

    // (e) Parquet (ZSTD) 导出与往返导入（ExternalView + ManagedTable）
    fs::path out_pq = tmp / "export_result.parquet";
    ExportRequest er_pq{exp_sql, out_pq.string(), ExportFormat::Parquet, "", "", true};
    auto r_pq = ingest->export_data(er_pq);
    AURRY_EXPECT_TRUE(r_pq.has_value());
    AURRY_EXPECT_EQ(r_pq->rows_exported, static_cast<int64_t>(3));
    std::string pq_head = read_bytes(out_pq).substr(0, 4);
    AURRY_EXPECT_EQ(pq_head, std::string("PAR1"));

    auto prev_pq = ingest->preview_file(out_pq.string());
    AURRY_EXPECT_TRUE(prev_pq.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_pq->detected_format), static_cast<int>(SourceFormat::Parquet));
    AURRY_EXPECT_TRUE(prev_pq->supports_external_view);
    AURRY_EXPECT_EQ(prev_pq->sample_rows.size(), static_cast<size_t>(3));

    ImportRequest req_pq_view;
    req_pq_view.path = out_pq.string();
    req_pq_view.target_name = "v_pq_roundtrip";
    req_pq_view.mode = ImportMode::ExternalView;
    auto imp_pq = ingest->import_data(req_pq_view);
    AURRY_EXPECT_TRUE(imp_pq.has_value());
    AURRY_EXPECT_EQ(imp_pq->row_count, static_cast<int64_t>(3));

    // (f) JSON & NDJSON 导出与往返导入
    fs::path out_json = tmp / "export_result.json";
    ExportRequest er_json{exp_sql, out_json.string(), ExportFormat::Json, "", "", true};
    auto r_json = ingest->export_data(er_json);
    AURRY_EXPECT_TRUE(r_json.has_value());
    AURRY_EXPECT_EQ(r_json->rows_exported, static_cast<int64_t>(3));
    auto prev_json = ingest->preview_file(out_json.string());
    AURRY_EXPECT_TRUE(prev_json.has_value());
    AURRY_EXPECT_EQ(prev_json->sample_rows.size(), static_cast<size_t>(3));

    fs::path out_ndjson = tmp / "export_result.ndjson";
    ExportRequest er_ndjson{exp_sql, out_ndjson.string(), ExportFormat::Ndjson, "", "", true};
    auto r_ndjson = ingest->export_data(er_ndjson);
    AURRY_EXPECT_TRUE(r_ndjson.has_value());
    AURRY_EXPECT_EQ(r_ndjson->rows_exported, static_cast<int64_t>(3));
    ImportRequest req_ndjson;
    req_ndjson.path = out_ndjson.string();
    req_ndjson.target_name = "t_ndjson_roundtrip";
    req_ndjson.mode = ImportMode::ManagedTable;
    auto imp_ndjson = ingest->import_data(req_ndjson);
    AURRY_EXPECT_TRUE(imp_ndjson.has_value());
    AURRY_EXPECT_EQ(imp_ndjson->row_count, static_cast<int64_t>(3));

    // (g) SQL 脚本导出
    fs::path out_sql_path = tmp / "reproducible_query.sql";
    auto r_sql = ingest->export_sql_script(out_sql_path.string(), "月度区域汇总", exp_sql);
    AURRY_EXPECT_TRUE(r_sql.has_value());
    std::string sql_content = read_bytes(out_sql_path);
    AURRY_EXPECT_TRUE(sql_content.find("Aurry") != std::string::npos);
    AURRY_EXPECT_TRUE(sql_content.find("月度区域汇总") != std::string::npos);
    AURRY_EXPECT_TRUE(sql_content.find("SELECT * FROM \"t_orders_bom\"") != std::string::npos);
    AURRY_EXPECT_TRUE(sql_content.find(";;") == std::string::npos);

    // ------------------------------------------------------------------------
    // 5.8 文件夹多文件批量合并（混合 UTF-8 + GB18030 + 异构列 UNION ALL BY NAME + _source_file）
    // ------------------------------------------------------------------------
    fs::path batch_dir = tmp / "batch_csvs";
    fs::create_directories(batch_dir);
    write_bytes(batch_dir / "01_jan.csv", "code,city,val\n0001,北京,100\n0002,上海,200\n");
    {
        auto gb = EncodingDetector::transcode_from_utf8("code,city,val\n0003,广州,300\n",
                                                        FileEncoding::Gb18030);
        AURRY_EXPECT_TRUE(gb.has_value());
        write_bytes(batch_dir / "02_feb.csv", *gb);
    }
    // 第 3 个文件多出一列 note 且列序不同，验证 UNION ALL BY NAME
    write_bytes(batch_dir / "03_mar.csv", "city,code,val,note\n深圳,0004,400,季度末\n");
    // 隐藏文件与不匹配后缀应被忽略
    write_bytes(batch_dir / ".hidden.csv", "a,b\n1,2\n");
    write_bytes(batch_dir / "readme.md", "ignored\n");

    FolderImportOptions fopts;
    fopts.glob_pattern = "*.csv";
    fopts.add_source_file_column = true;
    fopts.union_by_name = true;

    auto fprev = ingest->preview_folder(batch_dir.string(), fopts);
    AURRY_EXPECT_TRUE(fprev.has_value());
    AURRY_EXPECT_EQ(fprev->matched_files.size(), static_cast<size_t>(3));
    bool has_src_col = false;
    bool has_note_col = false;
    for (const auto& c : fprev->unified_columns) {
        if (c.name == "_source_file") has_src_col = true;
        if (c.name == "note") has_note_col = true;
    }
    AURRY_EXPECT_TRUE(has_src_col);
    AURRY_EXPECT_TRUE(has_note_col);

    ImportRequest req_folder;
    req_folder.path = batch_dir.string();
    req_folder.target_name = "t_batch_merged";
    req_folder.format = SourceFormat::FolderBatch;
    req_folder.mode = ImportMode::ManagedTable;
    req_folder.folder = fopts;
    auto imp_folder = ingest->import_data(req_folder);
    AURRY_EXPECT_TRUE(imp_folder.has_value());
    AURRY_EXPECT_EQ(imp_folder->row_count, static_cast<int64_t>(4));

    auto q_batch = engine->execute_sync(
        "SELECT code, city, val, note, \"_source_file\" FROM \"t_batch_merged\" ORDER BY code");
    AURRY_EXPECT_TRUE(q_batch.has_value());
    AURRY_EXPECT_EQ(q_batch->rows.size(), static_cast<size_t>(4));
    AURRY_EXPECT_EQ(q_batch->rows[0][0].text, std::string("0001"));
    AURRY_EXPECT_EQ(q_batch->rows[0][4].text, std::string("01_jan.csv"));
    AURRY_EXPECT_TRUE(q_batch->rows[0][3].is_null);
    AURRY_EXPECT_EQ(q_batch->rows[2][1].text, std::string("广州"));
    AURRY_EXPECT_EQ(q_batch->rows[2][4].text, std::string("02_feb.csv"));
    AURRY_EXPECT_EQ(q_batch->rows[3][3].text, std::string("季度末"));
    AURRY_EXPECT_EQ(q_batch->rows[3][4].text, std::string("03_mar.csv"));

    // ------------------------------------------------------------------------
    // 5.8b 文件夹多 .xlsx 批量合并（UNION ALL BY NAME + _source_file）
    // ------------------------------------------------------------------------
    fs::path batch_xlsx_dir = tmp / "batch_xlsx";
    fs::create_directories(batch_xlsx_dir);
    {
        XlsxWriter w1((batch_xlsx_dir / "q1.xlsx").string());
        std::vector<ColumnSchema> c1 = {
            {"编号", "VARCHAR", LogicalCategory::Text, true, true},
            {"数量", "BIGINT", LogicalCategory::Integer, true, false},
        };
        AURRY_EXPECT_TRUE(w1.begin_sheet("数据", c1).has_value());
        AURRY_EXPECT_TRUE(w1.write_row({CellValue::from_text("00010"), CellValue::from_text("12")}).has_value());
        AURRY_EXPECT_TRUE(w1.finish().has_value());

        XlsxWriter w2((batch_xlsx_dir / "q2.xlsx").string());
        std::vector<ColumnSchema> c2 = {
            {"编号", "VARCHAR", LogicalCategory::Text, true, true},
            {"数量", "BIGINT", LogicalCategory::Integer, true, false},
            {"标签", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(w2.begin_sheet("数据", c2).has_value());
        AURRY_EXPECT_TRUE(w2.write_row({CellValue::from_text("00020"), CellValue::from_text("25"),
                                        CellValue::from_text("新增列")}).has_value());
        AURRY_EXPECT_TRUE(w2.finish().has_value());
    }
    ImportRequest req_xlsx_folder;
    req_xlsx_folder.path = batch_xlsx_dir.string();
    req_xlsx_folder.target_name = "t_batch_xlsx";
    req_xlsx_folder.format = SourceFormat::FolderBatch;
    req_xlsx_folder.mode = ImportMode::ManagedTable;
    req_xlsx_folder.folder.glob_pattern = "*.xlsx";
    req_xlsx_folder.folder.add_source_file_column = true;
    req_xlsx_folder.folder.union_by_name = true;
    auto imp_xf = ingest->import_data(req_xlsx_folder);
    AURRY_EXPECT_TRUE(imp_xf.has_value());
    AURRY_EXPECT_EQ(imp_xf->row_count, static_cast<int64_t>(2));
    auto q_xf = engine->execute_sync(
        "SELECT \"编号\", \"数量\", \"标签\", \"_source_file\" FROM \"t_batch_xlsx\" ORDER BY \"编号\"");
    AURRY_EXPECT_TRUE(q_xf.has_value());
    AURRY_EXPECT_EQ(q_xf->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_xf->rows[0][0].text, std::string("00010"));
    AURRY_EXPECT_TRUE(q_xf->rows[0][2].is_null);
    AURRY_EXPECT_EQ(q_xf->rows[0][3].text, std::string("q1.xlsx"));
    AURRY_EXPECT_EQ(q_xf->rows[1][2].text, std::string("新增列"));
    AURRY_EXPECT_EQ(q_xf->rows[1][3].text, std::string("q2.xlsx"));

    // ------------------------------------------------------------------------
    // 5.9 冲突保护（replace_if_exists = false）与进度取消测试
    // ------------------------------------------------------------------------
    ImportRequest req_dup = req_csv;
    req_dup.replace_if_exists = false;
    auto dup_res = ingest->import_data(req_dup);
    AURRY_EXPECT_FALSE(dup_res.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(dup_res.error().code),
                    static_cast<int>(ErrorCode::AlreadyExists));

    ImportRequest req_cancel = req_csv;
    req_cancel.target_name = "t_should_cancel";
    auto cancel_res = ingest->import_data(req_cancel, [](double, std::string_view) { return false; });
    AURRY_EXPECT_FALSE(cancel_res.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(cancel_res.error().code),
                    static_cast<int>(ErrorCode::Cancelled));

    // ------------------------------------------------------------------------
    // 5.10 零行结果集全格式导出健壮性验证
    // ------------------------------------------------------------------------
    const std::string empty_sql = "SELECT * FROM \"t_orders_bom\" WHERE 1 = 0";
    auto e_bom = ingest->export_data(
        ExportRequest{empty_sql, (tmp / "empty_bom.csv").string(), ExportFormat::CsvUtf8Bom, "", "", true});
    AURRY_EXPECT_TRUE(e_bom.has_value());
    AURRY_EXPECT_EQ(e_bom->rows_exported, static_cast<int64_t>(0));

    auto e_gbk = ingest->export_data(
        ExportRequest{empty_sql, (tmp / "empty_gbk.csv").string(), ExportFormat::CsvGbk, "", "", true});
    AURRY_EXPECT_TRUE(e_gbk.has_value());
    AURRY_EXPECT_EQ(e_gbk->rows_exported, static_cast<int64_t>(0));

    auto e_xlsx = ingest->export_data(
        ExportRequest{empty_sql, (tmp / "empty.xlsx").string(), ExportFormat::Xlsx, "空表", "", true});
    AURRY_EXPECT_TRUE(e_xlsx.has_value());
    AURRY_EXPECT_EQ(e_xlsx->rows_exported, static_cast<int64_t>(0));
    auto r_empty_xlsx = XlsxReader::open((tmp / "empty.xlsx").string());
    AURRY_EXPECT_TRUE(r_empty_xlsx.has_value());
    auto p_empty_xlsx = r_empty_xlsx->preview_sheet();
    AURRY_EXPECT_TRUE(p_empty_xlsx.has_value());
    AURRY_EXPECT_EQ(p_empty_xlsx->columns.size(), static_cast<size_t>(5));
    AURRY_EXPECT_EQ(p_empty_xlsx->sample_rows.size(), static_cast<size_t>(0));

    auto e_pq = ingest->export_data(
        ExportRequest{empty_sql, (tmp / "empty.parquet").string(), ExportFormat::Parquet, "", "", true});
    AURRY_EXPECT_TRUE(e_pq.has_value());
    AURRY_EXPECT_EQ(e_pq->rows_exported, static_cast<int64_t>(0));

    auto e_json = ingest->export_data(
        ExportRequest{empty_sql, (tmp / "empty.json").string(), ExportFormat::Json, "", "", true});
    AURRY_EXPECT_TRUE(e_json.has_value());
    AURRY_EXPECT_EQ(e_json->rows_exported, static_cast<int64_t>(0));

    auto e_ndjson = ingest->export_data(
        ExportRequest{empty_sql, (tmp / "empty.ndjson").string(), ExportFormat::Ndjson, "", "", true});
    AURRY_EXPECT_TRUE(e_ndjson.has_value());
    AURRY_EXPECT_EQ(e_ndjson->rows_exported, static_cast<int64_t>(0));

    // ------------------------------------------------------------------------
    // 5.11 多工作表 .xlsx 合并（UnionAll + _source_sheet / 无 _source_sheet / selected_sheets）
    //      与分别导入（SeparateTables + created_relations + 取消回滚）
    // ------------------------------------------------------------------------
    fs::path multi_months_xlsx = tmp / "multi_months.xlsx";
    {
        XlsxWriter w(multi_months_xlsx.string());
        std::vector<ColumnSchema> c_cover = {
            {"说明", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(w.begin_sheet("封面", c_cover).has_value());
        AURRY_EXPECT_TRUE(w.write_row({CellValue::from_text("年度汇总封面")}).has_value());
        AURRY_EXPECT_TRUE(w.end_sheet().has_value());

        std::vector<ColumnSchema> c_m1 = {
            {"编码", "VARCHAR", LogicalCategory::Text, true, true},
            {"城市", "VARCHAR", LogicalCategory::Text, true, false},
            {"金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        };
        AURRY_EXPECT_TRUE(w.begin_sheet("1月", c_m1).has_value());
        AURRY_EXPECT_TRUE(w.write_row({CellValue::from_text("000101"),
                                       CellValue::from_text("北京"),
                                       CellValue::from_text("120.50")}).has_value());
        AURRY_EXPECT_TRUE(w.write_row({CellValue::from_text("110101199001011234"),
                                       CellValue::from_text("上海"),
                                       CellValue::from_text("340.00")}).has_value());
        AURRY_EXPECT_TRUE(w.end_sheet().has_value());

        // 第 3 个 sheet 含额外列 "备注" 且列序不同，验证 UNION ALL BY NAME
        std::vector<ColumnSchema> c_m2 = {
            {"城市", "VARCHAR", LogicalCategory::Text, true, false},
            {"编码", "VARCHAR", LogicalCategory::Text, true, true},
            {"金额", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
            {"备注", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(w.begin_sheet("2月", c_m2).has_value());
        AURRY_EXPECT_TRUE(w.write_row({CellValue::from_text("深圳"),
                                       CellValue::from_text("000202"),
                                       CellValue::from_text("560.75"),
                                       CellValue::from_text("跨月新增列")}).has_value());
        AURRY_EXPECT_TRUE(w.finish().has_value());
    }
    const std::string multi_months_bytes_before = read_bytes(multi_months_xlsx);

    // (a) UnionAll 选中 1月 + 2月，注入 _source_sheet
    ImportRequest req_x_union;
    req_x_union.path = multi_months_xlsx.string();
    req_x_union.target_name = "t_xlsx_union_all";
    req_x_union.mode = ImportMode::ManagedTable;
    req_x_union.xlsx.multi_sheet_mode = MultiSheetMode::UnionAll;
    req_x_union.xlsx.selected_sheets = {"1月", "2月"};
    req_x_union.xlsx.add_source_sheet_column = true;
    auto imp_x_union = ingest->import_data(req_x_union);
    AURRY_EXPECT_TRUE(imp_x_union.has_value());
    AURRY_EXPECT_EQ(imp_x_union->relation_name, std::string("t_xlsx_union_all"));
    AURRY_EXPECT_EQ(imp_x_union->row_count, static_cast<int64_t>(3));
    AURRY_EXPECT_EQ(imp_x_union->column_count, 5);
    AURRY_EXPECT_EQ(imp_x_union->created_relations.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(imp_x_union->created_relations[0], std::string("t_xlsx_union_all"));
    AURRY_EXPECT_FALSE(imp_x_union->protected_id_columns.empty());

    auto q_xu = engine->execute_sync(
        "SELECT \"编码\", \"城市\", \"金额\", \"备注\", \"_source_sheet\" "
        "FROM \"t_xlsx_union_all\" ORDER BY \"编码\"");
    AURRY_EXPECT_TRUE(q_xu.has_value());
    AURRY_EXPECT_EQ(q_xu->rows.size(), static_cast<size_t>(3));
    AURRY_EXPECT_EQ(q_xu->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_xu->rows[0][0].text, std::string("000101"));
    AURRY_EXPECT_TRUE(q_xu->rows[0][3].is_null);
    AURRY_EXPECT_EQ(q_xu->rows[0][4].text, std::string("1月"));
    AURRY_EXPECT_EQ(q_xu->rows[1][0].text, std::string("000202"));
    AURRY_EXPECT_EQ(q_xu->rows[1][1].text, std::string("深圳"));
    AURRY_EXPECT_EQ(q_xu->rows[1][3].text, std::string("跨月新增列"));
    AURRY_EXPECT_EQ(q_xu->rows[1][4].text, std::string("2月"));
    AURRY_EXPECT_EQ(q_xu->rows[2][0].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(q_xu->rows[2][4].text, std::string("1月"));

    // (b) UnionAll 且 add_source_sheet_column = false（selected_sheets 为空 -> 合并全部 3 个 sheet）
    ImportRequest req_x_union_nosrc;
    req_x_union_nosrc.path = multi_months_xlsx.string();
    req_x_union_nosrc.target_name = "t_xlsx_union_nosrc";
    req_x_union_nosrc.mode = ImportMode::ManagedTable;
    req_x_union_nosrc.xlsx.multi_sheet_mode = MultiSheetMode::UnionAll;
    req_x_union_nosrc.xlsx.add_source_sheet_column = false;
    auto imp_x_nosrc = ingest->import_data(req_x_union_nosrc);
    AURRY_EXPECT_TRUE(imp_x_nosrc.has_value());
    AURRY_EXPECT_EQ(imp_x_nosrc->row_count, static_cast<int64_t>(4));
    auto desc_nosrc = engine->describe_sql("SELECT * FROM \"t_xlsx_union_nosrc\"");
    AURRY_EXPECT_TRUE(desc_nosrc.has_value());
    for (const auto& col : *desc_nosrc) {
        AURRY_EXPECT_TRUE(col.name != "_source_sheet");
    }

    // (c) SeparateTables：带前缀与空前缀两种命名策略
    ImportRequest req_x_sep;
    req_x_sep.path = multi_months_xlsx.string();
    req_x_sep.target_name = "sales";
    req_x_sep.mode = ImportMode::ManagedTable;
    req_x_sep.xlsx.multi_sheet_mode = MultiSheetMode::SeparateTables;
    req_x_sep.xlsx.selected_sheets = {"1月", "2月"};
    int sep_progress_hits = 0;
    auto imp_x_sep = ingest->import_data(req_x_sep, [&](double, std::string_view) {
        ++sep_progress_hits;
        return true;
    });
    AURRY_EXPECT_TRUE(imp_x_sep.has_value());
    AURRY_EXPECT_TRUE(sep_progress_hits >= 2);
    AURRY_EXPECT_EQ(imp_x_sep->created_relations.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(imp_x_sep->created_relations[0], std::string("sales_1月"));
    AURRY_EXPECT_EQ(imp_x_sep->created_relations[1], std::string("sales_2月"));
    AURRY_EXPECT_EQ(imp_x_sep->relation_name, imp_x_sep->created_relations.front());
    AURRY_EXPECT_EQ(imp_x_sep->row_count, static_cast<int64_t>(3));

    auto q_sep1 = engine->execute_sync("SELECT \"编码\", \"城市\" FROM \"sales_1月\" ORDER BY \"编码\"");
    AURRY_EXPECT_TRUE(q_sep1.has_value());
    AURRY_EXPECT_EQ(q_sep1->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_sep1->rows[0][0].text, std::string("000101"));
    auto q_sep2 = engine->execute_sync("SELECT \"编码\", \"备注\" FROM \"sales_2月\"");
    AURRY_EXPECT_TRUE(q_sep2.has_value());
    AURRY_EXPECT_EQ(q_sep2->rows.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(q_sep2->rows[0][1].text, std::string("跨月新增列"));

    // 空前缀 SeparateTables（target_name == "" -> 直接使用清洗后的 sheet 名）
    ImportRequest req_x_sep_noprefix;
    req_x_sep_noprefix.path = multi_months_xlsx.string();
    req_x_sep_noprefix.target_name = "";
    req_x_sep_noprefix.mode = ImportMode::ManagedTable;
    req_x_sep_noprefix.xlsx.multi_sheet_mode = MultiSheetMode::SeparateTables;
    req_x_sep_noprefix.xlsx.selected_sheets = {"封面", "1月"};
    auto imp_x_sep_np = ingest->import_data(req_x_sep_noprefix);
    AURRY_EXPECT_TRUE(imp_x_sep_np.has_value());
    AURRY_EXPECT_EQ(imp_x_sep_np->created_relations.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(imp_x_sep_np->created_relations[0], std::string("封面"));
    AURRY_EXPECT_EQ(imp_x_sep_np->created_relations[1], std::string("t_1月"));
    AURRY_EXPECT_EQ(imp_x_sep_np->relation_name, std::string("封面"));

    // 验证取消回滚：取消时不残留临时表与半成品表，且 .xlsx 源文件严格只读未变更
    ImportRequest req_x_cancel = req_x_sep;
    req_x_cancel.target_name = "cancel_sep";
    int calls = 0;
    auto imp_x_cancel = ingest->import_data(req_x_cancel, [&](double, std::string_view) {
        return (++calls) <= 2; // 第 1 张表开始后在后续阶段取消
    });
    AURRY_EXPECT_FALSE(imp_x_cancel.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(imp_x_cancel.error().code),
                    static_cast<int>(ErrorCode::Cancelled));
    AURRY_EXPECT_EQ(read_bytes(multi_months_xlsx), multi_months_bytes_before);

    // ------------------------------------------------------------------------
    // 5.12 SQLite 与外部 DuckDB 多表批量导入（batch_sub_tables）
    // ------------------------------------------------------------------------
    ImportRequest req_sql_batch;
    req_sql_batch.path = sqlite_path.string();
    req_sql_batch.target_name = "sqb";
    req_sql_batch.mode = ImportMode::ManagedTable;
    req_sql_batch.batch_sub_tables = {"accounts", "regions"};
    auto imp_sql_batch = ingest->import_data(req_sql_batch);
    AURRY_EXPECT_TRUE(imp_sql_batch.has_value());
    AURRY_EXPECT_EQ(imp_sql_batch->created_relations.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(imp_sql_batch->created_relations[0], std::string("sqb_accounts"));
    AURRY_EXPECT_EQ(imp_sql_batch->created_relations[1], std::string("sqb_regions"));
    AURRY_EXPECT_EQ(imp_sql_batch->relation_name, std::string("sqb_accounts"));
    AURRY_EXPECT_EQ(imp_sql_batch->row_count, static_cast<int64_t>(4));

    auto q_sqb1 = engine->execute_sync("SELECT acc_id, code FROM \"sqb_accounts\" ORDER BY code");
    AURRY_EXPECT_TRUE(q_sqb1.has_value());
    AURRY_EXPECT_EQ(q_sqb1->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_sqb1->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_sqb1->rows[0][0].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(q_sqb1->rows[0][1].text, std::string("000456"));

    auto q_sqb2 = engine->execute_sync("SELECT rid, rname FROM \"sqb_regions\" ORDER BY rid");
    AURRY_EXPECT_TRUE(q_sqb2.has_value());
    AURRY_EXPECT_EQ(q_sqb2->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_sqb2->rows[1][1].text, std::string("西南"));
    AURRY_EXPECT_EQ(read_bytes(sqlite_path), sqlite_bytes_before);

    // 外部 DuckDB 多表批量导入（空前缀直接使用子表名）
    fs::path ext_multi_ddb = tmp / "external_multi.duckdb";
    {
        auto ext_eng = create_duckdb_engine();
        AURRY_EXPECT_TRUE(ext_eng->open_scratch().has_value());
        AURRY_EXPECT_TRUE(ext_eng->execute_ddl(
            "CREATE TABLE ddb_alpha AS SELECT '0001' AS code, 10 AS v UNION ALL SELECT '0002', 20")
            .has_value());
        AURRY_EXPECT_TRUE(ext_eng->execute_ddl(
            "CREATE TABLE ddb_beta AS SELECT '华东' AS area, 99.5 AS score")
            .has_value());
        AURRY_EXPECT_TRUE(ext_eng->save_as(ext_multi_ddb.string()).has_value());
        AURRY_EXPECT_TRUE(ext_eng->checkpoint().has_value());
    }
    ImportRequest req_ddb_batch;
    req_ddb_batch.path = ext_multi_ddb.string();
    req_ddb_batch.target_name = "";
    req_ddb_batch.mode = ImportMode::ManagedTable;
    req_ddb_batch.batch_sub_tables = {"ddb_alpha", "ddb_beta"};
    auto imp_ddb_batch = ingest->import_data(req_ddb_batch);
    AURRY_EXPECT_TRUE(imp_ddb_batch.has_value());
    AURRY_EXPECT_EQ(imp_ddb_batch->created_relations.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(imp_ddb_batch->created_relations[0], std::string("ddb_alpha"));
    AURRY_EXPECT_EQ(imp_ddb_batch->created_relations[1], std::string("ddb_beta"));
    AURRY_EXPECT_EQ(imp_ddb_batch->relation_name, std::string("ddb_alpha"));
    AURRY_EXPECT_EQ(imp_ddb_batch->row_count, static_cast<int64_t>(3));

    auto q_ddb_b = engine->execute_sync("SELECT area, score FROM \"ddb_beta\"");
    AURRY_EXPECT_TRUE(q_ddb_b.has_value());
    AURRY_EXPECT_EQ(q_ddb_b->rows.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(q_ddb_b->rows[0][0].text, std::string("华东"));

    // ------------------------------------------------------------------------
    // 5.13 ClipboardText 预览（preview_text）与托管导入（Tab / 逗号 + 18 位长编码与前导零保护）
    // ------------------------------------------------------------------------
    const std::string tsv_clipboard =
        "id_no\tdept_code\tname\tscore\n"
        "110101199001011234\t000512\t王小明\t98.50\n"
        "622202123456789012\t000888\t李华\t87.25\n"
        "11010119900101999X\t001024\t张敏\t91.00\n";

    auto prev_clip_tsv = ingest->preview_text(tsv_clipboard);
    AURRY_EXPECT_TRUE(prev_clip_tsv.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(prev_clip_tsv->detected_format),
                    static_cast<int>(SourceFormat::ClipboardText));
    AURRY_EXPECT_EQ(prev_clip_tsv->detected_delimiter, '\t');
    AURRY_EXPECT_FALSE(prev_clip_tsv->supports_external_view);
    AURRY_EXPECT_EQ(prev_clip_tsv->columns.size(), static_cast<size_t>(4));
    AURRY_EXPECT_EQ(prev_clip_tsv->sample_rows.size(), static_cast<size_t>(3));
    AURRY_EXPECT_TRUE(prev_clip_tsv->columns[0].is_code_like);
    AURRY_EXPECT_TRUE(prev_clip_tsv->columns[1].is_code_like);
    AURRY_EXPECT_EQ(prev_clip_tsv->protected_id_columns.size(), static_cast<size_t>(2));

    ImportRequest req_clip_tsv;
    req_clip_tsv.format = SourceFormat::ClipboardText;
    req_clip_tsv.target_name = "t_clip_tsv";
    req_clip_tsv.mode = ImportMode::ManagedTable;
    req_clip_tsv.inline_text = tsv_clipboard;
    auto imp_clip_tsv = ingest->import_data(req_clip_tsv);
    AURRY_EXPECT_TRUE(imp_clip_tsv.has_value());
    AURRY_EXPECT_EQ(imp_clip_tsv->relation_name, std::string("t_clip_tsv"));
    AURRY_EXPECT_EQ(imp_clip_tsv->created_relations.size(), static_cast<size_t>(1));
    AURRY_EXPECT_EQ(imp_clip_tsv->created_relations[0], std::string("t_clip_tsv"));
    AURRY_EXPECT_EQ(imp_clip_tsv->row_count, static_cast<int64_t>(3));
    AURRY_EXPECT_EQ(imp_clip_tsv->column_count, 4);

    auto q_clip_tsv = engine->execute_sync(
        "SELECT id_no, dept_code, name, score FROM \"t_clip_tsv\" ORDER BY dept_code");
    AURRY_EXPECT_TRUE(q_clip_tsv.has_value());
    AURRY_EXPECT_EQ(q_clip_tsv->rows.size(), static_cast<size_t>(3));
    AURRY_EXPECT_EQ(q_clip_tsv->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_clip_tsv->columns[1].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_clip_tsv->rows[0][0].text, std::string("110101199001011234"));
    AURRY_EXPECT_EQ(q_clip_tsv->rows[0][1].text, std::string("000512"));
    AURRY_EXPECT_EQ(q_clip_tsv->rows[0][2].text, std::string("王小明"));
    AURRY_EXPECT_EQ(q_clip_tsv->rows[1][0].text, std::string("622202123456789012"));
    AURRY_EXPECT_EQ(q_clip_tsv->rows[1][1].text, std::string("000888"));
    AURRY_EXPECT_EQ(q_clip_tsv->rows[2][0].text, std::string("11010119900101999X"));

    // 逗号分隔剪贴板数据（带引号内逗号与前导零保护）
    const std::string csv_clipboard =
        "card_no,zip_code,remark,qty\n"
        "123456789012345678,010000,\"北京,海淀\",5\n"
        "987654321098765432,020000,\"广州,天河\",12\n";
    auto prev_clip_csv = ingest->preview_text(csv_clipboard);
    AURRY_EXPECT_TRUE(prev_clip_csv.has_value());
    AURRY_EXPECT_EQ(prev_clip_csv->detected_delimiter, ',');
    AURRY_EXPECT_TRUE(prev_clip_csv->columns[0].is_code_like);
    AURRY_EXPECT_TRUE(prev_clip_csv->columns[1].is_code_like);

    ImportRequest req_clip_csv;
    req_clip_csv.format = SourceFormat::ClipboardText;
    req_clip_csv.target_name = "t_clip_csv";
    req_clip_csv.inline_text = csv_clipboard;
    auto imp_clip_csv = ingest->import_data(req_clip_csv);
    AURRY_EXPECT_TRUE(imp_clip_csv.has_value());
    AURRY_EXPECT_EQ(imp_clip_csv->row_count, static_cast<int64_t>(2));

    auto q_clip_csv = engine->execute_sync(
        "SELECT card_no, zip_code, remark, qty FROM \"t_clip_csv\" ORDER BY zip_code");
    AURRY_EXPECT_TRUE(q_clip_csv.has_value());
    AURRY_EXPECT_EQ(q_clip_csv->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_clip_csv->columns[1].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_clip_csv->rows[0][0].text, std::string("123456789012345678"));
    AURRY_EXPECT_EQ(q_clip_csv->rows[0][1].text, std::string("010000"));
    AURRY_EXPECT_EQ(q_clip_csv->rows[0][2].text, std::string("北京,海淀"));
    AURRY_EXPECT_EQ(q_clip_csv->rows[1][3].text, std::string("12"));

    // 空白剪贴板文本与 ExternalView 模式应优雅报错
    auto bad_empty_clip = ingest->preview_text("   \n\t \r\n");
    AURRY_EXPECT_FALSE(bad_empty_clip.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(bad_empty_clip.error().code),
                    static_cast<int>(ErrorCode::InvalidArgument));

    ImportRequest bad_clip_view = req_clip_tsv;
    bad_clip_view.target_name = "v_clip_should_fail";
    bad_clip_view.mode = ImportMode::ExternalView;
    auto bad_clip_view_res = ingest->import_data(bad_clip_view);
    AURRY_EXPECT_FALSE(bad_clip_view_res.has_value());
    AURRY_EXPECT_EQ(static_cast<int>(bad_clip_view_res.error().code),
                    static_cast<int>(ErrorCode::InvalidArgument));

    // ------------------------------------------------------------------------
    // 5.14 v5 DuckDB 原生多文件列表批量合并（同质 Parquet + Hive 分区、同质 UTF-8 CSV + 长编码保护、
    //      同质 JSON，含用户同名 filename 列不冲突、ExternalView 零拷贝与单遍流式 XLSX 导出）
    // ------------------------------------------------------------------------
    // (a) Hive 分区 Parquet 文件夹（ManagedTable + ExternalView + O(1) parquet_file_metadata 行数）
    fs::path hive_pq_dir = tmp / "hive_parquet";
    fs::create_directories(hive_pq_dir / "region=east");
    fs::create_directories(hive_pq_dir / "region=west");
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "COPY (SELECT 1 AS id, '001' AS code, 'user_fn_1' AS filename, 100.5 AS amt) "
        "TO " + quote_literal((hive_pq_dir / "region=east" / "part1.parquet").string()) +
        " (FORMAT PARQUET, COMPRESSION ZSTD)").has_value());
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "COPY (SELECT 2 AS id, '002' AS code, 'user_fn_2' AS filename, 200.5 AS amt, 'extra' AS tag) "
        "TO " + quote_literal((hive_pq_dir / "region=west" / "part2.parquet").string()) +
        " (FORMAT PARQUET, COMPRESSION ZSTD)").has_value());

    ImportRequest req_pq_dir;
    req_pq_dir.path = hive_pq_dir.string();
    req_pq_dir.target_name = "v_hive_pq_folder";
    req_pq_dir.format = SourceFormat::FolderBatch;
    req_pq_dir.mode = ImportMode::ExternalView;
    req_pq_dir.folder.glob_pattern = "*.parquet";
    req_pq_dir.folder.recursive = true;
    req_pq_dir.folder.union_by_name = true;
    req_pq_dir.folder.add_source_file_column = true;
    auto imp_pq_dir = ingest->import_data(req_pq_dir);
    AURRY_EXPECT_TRUE(imp_pq_dir.has_value());
    // ExternalView 同样通过 O(1) parquet_file_metadata 返回精确总行数 2
    AURRY_EXPECT_EQ(imp_pq_dir->row_count, static_cast<int64_t>(2));

    auto q_hpq = engine->execute_sync(
        "SELECT id, code, filename, tag, region, \"_source_file\" "
        "FROM \"v_hive_pq_folder\" ORDER BY id");
    AURRY_EXPECT_TRUE(q_hpq.has_value());
    AURRY_EXPECT_EQ(q_hpq->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_hpq->rows[0][1].text, std::string("001"));
    AURRY_EXPECT_EQ(q_hpq->rows[0][2].text, std::string("user_fn_1"));
    AURRY_EXPECT_TRUE(q_hpq->rows[0][3].is_null);
    AURRY_EXPECT_EQ(q_hpq->rows[0][4].text, std::string("east"));
    AURRY_EXPECT_EQ(q_hpq->rows[0][5].text, std::string("part1.parquet"));
    AURRY_EXPECT_EQ(q_hpq->rows[1][3].text, std::string("extra"));
    AURRY_EXPECT_EQ(q_hpq->rows[1][4].text, std::string("west"));
    AURRY_EXPECT_EQ(q_hpq->rows[1][5].text, std::string("part2.parquet"));

    // (b) 同质纯 UTF-8 CSV 文件夹（原生 read_csv([...], union_by_name, filename, types={...})）
    fs::path utf8_csv_dir = tmp / "native_utf8_csvs";
    fs::create_directories(utf8_csv_dir);
    write_bytes(utf8_csv_dir / "a.csv",
                "acct_no,city,amt\n110101199001011234,北京,10\n000123,上海,20\n");
    write_bytes(utf8_csv_dir / "b.csv",
                "city,acct_no,amt,ext_code\n广州,000456,30,00999\n");

    ImportRequest req_u8_dir;
    req_u8_dir.path = utf8_csv_dir.string();
    req_u8_dir.target_name = "v_native_utf8_csv";
    req_u8_dir.format = SourceFormat::FolderBatch;
    req_u8_dir.mode = ImportMode::ExternalView;
    req_u8_dir.folder.glob_pattern = "*.csv";
    req_u8_dir.folder.union_by_name = true;
    req_u8_dir.folder.add_source_file_column = true;
    auto imp_u8_dir = ingest->import_data(req_u8_dir);
    AURRY_EXPECT_TRUE(imp_u8_dir.has_value());
    AURRY_EXPECT_TRUE(imp_u8_dir->protected_id_columns.size() >= 2);

    auto q_u8_dir = engine->execute_sync(
        "SELECT acct_no, city, ext_code, \"_source_file\" "
        "FROM \"v_native_utf8_csv\" ORDER BY acct_no");
    AURRY_EXPECT_TRUE(q_u8_dir.has_value());
    AURRY_EXPECT_EQ(q_u8_dir->rows.size(), static_cast<size_t>(3));
    AURRY_EXPECT_EQ(q_u8_dir->columns[0].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_u8_dir->columns[2].duckdb_type, std::string("VARCHAR"));
    AURRY_EXPECT_EQ(q_u8_dir->rows[0][0].text, std::string("000123"));
    AURRY_EXPECT_EQ(q_u8_dir->rows[0][3].text, std::string("a.csv"));
    AURRY_EXPECT_EQ(q_u8_dir->rows[1][0].text, std::string("000456"));
    AURRY_EXPECT_EQ(q_u8_dir->rows[1][2].text, std::string("00999"));
    AURRY_EXPECT_EQ(q_u8_dir->rows[1][3].text, std::string("b.csv"));
    AURRY_EXPECT_EQ(q_u8_dir->rows[2][0].text, std::string("110101199001011234"));

    // (c) 同质 JSON 文件夹（原生 read_json_auto([...], union_by_name, filename)）
    fs::path json_dir = tmp / "native_jsons";
    fs::create_directories(json_dir);
    write_bytes(json_dir / "j1.json", R"([{"id": 1, "name": "甲"}])");
    write_bytes(json_dir / "j2.json", R"([{"id": 2, "name": "乙", "score": 95}])");

    ImportRequest req_j_dir;
    req_j_dir.path = json_dir.string();
    req_j_dir.target_name = "t_native_json_dir";
    req_j_dir.format = SourceFormat::FolderBatch;
    req_j_dir.mode = ImportMode::ManagedTable;
    req_j_dir.folder.glob_pattern = "*.json";
    req_j_dir.folder.union_by_name = true;
    req_j_dir.folder.add_source_file_column = true;
    auto imp_j_dir = ingest->import_data(req_j_dir);
    AURRY_EXPECT_TRUE(imp_j_dir.has_value());
    AURRY_EXPECT_EQ(imp_j_dir->row_count, static_cast<int64_t>(2));

    auto q_j_dir = engine->execute_sync(
        "SELECT id, name, score, \"_source_file\" FROM \"t_native_json_dir\" ORDER BY id");
    AURRY_EXPECT_TRUE(q_j_dir.has_value());
    AURRY_EXPECT_EQ(q_j_dir->rows.size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ(q_j_dir->rows[0][3].text, std::string("j1.json"));
    AURRY_EXPECT_EQ(q_j_dir->rows[1][2].text, std::string("95"));
    AURRY_EXPECT_EQ(q_j_dir->rows[1][3].text, std::string("j2.json"));

    // (d) 单遍流式 XLSX 导出压力校验（6000 行 > 旧 5000 页宽，验证单遍完整导出无截断）
    fs::path out_stream_xlsx = tmp / "stream_6k.xlsx";
    ExportRequest er_6k{
        "SELECT i AS id, LPAD(CAST(i AS VARCHAR), 6, '0') AS code, i * 1.25 AS amt "
        "FROM range(6000) t(i)",
        out_stream_xlsx.string(),
        ExportFormat::Xlsx,
        "流式结果",
        "",
        true};
    auto r_6k = ingest->export_data(er_6k);
    AURRY_EXPECT_TRUE(r_6k.has_value());
    AURRY_EXPECT_EQ(r_6k->rows_exported, static_cast<int64_t>(6000));
    auto r_6k_back = XlsxReader::open(out_stream_xlsx.string());
    AURRY_EXPECT_TRUE(r_6k_back.has_value());
    auto p_6k = r_6k_back->preview_sheet({}, 10);
    AURRY_EXPECT_TRUE(p_6k.has_value());
    AURRY_EXPECT_EQ(p_6k->sample_rows[0][1].text, std::string("000000"));
    AURRY_EXPECT_EQ(p_6k->sample_rows[9][1].text, std::string("000009"));
}

// ============================================================================
// 6. DuckDB sniff_csv 方言嗅探、DECIMAL(w,s) 保留与 store_rejects 拒收表单元测试
// ============================================================================
void test_duckdb_sniff_csv_rejects_and_decimals(const fs::path& tmp) {
    using namespace aurry;

    // 6.1 默认字段向后兼容校验
    {
        CsvImportOptions default_opts;
        AURRY_EXPECT_FALSE(default_opts.store_rejects);
        AURRY_EXPECT_TRUE(default_opts.rejects_table.empty());
        AURRY_EXPECT_EQ(default_opts.rejects_limit, static_cast<int64_t>(0));
        AURRY_EXPECT_EQ(default_opts.escape_char, '\0');
        AURRY_EXPECT_EQ(default_opts.comment_char, '\0');

        ImportResult default_res;
        AURRY_EXPECT_EQ(default_res.rejected_row_count, static_cast<int64_t>(0));
        AURRY_EXPECT_TRUE(default_res.rejects_table_name.empty());
    }

    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    auto ingest = create_ingest_service(engine.get());

    // 6.2 单文件 CSV 异常行拒收 + 原生 DECIMAL(18,2) 汇总
    {
        fs::path csv_path = tmp / "unit_rejects.csv";
        write_bytes(csv_path,
                    "id,code,amt\n"
                    "1,000101,10.10\n"
                    "2,000102,20.20,BROKEN_EXTRA\n"
                    "3,000103,30.30\n");

        ImportRequest req;
        req.path = csv_path.string();
        req.target_name = "u_rejects_tbl";
        req.mode = ImportMode::ManagedTable;
        req.csv.store_rejects = true;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, static_cast<int64_t>(2));
        AURRY_EXPECT_EQ(imp->rejected_row_count, static_cast<int64_t>(1));
        AURRY_EXPECT_EQ(imp->rejects_table_name, std::string("u_rejects_tbl_rejects"));

        auto desc = engine->describe_sql("SELECT code, amt FROM u_rejects_tbl");
        AURRY_EXPECT_TRUE(desc.has_value());
        AURRY_EXPECT_EQ((*desc)[0].duckdb_type, std::string("VARCHAR"));
        AURRY_EXPECT_TRUE((*desc)[1].duckdb_type.rfind("DECIMAL(", 0) == 0);

        auto sum_q = engine->execute_sync("SELECT CAST(SUM(amt) AS VARCHAR) FROM u_rejects_tbl");
        AURRY_EXPECT_TRUE(sum_q.has_value());
        AURRY_EXPECT_EQ(sum_q->rows[0][0].text, std::string("40.40"));
    }

    // 6.3 文件夹批量 CSV（原生多文件 fast path）store_rejects + DECIMAL(w,s) 保留
    {
        fs::path batch_dir = tmp / "unit_batch_rejects";
        fs::create_directories(batch_dir);
        write_bytes(batch_dir / "f1.csv",
                    "id,amt\n1,10.10\n2,20.20,EXTRA_BAD\n3,30.30\n");
        write_bytes(batch_dir / "f2.csv",
                    "id,amt\n4,40.40\n5,50.50\n");

        // ExternalView + store_rejects 必须返回 InvalidArgument
        ImportRequest bad_folder_view;
        bad_folder_view.path = batch_dir.string();
        bad_folder_view.target_name = "u_batch_bad_view";
        bad_folder_view.format = SourceFormat::FolderBatch;
        bad_folder_view.mode = ImportMode::ExternalView;
        bad_folder_view.folder.glob_pattern = "*.csv";
        bad_folder_view.folder.csv_options.store_rejects = true;
        auto bad_fv = ingest->import_data(bad_folder_view);
        AURRY_EXPECT_FALSE(bad_fv.has_value());
        AURRY_EXPECT_EQ(static_cast<int>(bad_fv.error().code),
                        static_cast<int>(ErrorCode::InvalidArgument));

        ImportRequest req;
        req.path = batch_dir.string();
        req.target_name = "u_batch_rej_tbl";
        req.format = SourceFormat::FolderBatch;
        req.mode = ImportMode::ManagedTable;
        req.folder.glob_pattern = "*.csv";
        req.folder.csv_options.store_rejects = true;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, static_cast<int64_t>(4));
        AURRY_EXPECT_EQ(imp->rejected_row_count, static_cast<int64_t>(1));
        AURRY_EXPECT_EQ(imp->rejects_table_name, std::string("u_batch_rej_tbl_rejects"));

        auto desc = engine->describe_sql("SELECT amt FROM u_batch_rej_tbl");
        AURRY_EXPECT_TRUE(desc.has_value());
        AURRY_EXPECT_TRUE((*desc)[0].duckdb_type.rfind("DECIMAL(", 0) == 0);

        auto sum_q = engine->execute_sync("SELECT CAST(SUM(amt) AS VARCHAR) FROM u_batch_rej_tbl");
        AURRY_EXPECT_TRUE(sum_q.has_value());
        AURRY_EXPECT_EQ(sum_q->rows[0][0].text, std::string("131.30"));
    }
}

// ============================================================================
// 7. 加固专项测试（ZIP64 / pre-1900 / pre-1970 / SST 溢出 / XLSX 宽化 /
//    SQLite BLOB & 漂移 / FolderBatch 单次嗅探 & 跨文件 ID 保护 / 单遍 CSV 导出）
// ============================================================================
void test_ingest_export_hardening(const fs::path& tmp) {
    using namespace aurry;

    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    auto ingest = create_ingest_service(engine.get());
    ExportService exporter(engine.get());

    // ------------------------------------------------------------------------
    // 7.1 XlsxWriter ZIP64 强制模式：验证 ZIP64 EOCD/Locator 签名与 XlsxReader 往返
    // ------------------------------------------------------------------------
    {
        fs::path z64_path = tmp / "forced_zip64.xlsx";
        XlsxWriter writer(z64_path.string());
        writer.set_force_zip64(true);

        std::vector<ColumnSchema> cols = {
            {"id", "BIGINT", LogicalCategory::Integer, false, false},
            {"name", "VARCHAR", LogicalCategory::Text, true, false},
            {"amount", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("ZIP64表", cols, true).has_value());
        for (int i = 1; i <= 25; ++i) {
            std::vector<CellValue> row = {
                CellValue{false, std::to_string(i), static_cast<double>(i)},
                CellValue{false, "条目_" + std::to_string(i), std::nullopt},
                CellValue{false, std::to_string(i) + ".50", static_cast<double>(i) + 0.50},
            };
            AURRY_EXPECT_TRUE(writer.write_row(row).has_value());
        }
        AURRY_EXPECT_TRUE(writer.end_sheet().has_value());
        AURRY_EXPECT_TRUE(writer.finish().has_value());

        // 检验 ZIP64 EOCD (0x06064b50) 与 ZIP64 EOCD Locator (0x07064b50) 存在
        std::string raw_zip = read_bytes(z64_path);
        const std::string sig_z64_eocd("\x50\x4b\x06\x06", 4);
        const std::string sig_z64_loc("\x50\x4b\x06\x07", 4);
        AURRY_EXPECT_TRUE(raw_zip.find(sig_z64_eocd) != std::string::npos);
        AURRY_EXPECT_TRUE(raw_zip.find(sig_z64_loc) != std::string::npos);

        // XlsxReader 往返校验
        auto reader = XlsxReader::open(z64_path.string());
        AURRY_EXPECT_TRUE(reader.has_value());
        if (reader.has_value()) {
            AURRY_EXPECT_EQ(reader->sheets().size(), static_cast<size_t>(1));
            AURRY_EXPECT_EQ(reader->sheets()[0].name, std::string("ZIP64表"));
            XlsxImportOptions opts;
            auto prev = reader->preview_sheet(opts, 50);
            AURRY_EXPECT_TRUE(prev.has_value());
            AURRY_EXPECT_EQ(prev->sample_rows.size(), static_cast<size_t>(25));
            AURRY_EXPECT_EQ(prev->sample_rows[0][1].text, std::string("条目_1"));
            AURRY_EXPECT_EQ(prev->sample_rows[24][2].text, std::string("25.50"));
        }
    }

    // ------------------------------------------------------------------------
    // 7.2 XlsxWriter 1900 年之前日期/时间戳：写为 ISO inlineStr 文本单元格（样式 2），无负序列号
    // ------------------------------------------------------------------------
    {
        fs::path pre1900_path = tmp / "pre1900_dates.xlsx";
        XlsxWriter writer(pre1900_path.string());
        std::vector<ColumnSchema> cols = {
            {"d", "DATE", LogicalCategory::Date, true, false},
            {"ts", "TIMESTAMP", LogicalCategory::Timestamp, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("Dates", cols, true).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue{false, "1899-12-31", std::nullopt},
            CellValue{false, "1899-12-31 12:30:45", std::nullopt},
        }).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue{false, "1850-06-15", std::nullopt},
            CellValue{false, "1900-01-01 00:00:00", std::nullopt},
        }).has_value());
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue{false, "2025-03-14", std::nullopt},
            CellValue{false, "2025-03-14 08:00:00", std::nullopt},
        }).has_value());
        AURRY_EXPECT_TRUE(writer.end_sheet().has_value());
        AURRY_EXPECT_TRUE(writer.finish().has_value());

        auto reader = XlsxReader::open(pre1900_path.string());
        AURRY_EXPECT_TRUE(reader.has_value());
        if (reader.has_value()) {
            XlsxImportOptions opts;
            auto prev = reader->preview_sheet(opts, 10);
            AURRY_EXPECT_TRUE(prev.has_value());
            AURRY_EXPECT_EQ(prev->sample_rows.size(), static_cast<size_t>(3));
            AURRY_EXPECT_EQ(prev->sample_rows[0][0].text, std::string("1899-12-31"));
            AURRY_EXPECT_EQ(prev->sample_rows[0][1].text, std::string("1899-12-31 12:30:45"));
            AURRY_EXPECT_EQ(prev->sample_rows[1][0].text, std::string("1850-06-15"));
            AURRY_EXPECT_EQ(prev->sample_rows[1][1].text, std::string("1900-01-01 00:00:00"));
            AURRY_EXPECT_EQ(prev->sample_rows[2][0].text, std::string("2025-03-14"));
        }
    }

    // ------------------------------------------------------------------------
    // 7.3 XlsxReader pre-1970 非午夜时间戳转 Date（floor division 向负无穷取整）
    //     以及 SharedStrings 流式磁盘溢出 + RAII 临时文件清理
    // ------------------------------------------------------------------------
    {
        auto push_u16 = [](std::string& b, uint16_t v) {
            b.push_back(static_cast<char>(v & 0xFF));
            b.push_back(static_cast<char>((v >> 8) & 0xFF));
        };
        auto push_u32 = [](std::string& b, uint32_t v) {
            for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
        };
        auto make_store_zip = [&](const fs::path& out_path,
                                  const std::vector<std::pair<std::string, std::string>>& files) {
            std::string zip;
            std::string cd;
            for (const auto& [name, content] : files) {
                uint32_t off = static_cast<uint32_t>(zip.size());
                uint32_t crc = static_cast<uint32_t>(crc32(
                    0L, reinterpret_cast<const Bytef*>(content.data()),
                    static_cast<uInt>(content.size())));
                uint32_t sz = static_cast<uint32_t>(content.size());
                push_u32(zip, 0x04034b50u);
                push_u16(zip, 20);
                push_u16(zip, 0);
                push_u16(zip, 0);
                push_u16(zip, 0);
                push_u16(zip, 0);
                push_u32(zip, crc);
                push_u32(zip, sz);
                push_u32(zip, sz);
                push_u16(zip, static_cast<uint16_t>(name.size()));
                push_u16(zip, 0);
                zip += name;
                zip += content;

                push_u32(cd, 0x02014b50u);
                push_u16(cd, 20);
                push_u16(cd, 20);
                push_u16(cd, 0);
                push_u16(cd, 0);
                push_u16(cd, 0);
                push_u16(cd, 0);
                push_u32(cd, crc);
                push_u32(cd, sz);
                push_u32(cd, sz);
                push_u16(cd, static_cast<uint16_t>(name.size()));
                push_u16(cd, 0);
                push_u16(cd, 0);
                push_u16(cd, 0);
                push_u16(cd, 0);
                push_u32(cd, 0);
                push_u32(cd, off);
                cd += name;
            }
            uint32_t cd_off = static_cast<uint32_t>(zip.size());
            zip += cd;
            push_u32(zip, 0x06054b50u);
            push_u16(zip, 0);
            push_u16(zip, 0);
            push_u16(zip, static_cast<uint16_t>(files.size()));
            push_u16(zip, static_cast<uint16_t>(files.size()));
            push_u32(zip, static_cast<uint32_t>(cd.size()));
            push_u32(zip, cd_off);
            push_u16(zip, 0);
            write_bytes(out_path, zip);
        };

        // 构造包含 120 个共享字符串与 pre-1970 非午夜日期序列号 (25568.5 = 1969-12-31 12:00:00) 的 XLSX
        std::string sst_xml = "<sst>";
        sst_xml += "<si><t>label</t></si>";
        sst_xml += "<si><t>dt</t></si>";
        for (int i = 0; i < 120; ++i) {
            sst_xml += "<si><t>SPILL_STR_" + std::to_string(i) + "_PAYLOAD_ABCDEF</t></si>";
        }
        sst_xml += "</sst>";

        std::string sheet_xml = "<worksheet><sheetData>";
        sheet_xml += "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\" t=\"s\"><v>1</v></c></row>";
        // 第 2 行: 1969-12-31 12:00:00 (Excel 1900 序列号 25568.5)
        sheet_xml += "<row r=\"2\"><c r=\"A2\" t=\"s\"><v>2</v></c><c r=\"B2\" s=\"1\"><v>25568.5</v></c></row>";
        // 第 3 行: 1969-12-30 23:00:00 (序列号 25567.9583333333)
        sheet_xml += "<row r=\"3\"><c r=\"A3\" t=\"s\"><v>121</v></c><c r=\"B3\" s=\"1\"><v>25567.9583333333</v></c></row>";
        sheet_xml += "</sheetData></worksheet>";

        fs::path spill_xlsx = tmp / "sst_spill_pre1970.xlsx";
        make_store_zip(spill_xlsx, {
            {"xl/workbook.xml",
             "<workbook><sheets><sheet name=\"S1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
            {"xl/_rels/workbook.xml.rels",
             "<Relationships><Relationship Id=\"rId1\" Target=\"worksheets/sheet1.xml\"/></Relationships>"},
            {"xl/sharedStrings.xml", sst_xml},
            {"xl/styles.xml",
             "<styleSheet><cellXfs count=\"2\"><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/></cellXfs></styleSheet>"},
            {"xl/worksheets/sheet1.xml", sheet_xml},
        });

        fs::path spill_file_recorded;
        {
            // 使用极小内存上限 (128 字节) 强制触发磁盘溢出
            auto reader = XlsxReader::open(spill_xlsx.string(), 128);
            AURRY_EXPECT_TRUE(reader.has_value());
            AURRY_EXPECT_TRUE(reader->shared_strings_spilled());
            AURRY_EXPECT_EQ(reader->shared_string_count(), static_cast<size_t>(122));
            spill_file_recorded = reader->shared_strings_spill_path();
            AURRY_EXPECT_FALSE(spill_file_recorded.empty());
            AURRY_EXPECT_TRUE(fs::exists(spill_file_recorded));

            XlsxImportOptions opts;
            auto prev = reader->preview_sheet(opts, 10);
            AURRY_EXPECT_TRUE(prev.has_value());
            AURRY_EXPECT_EQ(prev->sample_rows.size(), static_cast<size_t>(2));
            AURRY_EXPECT_EQ(prev->sample_rows[0][0].text, std::string("SPILL_STR_0_PAYLOAD_ABCDEF"));
            AURRY_EXPECT_EQ(prev->sample_rows[1][0].text, std::string("SPILL_STR_119_PAYLOAD_ABCDEF"));

            // 流式写入 DuckDB DATE 列，验证 25568.5 -> 1969-12-31（而非截断成 1970-01-01）
            std::vector<ColumnSchema> date_schema = {
                {"label", "VARCHAR", LogicalCategory::Text, true, false},
                {"dt", "DATE", LogicalCategory::Date, true, false},
            };
            auto app_res = engine->create_appender("pre1970_date_tbl", date_schema, true);
            AURRY_EXPECT_TRUE(app_res.has_value());
            auto streamed = reader->stream_sheet_to_appender(opts, date_schema, *app_res.value());
            AURRY_EXPECT_TRUE(streamed.has_value());
            AURRY_EXPECT_TRUE(app_res.value()->finish().has_value());

            auto q = engine->execute_sync("SELECT label, CAST(dt AS VARCHAR) FROM pre1970_date_tbl");
            AURRY_EXPECT_TRUE(q.has_value());
            AURRY_EXPECT_EQ(q->rows.size(), static_cast<size_t>(2));
            AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("SPILL_STR_0_PAYLOAD_ABCDEF"));
            AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("1969-12-31"));
            AURRY_EXPECT_EQ(q->rows[1][0].text, std::string("SPILL_STR_119_PAYLOAD_ABCDEF"));
            AURRY_EXPECT_EQ(q->rows[1][1].text, std::string("1969-12-30"));
        }
        // XlsxReader 析构后溢出临时文件必须被确定性删除
        AURRY_EXPECT_FALSE(fs::exists(spill_file_recorded));
    }

    // ------------------------------------------------------------------------
    // 7.4 XLSX 超过 2,000 行采样窗口后的类型漂移：禁止静默变 NULL / DECIMAL 降级，
    //     自动宽化重流并填充 ImportResult::warnings
    // ------------------------------------------------------------------------
    {
        fs::path drift_xlsx = tmp / "post_sample_drift.xlsx";
        XlsxWriter writer(drift_xlsx.string());
        std::vector<ColumnSchema> cols = {
            {"id", "BIGINT", LogicalCategory::Integer, false, false},
            {"code_num", "VARCHAR", LogicalCategory::Text, true, false},
            {"amt", "VARCHAR", LogicalCategory::Text, true, false},
        };
        AURRY_EXPECT_TRUE(writer.begin_sheet("Drift", cols, true).has_value());
        // 前 2,010 行全部为整数与小精度小数，使 2,000 行采样推断为 BIGINT 与 DECIMAL
        for (int i = 1; i <= 2010; ++i) {
            AURRY_EXPECT_TRUE(writer.write_row({
                CellValue{false, std::to_string(i), static_cast<double>(i)},
                CellValue{false, std::to_string(100 + i), static_cast<double>(100 + i)},
                CellValue{false, "12.34", 12.34},
            }).has_value());
        }
        // 第 2,011 行：code_num 出现非数字字符串，amt 出现超高精度大额小数（24 位有效数字，超越 double 53-bit）
        AURRY_EXPECT_TRUE(writer.write_row({
            CellValue{false, "2011", 2011.0},
            CellValue{false, "LATE_TEXT_VAL", std::nullopt},
            CellValue{false, "12345678901234567890.1234", std::nullopt},
        }).has_value());
        AURRY_EXPECT_TRUE(writer.end_sheet().has_value());
        AURRY_EXPECT_TRUE(writer.finish().has_value());

        ImportRequest req;
        req.path = drift_xlsx.string();
        req.target_name = "xlsx_drift_tbl";
        req.mode = ImportMode::ManagedTable;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, int64_t{2011});
        AURRY_EXPECT_FALSE(imp->warnings.empty());

        auto q = engine->execute_sync(
            "SELECT code_num, CAST(amt AS VARCHAR) FROM xlsx_drift_tbl WHERE id = 2011");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), static_cast<size_t>(1));
        AURRY_EXPECT_FALSE(q->rows[0][0].is_null);
        AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("LATE_TEXT_VAL"));
        AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("12345678901234567890.1234"));
    }

    // ------------------------------------------------------------------------
    // 7.5 SQLite BLOB 保真 + 超过 200 行采样后的动态类型漂移宽化（不强制转 0/0.0）
    // ------------------------------------------------------------------------
    {
        fs::path sq_path = tmp / "hardening_sqlite.db";
        sqlite3* db = nullptr;
        AURRY_EXPECT_EQ(sqlite3_open(sq_path.string().c_str(), &db), SQLITE_OK);
        const char* ddl =
            "CREATE TABLE mixed_t ("
            "  id INTEGER,"
            "  raw_blob BLOB,"
            "  dyn_num INTEGER,"
            "  dyn_real REAL"
            ");";
        AURRY_EXPECT_EQ(sqlite3_exec(db, ddl, nullptr, nullptr, nullptr), SQLITE_OK);
        AURRY_EXPECT_EQ(sqlite3_exec(db, "BEGIN;", nullptr, nullptr, nullptr), SQLITE_OK);

        const uint8_t blob_bytes[6] = {0x00, 0xDE, 0xAD, 0xBE, 0xEF, 0x00};
        sqlite3_stmt* ins = nullptr;
        AURRY_EXPECT_EQ(
            sqlite3_prepare_v2(db, "INSERT INTO mixed_t VALUES (?, ?, ?, ?);", -1, &ins, nullptr),
            SQLITE_OK);
        // 前 210 行全为整型/浮点 + 原始 BLOB
        for (int i = 1; i <= 210; ++i) {
            sqlite3_reset(ins);
            sqlite3_bind_int64(ins, 1, i);
            sqlite3_bind_blob(ins, 2, blob_bytes, 6, SQLITE_STATIC);
            sqlite3_bind_int64(ins, 3, i * 10);
            sqlite3_bind_double(ins, 4, static_cast<double>(i) + 0.25);
            AURRY_EXPECT_EQ(sqlite3_step(ins), SQLITE_DONE);
        }
        // 第 211 行：dyn_num 漂移为 SQLITE_TEXT，dyn_real 漂移为 SQLITE_TEXT
        sqlite3_reset(ins);
        sqlite3_bind_int64(ins, 1, 211);
        sqlite3_bind_blob(ins, 2, blob_bytes, 6, SQLITE_STATIC);
        sqlite3_bind_text(ins, 3, "N/A_CODE", -1, SQLITE_STATIC);
        sqlite3_bind_text(ins, 4, "PENDING", -1, SQLITE_STATIC);
        AURRY_EXPECT_EQ(sqlite3_step(ins), SQLITE_DONE);
        sqlite3_finalize(ins);
        AURRY_EXPECT_EQ(sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(db);

        // 预览中 BLOB 列应映射为 BLOB 类型，且样本以安全占位符 "<BLOB 6B>" 展示
        auto prev = ingest->preview_file(sq_path.string(), {}, {}, 5);
        AURRY_EXPECT_TRUE(prev.has_value());
        AURRY_EXPECT_EQ(prev->columns[1].duckdb_type, std::string("BLOB"));
        AURRY_EXPECT_EQ(prev->sample_rows[0][1].text, std::string("<BLOB 6B>"));

        // 导入后验证：raw_blob 在 DuckDB 中为 BLOB 且字节完全一致；dyn_num/dyn_real 宽化为 VARCHAR 且保留文本值
        ImportRequest imp_req;
        imp_req.path = sq_path.string();
        imp_req.sub_table_name = "mixed_t";
        imp_req.target_name = "sqlite_hardened_tbl";
        imp_req.mode = ImportMode::ManagedTable;
        auto imp = ingest->import_data(imp_req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, int64_t{211});
        AURRY_EXPECT_FALSE(imp->warnings.empty());

        auto desc = engine->describe_sql("SELECT * FROM sqlite_hardened_tbl");
        AURRY_EXPECT_TRUE(desc.has_value());
        AURRY_EXPECT_EQ((*desc)[1].duckdb_type, std::string("BLOB"));
        AURRY_EXPECT_EQ((*desc)[2].duckdb_type, std::string("VARCHAR"));
        AURRY_EXPECT_EQ((*desc)[3].duckdb_type, std::string("VARCHAR"));

        auto q = engine->execute_sync(
            "SELECT octet_length(raw_blob), hex(raw_blob), dyn_num, dyn_real "
            "FROM sqlite_hardened_tbl WHERE id = 211");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("6"));
        AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("00DEADBEEF00"));
        AURRY_EXPECT_EQ(q->rows[0][2].text, std::string("N/A_CODE"));
        AURRY_EXPECT_EQ(q->rows[0][3].text, std::string("PENDING"));
    }

    // ------------------------------------------------------------------------
    // 7.6 FolderBatch 混合编码（UTF-8 + GBK）：单次嗅探缓存 + 跨文件 protect_long_ids 统一保护
    // ------------------------------------------------------------------------
    {
        fs::path mix_dir = tmp / "folder_mixed_enc_id";
        fs::create_directories(mix_dir);

        // 文件 1 (UTF-8)：code 列全是普通短数字（单文件嗅探不会触发前导零保护）
        write_bytes(mix_dir / "a_utf8.csv",
                    "code,city,amt\n100,北京,10.50\n200,上海,20.50\n");

        // 文件 2 (GBK)：code 列包含带前导零的长编码 "0001234567890123"
        std::string gbk_utf8 = "code,city,amt\n0001234567890123,成都,30.50\n";
        auto gbk_bytes = EncodingDetector::transcode_from_utf8(gbk_utf8, FileEncoding::Gb18030);
        AURRY_EXPECT_TRUE(gbk_bytes.has_value());
        write_bytes(mix_dir / "b_gbk.csv", *gbk_bytes);

        IngestService::reset_csv_sniff_count_for_test();

        ImportRequest req;
        req.path = mix_dir.string();
        req.target_name = "folder_mixed_id_tbl";
        req.format = SourceFormat::FolderBatch;
        req.mode = ImportMode::ManagedTable;
        req.folder.glob_pattern = "*.csv";
        req.folder.csv_options.protect_long_ids = true;
        auto imp = ingest->import_data(req);
        AURRY_EXPECT_TRUE(imp.has_value());
        AURRY_EXPECT_EQ(imp->row_count, int64_t{3});

        // 2 个 CSV 文件，每个文件最多嗅探 1 次（总计 == 2）
        AURRY_EXPECT_EQ(IngestService::csv_sniff_count_for_test(), int64_t{2});

        // 跨文件统一保护：code 必须为 VARCHAR，且前导零完整保留
        auto desc = engine->describe_sql("SELECT code FROM folder_mixed_id_tbl");
        AURRY_EXPECT_TRUE(desc.has_value());
        AURRY_EXPECT_EQ((*desc)[0].duckdb_type, std::string("VARCHAR"));

        auto q = engine->execute_sync(
            "SELECT code FROM folder_mixed_id_tbl WHERE city = '成都'");
        AURRY_EXPECT_TRUE(q.has_value());
        AURRY_EXPECT_EQ(q->rows.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(q->rows[0][0].text, std::string("0001234567890123"));
    }

    // ------------------------------------------------------------------------
    // 7.7 单遍 CSV 导出（Utf8Bom 无临时文件 + transcode count_records 开关）
    // ------------------------------------------------------------------------
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE exp_single_pass (id INT, note VARCHAR);"
            "INSERT INTO exp_single_pass VALUES (1, 'hello, \"world\"'), (2, NULL), (3, '中文行');"
        ).has_value());

        fs::path bom_out = tmp / "single_pass_bom.csv";
        auto r_bom = exporter.export_csv_with_encoding(
            "SELECT * FROM exp_single_pass ORDER BY id", bom_out.string(),
            FileEncoding::Utf8Bom, true);
        AURRY_EXPECT_TRUE(r_bom.has_value());
        AURRY_EXPECT_EQ(r_bom->rows_exported, int64_t{3});

        std::string bom_bytes = read_bytes(bom_out);
        AURRY_EXPECT_TRUE(bom_bytes.size() >= 3);
        AURRY_EXPECT_EQ(static_cast<unsigned char>(bom_bytes[0]), static_cast<unsigned char>(0xEF));
        AURRY_EXPECT_EQ(static_cast<unsigned char>(bom_bytes[1]), static_cast<unsigned char>(0xBB));
        AURRY_EXPECT_EQ(static_cast<unsigned char>(bom_bytes[2]), static_cast<unsigned char>(0xBF));
        AURRY_EXPECT_TRUE(bom_bytes.find("\"hello, \"\"world\"\"\"") != std::string::npos);

        // 验证 transcode_utf8_file_to_encoding count_records=false 跳过记录计数扫描返回 0，
        // count_records=true 精确返回记录数
        fs::path src_utf8 = tmp / "tr_src.csv";
        fs::path dst_gbk_nocount = tmp / "tr_dst_nocount.csv";
        fs::path dst_gbk_count = tmp / "tr_dst_count.csv";
        write_bytes(src_utf8, "a,b\n1,北京\n2,上海\n");

        auto rc0 = EncodingDetector::transcode_utf8_file_to_encoding(
            src_utf8.string(), dst_gbk_nocount.string(), FileEncoding::Gb18030, false, {}, false);
        AURRY_EXPECT_TRUE(rc0.has_value());
        AURRY_EXPECT_EQ(*rc0, int64_t{0});

        auto rc1 = EncodingDetector::transcode_utf8_file_to_encoding(
            src_utf8.string(), dst_gbk_count.string(), FileEncoding::Gb18030, false, {}, true);
        AURRY_EXPECT_TRUE(rc1.has_value());
        AURRY_EXPECT_EQ(*rc1, int64_t{3});
    }
}

} // namespace

int main() {
    TempDirScope scope;
    test_encoding_detector(scope.dir);
    test_csv_sniffer();
    test_xlsx_writer_reader_roundtrip(scope.dir);
    test_xlsx_shared_strings_and_1904_dates(scope.dir);
    test_full_ingest_and_export_with_real_engine(scope.dir);
    test_duckdb_sniff_csv_rejects_and_decimals(scope.dir);
    test_ingest_export_hardening(scope.dir);
    return aurry_test_summary("test_ingest");
}
