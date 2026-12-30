#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [[ -n "${1:-}" ]]; then
    SRC_ROOT="${1}"
else
    DEFAULT_ROOT="$(git -C "${SCRIPT_DIR}" rev-parse --show-toplevel 2>/dev/null || true)"
    if [[ -z "${DEFAULT_ROOT}" ]]; then
        DEFAULT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
    fi
    SRC_ROOT="${DEFAULT_ROOT}"
fi
BUILD_DIR="${2:-${SRC_ROOT}/build}"
SRC_DIR="${SRC_ROOT}/src"
BINARY="${BUILD_DIR}/aurry"

FAIL=0

pass() { echo "[PASS] $1"; }
fail() { echo "[FAIL] $1" >&2; FAIL=1; }

echo "=== Aurry 静态与二进制合规审计 ==="
echo "源码目录: ${SRC_DIR}"
echo "构建目录: ${BUILD_DIR}"

if [[ ! -d "${SRC_DIR}" ]]; then
    fail "找不到源码目录: ${SRC_DIR}"
    exit 1
fi

# ----------------------------------------------------------------------------
# 1. 严格通用性审查：src/ 中禁止出现任何特定审计事项、垂直领域模板或行业专有词
# ----------------------------------------------------------------------------
AUDIT_PATTERN='审计事项|审计底稿|审计模板|审计准则|审计程序|审计疑点|抽凭|穿行测试|舞弊|函证|内部控制|会计科目|科目余额表|序时账|总账|明细账|凭证号|借方发生额|贷方发生额|本福特|benford|audit_template|audit_matter|audit_rule|audit_program'
if HITS=$(grep -rnEi "${AUDIT_PATTERN}" "${SRC_DIR}" 2>/dev/null); then
    fail "在 src/ 中检测到非通用特定业务/审计术语:\n${HITS}"
else
    pass "通用性审查通过：src/ 零特定审计事项与垂直领域模板"
fi

# ----------------------------------------------------------------------------
# 2. 100% 离线气隙审查：src/ 中禁止网络库、HTTP 请求或 DuckDB INSTALL 调用
# ----------------------------------------------------------------------------
NET_PATTERN='httpfs|libcurl|curl_easy|QNetworkAccessManager|QNetworkRequest|QNetworkReply|QTcpSocket|QUdpSocket|QSslSocket|INSTALL[[:space:]]+[a-zA-Z_]|LOAD[[:space:]]+httpfs'
if HITS=$(grep -rnE "${NET_PATTERN}" "${SRC_DIR}" 2>/dev/null); then
    fail "在 src/ 中检测到禁用网络/扩展安装调用:\n${HITS}"
else
    pass "离线气隙审查通过：src/ 零 httpfs / curl / QNetwork / DuckDB INSTALL 调用"
fi

# 检查是否包含非 OOXML 命名空间的 http:// 或 https:// 字符串
if URL_HITS=$(grep -rnE 'https?://' "${SRC_DIR}" 2>/dev/null | grep -vE 'schemas\.openxmlformats\.org|schemas\.microsoft\.com|purl\.org/dc|www\.w3\.org' || true); then
    if [[ -n "${URL_HITS}" ]]; then
        fail "在 src/ 中检测到非 XML 命名空间的外部 URL:\n${URL_HITS}"
    else
        pass "外部 URL 审查通过（仅存在 ECMA-376 OOXML 静态命名空间 URI）"
    fi
else
    pass "外部 URL 审查通过"
fi

# ----------------------------------------------------------------------------
# 3. 确认可执行文件存在且可执行
# ----------------------------------------------------------------------------
if [[ ! -x "${BINARY}" ]]; then
    fail "未找到可执行的 aurry 主程序: ${BINARY}"
else
    pass "主程序二进制存在且可执行: ${BINARY}"
fi

# ----------------------------------------------------------------------------
# 4. macOS otool -L 动态链接白名单审计（零 Python / 零 WebEngine / 零网络依赖）
# ----------------------------------------------------------------------------
if [[ -x "${BINARY}" ]] && command -v otool >/dev/null 2>&1; then
    OTOOL_OUT=$(otool -L "${BINARY}")
    echo "--- otool -L ${BINARY} ---"
    echo "${OTOOL_OUT}"

    # 禁止出现 Python / WebEngine / QtNetwork / libcurl
    if BAD_DEPS=$(echo "${OTOOL_OUT}" | tail -n +2 | grep -iE 'python|webengine|webview|qtnetwork|libcurl|node|v8' || true); then
        if [[ -n "${BAD_DEPS}" ]]; then
            fail "检测到禁止链接的依赖库:\n${BAD_DEPS}"
        else
            pass "零 Python / 零 WebEngine / 零 QtNetwork / 零 libcurl 动态链接"
        fi
    fi

    # 逐行校验链接白名单：仅允许 macOS 系统库、Qt6 核心/GUI/Widgets/Concurrent/Svg（@rpath 或 Homebrew）、DuckDB、zlib、iconv、sqlite3
    ALLOWED_RE='^(/System/Library/|/usr/lib/|(@rpath/|(/opt/homebrew|/usr/local)/(opt/qt[^/]*/lib/|Cellar/qt[^/]*/[^/]+/lib/|lib/))(QtCore|QtGui|QtWidgets|QtConcurrent|QtSvg|QtSvgWidgets)\.framework(/|$)|.*/libduckdb[^[:space:]]*\.dylib|.*/libz[^[:space:]]*\.dylib|.*/libiconv[^[:space:]]*\.dylib|.*/libsqlite3[^[:space:]]*\.dylib)'
    UNEXPECTED=""
    while IFS= read -r line; do
        dep=$(echo "${line}" | awk '{print $1}')
        [[ -z "${dep}" ]] && continue
        if ! echo "${dep}" | grep -Eq "${ALLOWED_RE}"; then
            UNEXPECTED="${UNEXPECTED}\n  ${dep}"
        fi
    done < <(echo "${OTOOL_OUT}" | tail -n +2)

    if [[ -n "${UNEXPECTED}" ]]; then
        fail "otool -L 包含白名单之外的动态库:${UNEXPECTED}"
    else
        pass "otool -L 动态链接白名单全部合法（原生 macOS + Qt6 + DuckDB + zlib/iconv/sqlite3）"
    fi
fi

if [[ "${FAIL}" -ne 0 ]]; then
    echo "=== 合规审计未通过 ===" >&2
    exit 1
fi

echo "=== 合规审计 100% 通过 ==="
exit 0
