# Aurry Build Environment & Verified Toolchain Facts

> Verified on **2026-12-29** via live compilation & runtime probes on this machine. All paths, versions, library quirks, and DuckDB 2.0.1 API signatures below are directly verified against the installed toolchain.

---

## 1. Host Platform & Build Tools

| Component | Verified Value / Path |
|---|---|
| OS | macOS 14.8.9 (`arm64-apple-darwin23.6.0`, Build `23J631`) |
| Hardware | Apple Silicon `arm64`, 8 CPU cores, 8 GiB RAM |
| Command Line Tools SDK | `/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk` (SDK **15.2**; **no Xcode.app installed**) |
| Default C++ Compiler | **Apple Clang 16.0.0** (`clang-1600.0.26.6`) — `/usr/bin/clang++` (`/usr/bin/c++`) |
| C++ Standard Library | Apple `libc++` (`_LIBCPP_VERSION = 180100`, `/usr/lib/libc++.1.dylib`) |
| CMake | **4.5.2** (`/opt/homebrew/bin/cmake`) |
| Ninja | **1.13.2** (`/opt/homebrew/bin/ninja`) |
| pkg-config | **3.0.11** (`pkgconf`, `/opt/homebrew/bin/pkg-config`) |
| Git | `/usr/bin/git` (repo initialized on branch `main`) |
| Secondary LLVM (installed, not default) | Homebrew LLVM 23.1.8 (`/opt/homebrew/opt/llvm/bin/clang++`). **Use default Apple Clang 16.0.0** so C++ ABI matches system `libc++`, Qt 6.8.3, and Homebrew DuckDB 2.0.1. |

### Recommended CMake Configure Command

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_PREFIX_PATH="/Users/kkxx/Qt/6.8.3/macos;/opt/homebrew"
```

> **Note:** `CMakeLists.txt` may also `list(APPEND CMAKE_PREFIX_PATH "/Users/kkxx/Qt/6.8.3/macos" "/opt/homebrew")` as a convenience fallback when `Qt6_DIR` / `DuckDB_DIR` are not passed on the CLI.

---

## 2. Apple Clang 16.0.0 `-std=c++26` & `libc++` Support Matrix

Verified via CMake 4.5.2 (`set(CMAKE_CXX_STANDARD 26)`, `CMAKE_CXX_STANDARD_REQUIRED ON`, `CMAKE_CXX_EXTENSIONS OFF`), which emits `-std=c++26 -arch arm64`:
- `__cplusplus == 202400`
- `_LIBCPP_VERSION == 180100`
- Both `-mmacosx-version-min=14.0` and `13.3` compile & run `<expected>`, `<format>`, `<print>` cleanly.

### Supported & Verified (Compile + Runtime Tested)
- **Language:** `if consteval`, multidimensional subscript `operator[](i, j)`, `static operator()`, `static_assert(cond, user_msg)` (`__cpp_static_assert == 202306`).
- **Headers & Library:**
  - `<expected>`: `std::expected<T, E>`, `std::unexpected`, monadic `.transform()`, `.and_then()`, `.or_else()` (`__cpp_lib_expected == 202211`).
  - `<format>`: `std::format`, `std::format_to`, `std::chrono` formatting (`{:%Y-%m-%d}`). (Note: `__cpp_lib_format` is `UNDEF` in `<version>`, but `<format>` compiles, links, and runs cleanly.)
  - `<print>`: `std::print`, `std::println` (`__cpp_lib_print == 202207`).
  - `<ranges>`: `std::ranges::to<std::vector>()`, `views::filter`, `views::transform`, `views::iota`, `views::take`, `views::drop`, `views::reverse`, `views::split`, `views::join`, `views::keys`, `views::values`, `views::zip`, `views::repeat`, `views::chunk_by`.
  - `<mdspan>`: `std::mdspan` with `m[i, j]` (`__cpp_lib_mdspan == 202207`).
  - `<optional>` monadic ops (`.transform`, `.and_then`, `.or_else`), `std::string::contains`, `std::to_underlying`, `std::unreachable`, `std::byteswap`, `<source_location>`, `<syncstream>`, `<barrier>`, `<latch>`, `<semaphore>`, `std::atomic::wait`/`notify_*`.
  - `<charconv>`: `std::from_chars` for **integers**; `std::to_chars` for **both integers and `double`**.

### Missing / Quirks in Apple Clang 16.0.0 (`libc++` 18.1) — AVOID or USE WORKAROUND

| Feature | Status | Required Workaround |
|---|---|---|
| `std::from_chars(..., double/float)` | **DELETED / NOT IMPLEMENTED** | Use POSIX locale-independent `strtod_l(str, &end, c_locale)` with `<xlocale.h>` (`newlocale(LC_NUMERIC_MASK, "C", nullptr)`), or `std::stod` on normalized C-locale strings. |
| `std::jthread` / `std::stop_token` | **Disabled by default** (only available with `-fexperimental-library`) | **Do NOT enable `-fexperimental-library`.** Use `std::thread` + `std::atomic<bool>` (or `QThread` / `QtConcurrent`). |
| `<flat_map>`, `<flat_set>`, `<generator>`, `<spanstream>`, `<stacktrace>` | **Header missing** | Use `std::vector` (sorted) / `std::unordered_map` / `std::map` / standard streams. |
| `views::enumerate`, `views::chunk`, `views::slide`, `views::stride`, `views::join_with`, `views::cartesian_product` | **Missing** | Use index loops or `std::views::zip(std::views::iota(0uz), container)`. |
| C++23/26 language: deducing `this`, `auto(x)`, placeholder `_`, pack indexing `T...[0]`, `= delete("reason")` | **Not implemented in Apple Clang 16.0.0** | Use standard member functions, named variables, and plain `= delete`. |

---

## 3. Qt 6 SDK (Official Qt 6.8.3 LTS for macOS 14 Universal)

> **Why official Qt 6.8.3 LTS instead of Homebrew `qt`:**
> On macOS 14 Sonoma (Homebrew Tier 3, no bottles, Command Line Tools only without Xcode.app):
> 1. `brew install qt` fails unconditionally because the `qt` meta-formula requires `qtwebengine`, which hard-requires full `Xcode.app >= 15.3`.
> 2. Homebrew `qtbase` 6.12.1 targets macOS 26 / has no Sonoma bottles and would compile 20 X11/glib/cairo/icu4c dependencies + Qt from source.
> 3. The official first-party Qt Company release **Qt 6.8.3 LTS** (`MacOS_14` universal `arm64 + x86_64` build) requires zero Xcode/X11/Python dependencies and links natively against Apple Cocoa/CoreText/Metal.

| Property | Verified Value |
|---|---|
| Version | **Qt 6.8.3 LTS** (universal `x86_64` + `arm64`, built for macOS 14) |
| Prefix Path | `/Users/kkxx/Qt/6.8.3/macos` |
| CMake Config Dir (`Qt6_DIR`) | `/Users/kkxx/Qt/6.8.3/macos/lib/cmake/Qt6` |
| Tools (`bin/` & `libexec/`) | `qmake`, `macdeployqt`, `qtpaths`, `moc`, `uic`, `rcc` (auto-discovered by `CMAKE_AUTOMOC/UIC/RCC`) |
| Simplified Chinese Translations | `/Users/kkxx/Qt/6.8.3/macos/translations/qtbase_zh_CN.qm` & `qt_zh_CN.qm` (verified loadable via `QTranslator` + `QLibraryInfo::path(QLibraryInfo::TranslationsPath)`) |
| Offscreen Headless Testing | Verified: `QT_QPA_PLATFORM=offscreen` runs `QApplication`, `QPainter`, `QSvgRenderer`, `QtConcurrent`, `QTest` cleanly with zero GUI display required. |

### Available Qt6 CMake Components
`Core`, `Gui`, `Widgets`, `Concurrent`, `Svg`, `SvgWidgets`, `Test`, `Sql`, `Network`, `PrintSupport`, `OpenGL`, `OpenGLWidgets`, `Xml`, `DBus`.

Verified CMake usage:
```cmake
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Svg SvgWidgets Test)
target_link_libraries(aurry PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Concurrent Qt6::Svg Qt6::SvgWidgets
)
```
CMake automatically embeds `@rpath` pointing to `/Users/kkxx/Qt/6.8.3/macos/lib`, so built executables launch directly with no `DYLD_LIBRARY_PATH` overrides.

---

## 4. DuckDB 2.0.1 (Homebrew)

| Property | Verified Value |
|---|---|
| Version | **v2.0.1 (Cyanoptera)** (`8d78114e90`) |
| Homebrew Prefix (`brew --prefix duckdb`) | `/opt/homebrew/opt/duckdb` (Cellar: `/opt/homebrew/Cellar/duckdb/2.0.1`) |
| CLI Binary | `/opt/homebrew/bin/duckdb` (symlink `duckdb_cli`) |
| Headers | `/opt/homebrew/opt/duckdb/include/duckdb.hpp` (C++), `duckdb.h` (C), `duckdb/...` |
| Shared Library | `/opt/homebrew/opt/duckdb/lib/libduckdb.dylib` (59.9 MB, `arm64`) |
| Static Library | `/opt/homebrew/opt/duckdb/lib/libduckdb_static.a` (83.5 MB) + extension `.a` archives |
| CMake Config | `/opt/homebrew/opt/duckdb/lib/cmake/DuckDB/DuckDBConfig.cmake` |

Verified CMake usage (**always add `${DuckDB_INCLUDE_DIRS}`**):
```cmake
find_package(DuckDB REQUIRED)
target_include_directories(target_name PRIVATE ${DuckDB_INCLUDE_DIRS})
target_link_libraries(target_name PRIVATE duckdb) # or ${DuckDB_LIBRARIES}
```

### 4.1 Built-in Offline Extensions (`duckdb_extensions()`)

Verified inside **both** `duckdb` CLI and C++ `libduckdb.dylib` with `autoinstall_known_extensions=false` and `autoload_known_extensions=false`:

| Extension | Loaded | Installed | Mode | Available Offline in `libduckdb.dylib`? |
|---|---|---|---|---|
| `autocomplete` | `true` | `true` | `STATICALLY_LINKED` | **YES** (`sql_auto_complete('...')`) |
| `core_functions` | `true` | `true` | `STATICALLY_LINKED` | **YES** (all core SQL functions, CSV/read_csv_auto) |
| `icu` | `true` | `true` | `STATICALLY_LINKED` | **YES** (time zones, Unicode collations) |
| `json` | `true` | `true` | `STATICALLY_LINKED` | **YES** (`read_json`, `read_json_auto`, `to_json`, JSON operators) |
| `parquet` | `true` | `true` | `STATICALLY_LINKED` | **YES** (`read_parquet`, `COPY ... (FORMAT PARQUET)`) |
| `shell` | `true` (CLI only) | `true` (CLI only) | `STATICALLY_LINKED` | CLI binary only |
| `sqlite_scanner`, `excel`, `encodings`, `spatial`, `httpfs`, `fts`, `avro`, `delta`, `iceberg`, `postgres_scanner`, `mysql_scanner`, `odbc_scanner`, `vss`, etc. | `false` | `false` | `NOT_INSTALLED` | **NO — DO NOT USE!** |

> **CRITICAL AIR-GAP RULE:**
> 1. Always initialize `DBConfig` with:
>    - `cfg.SetOptionByName("autoinstall_known_extensions", Value::BOOLEAN(false));`
>    - `cfg.SetOptionByName("autoload_known_extensions", Value::BOOLEAN(false));`
> 2. **Never** call `INSTALL` / `LOAD` for `sqlite_scanner`, `excel`, or `encodings`.
>    - For `.xlsx`: use our pure C++26 ZIP+OOXML reader/writer with `ZLIB::ZLIB`.
>    - For GBK/GB18030/UTF-16 CSV/TXT: transcode via `Iconv::Iconv`.
>    - For `.sqlite`/`.db`: read directly via `SQLite3::SQLite3` (`sqlite3_open_v2(..., SQLITE_OPEN_READONLY, ...)`) and stream rows into DuckDB via `duckdb::Appender`.

### 4.2 DuckDB 2.0.1 C++ API Breaking Changes & Verified Signatures

> **CRITICAL WARNING FOR ALL C++ ENGINEERS:** DuckDB **2.0** overhauled its C++ result, streaming, and identifier APIs compared to DuckDB 1.x. **Do NOT use `MaterializedQueryResult`, `PendingQueryResult`, or `Connection::SendQuery` — they DO NOT EXIST in DuckDB 2.0.1!**

#### 1. `duckdb::Identifier` (`duckdb/common/identifier.hpp`)
- Column names, table names, schema names, and option names use `duckdb::Identifier` (case-insensitive comparison, original-case storage).
- Construction from string literals (`"items"`) is **implicit**; construction from runtime `std::string` / `std::string_view` is **`explicit`** (`duckdb::Identifier(str)`).
- Conversion back to `std::string` is **explicit** — always call **`.GetIdentifierName()`** (returns `const std::string &`) or `.c_str()`.

#### 2. `duckdb::DBConfig` & `duckdb::DuckDB` (`duckdb/main/config.hpp`, `duckdb/main/database.hpp`)
```cpp
#include "duckdb.hpp"
#include "duckdb/main/config.hpp"

duckdb::DBConfig cfg;
cfg.SetOptionByName("temp_directory", duckdb::Value("/path/to/spill"));
cfg.SetOptionByName("memory_limit", duckdb::Value("2GB"));
cfg.SetOptionByName("threads", duckdb::Value::BIGINT(4));
cfg.SetOptionByName("autoinstall_known_extensions", duckdb::Value::BOOLEAN(false));
cfg.SetOptionByName("autoload_known_extensions", duckdb::Value::BOOLEAN(false));
// Note: cfg.SetOptionByName(const Identifier &name, const Value &value)
// Also direct fields: cfg.options.temporary_directory, cfg.options.maximum_memory, cfg.options.maximum_threads

// In-memory scratch database:
duckdb::DuckDB mem_db(nullptr, &cfg);
// Persistent .aurrydb file:
duckdb::DuckDB file_db(path_string, &cfg); // explicit DuckDB(const string &path, DBConfig *config = nullptr)
```

#### 3. `duckdb::Connection` (`duckdb/main/connection.hpp`)
> **Thread-safety:** A `Connection` is **NOT thread-safe** for concurrent queries, EXCEPT `Interrupt()` which is explicitly documented `async-signal-safe` and safe to call from another thread (verified in live probe). Use dedicated per-worker `Connection` instances from a shared `DuckDB` / `DatabaseInstance`.

```cpp
explicit Connection(DuckDB &database);
explicit Connection(DatabaseInstance &database);

// Blocking execution -> returns unique_ptr<QueryResult> (NOT MaterializedQueryResult!)
unique_ptr<QueryResult> Query(const string &query);

// Non-blocking submission -> returns unique_ptr<QueryResult> (replaces SendQuery/PendingQueryResult!)
unique_ptr<QueryResult> Submit(const string &query, const QueryParameters &query_parameters = {});

// Prepared statements
unique_ptr<PreparedStatement> Prepare(const string &query);
// PreparedStatement::Execute(vector<Value> &values, ...) -> unique_ptr<QueryResult>
// PreparedStatement::Submit(vector<Value> &values, ...)  -> unique_ptr<QueryResult>

// Cancellation & progress
void Interrupt();          // Async-signal-safe; running query ends with HasError() == true ("INTERRUPT Error: Interrupted!")
double GetQueryProgress(); // Progress in [0.0, 100.0] or < 0 if unknown

// Statement splitting & metadata
vector<unique_ptr<SQLStatement>> ExtractStatements(const string &query);
unique_ptr<TableDescription> TableInfo(const Identifier &table_name);
unique_ptr<TableDescription> TableInfo(const Identifier &schema_name, const Identifier &table_name);
void EnableProfiling();
void DisableProfiling();
string GetProfilingInformation(const ProfilerPrintFormat &format = ProfilerPrintFormat::Default());
```
*(C API equivalent in `<duckdb.h>`: `void duckdb_interrupt(duckdb_connection connection);`)*

#### 4. `duckdb::QueryResult` & `duckdb::QueryResultStream<ChunkFormat>` (`duckdb/main/query_result.hpp`, `duckdb/main/query_result_stream.hpp`)
```cpp
enum class QueryResultState : uint8_t {
    READY, NOT_READY, BLOCKED, NO_TASKS_AVAILABLE, FINISHED, EXECUTION_ERROR
};
```
- **Materialized / Blocking usage (from `con.Query(...)` or `con.Submit(...)`):**
  - `bool HasError() const`, `const std::string &GetError() const`, `const ExceptionType &GetErrorType() const`
  - `idx_t ColumnCount() const`
  - `const vector<Identifier> &GetNames() const`, `const Identifier &ColumnName(idx_t index) const`
  - `const vector<LogicalType> &GetTypes() const`
  - `idx_t RowCount()` *(materializes full result if not yet materialized)*
  - `unique_ptr<DataChunk> Fetch()` *(flattened chunk, returns `nullptr` at end)*
  - `unique_ptr<DataChunk> FetchRaw()` *(non-normalized vectors)*
  - `void Materialize()`, `void Complete()`, `QueryResultState Poll()`, `QueryResultState ExecuteTask()`, `void WaitForTask()`, `void Close()`, `bool IsOpen()`
- **Streaming usage (recommended for large exports / non-materialized scans):**
  ```cpp
  auto handle = con.Submit(sql);
  if (handle->HasError()) { /* handle bind/parse error */ }
  duckdb::QueryResultStream<duckdb::ChunkFormat> stream(std::move(handle));
  while (auto chunk = stream.Fetch()) {
      // process chunk->size() rows
  }
  if (stream.HasError()) { /* handle execution/interrupt error */ }
  ```
  - Also supports `stream.Poll()`, `stream.ExecuteTask()`, `stream.WaitForTask()`, `stream.TryFetch(unique_ptr<DataChunk> &out)`, `stream.Close()`, `stream.GetNames()`, `stream.GetTypes()`.

#### 5. `duckdb::DataChunk`, `duckdb::LogicalType`, `duckdb::Value`
- `DataChunk`: `idx_t size() const`, `idx_t ColumnCount() const`, `vector<Vector> data`, `Value GetValue(idx_t col_idx, idx_t row_idx) const`.
  - *Note:* `DataChunk::SetCardinality` and `DataChunk::SetValue` are `[[deprecated]]` in 2.0; prefer `SetChildCardinality` / `Vector::Append` / `Appender`.
- `LogicalType`: `LogicalTypeId id() const`, `string ToString() const`, `LogicalType::DECIMAL(width, scale)`, `DecimalType::GetWidth(type)`, `DecimalType::GetScale(type)`.
- `Value`: `bool IsNull() const`, `const LogicalType &type() const`, `string ToString() const`, `T GetValue<T>() const`, `T GetValueUnsafe<T>() const`, static factories `Value::BIGINT(...)`, `Value::UBIGINT(...)`, `Value::HUGEINT(...)`, `Value::DOUBLE(...)`, `Value::BOOLEAN(...)`, `Value::DECIMAL(int16/32/64/hugeint_t, width, scale)`, `Value::DATE(y, m, d)`, `Value::TIMESTAMP(...)`, `Value(const string &)`.

#### 6. `duckdb::Appender` (`duckdb/main/appender.hpp`)
```cpp
Appender(Connection &con, const Identifier &table_name,
         const idx_t flush_memory_threshold = DConstants::INVALID_INDEX);
Appender(Connection &con, const Identifier &schema_name, const Identifier &table_name,
         const idx_t flush_memory_threshold = DConstants::INVALID_INDEX);
Appender(Connection &con, const Identifier &database_name, const Identifier &schema_name,
         const Identifier &table_name, const idx_t flush_memory_threshold = DConstants::INVALID_INDEX);
```
- Row API: `BeginRow()`, `Append<T>(val)`, `Append(const char *data, uint32_t len)`, `Append<std::nullptr_t>(nullptr)` (for SQL `NULL`), `Append<Value>(val)`, `EndRow()`, `Flush()`, `Close()`.
- Supported `Append<T>` specializations: `bool`, `int8_t..int64_t`, `uint8_t..uint64_t`, `hugeint_t`, `uhugeint_t`, `float`, `double`, `date_t`, `dtime_t`, `timestamp_t`, `interval_t`, `const char *`, `string_t`, `Value`, `std::nullptr_t`.
- **Gotcha:** There is **no** `Append<std::string>` specialization — use `appender.Append(str.data(), static_cast<uint32_t>(str.size()))` or `appender.Append<duckdb::string_t>(duckdb::string_t(str.data(), str.size()))`! And wrap runtime table names with `duckdb::Identifier(table_name)`.

---

## 5. System Offline Libraries (`zlib`, `iconv`, `sqlite3`)

All three are verified via CMake `find_package`, compilation, and live execution tests:

| Library | CMake Package / Target | Verified Path & Version | Verified Capability |
|---|---|---|---|
| **zlib** | `find_package(ZLIB REQUIRED)` -> `ZLIB::ZLIB` | macOS SDK `libz.tbd` (`/usr/lib/libz.1.dylib`), **1.2.12** (`<zlib.h>`) | Raw DEFLATE/INFLATE (`deflateInit2`/`inflateInit2` with `-MAX_WBITS`) & `crc32` for pure C++26 offline `.xlsx` (ZIP+OOXML) reader & writer. |
| **iconv** | `find_package(Iconv REQUIRED)` -> `Iconv::Iconv` | macOS SDK `libiconv.tbd` (`/usr/lib/libiconv.2.dylib`, `<iconv.h>`, `Iconv_IS_BUILT_IN=FALSE` so explicit link required) | Verified lossless roundtrip for `GB18030 <-> UTF-8`, `GBK <-> UTF-8`, and `UTF-16LE <-> UTF-8` (including CJK & `€`). |
| **SQLite3** | `find_package(SQLite3 REQUIRED)` -> `SQLite3::SQLite3` | macOS SDK `libsqlite3.tbd` (**3.43.2**, `<sqlite3.h>`); Homebrew keg-only `sqlite` **3.55.0** also installed at `/opt/homebrew/opt/sqlite` (`include/sqlite3.h`, `lib/libsqlite3.dylib`, `lib/pkgconfig/sqlite3.pc`) | Direct read-only SQLite `.db`/`.sqlite` inspection & streaming import without needing DuckDB `sqlite_scanner` extension. |
