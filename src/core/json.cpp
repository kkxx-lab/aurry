#include "core/json.hpp"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace aurry {
namespace {

const Json kNullJson{};

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src) {}

    Result<Json> parse_document() {
        skip_ws();
        AURRY_TRY(val, parse_value(0));
        skip_ws();
        if (pos_ != src_.size()) {
            return Error::make(ErrorCode::ParseError, "JSON 解析失败：末尾存在多余字符",
                               "位置 " + std::to_string(pos_));
        }
        return val;
    }

private:
    static constexpr int kMaxDepth = 256;

    void skip_ws() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    Result<Json> parse_value(int depth) {
        if (depth > kMaxDepth) {
            return Error::make(ErrorCode::ParseError, "JSON 嵌套层级超出限制");
        }
        skip_ws();
        if (pos_ >= src_.size()) {
            return Error::make(ErrorCode::ParseError, "JSON 意外结束");
        }
        char c = src_[pos_];
        if (c == 'n') return parse_literal("null", Json(nullptr));
        if (c == 't') return parse_literal("true", Json(true));
        if (c == 'f') return parse_literal("false", Json(false));
        if (c == '"') {
            AURRY_TRY(s, parse_string());
            return Json(std::move(s));
        }
        if (c == '[') return parse_array(depth + 1);
        if (c == '{') return parse_object(depth + 1);
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        return Error::make(ErrorCode::ParseError, "JSON 语法错误：非法字符",
                           std::string("位置 ") + std::to_string(pos_));
    }

    Result<Json> parse_literal(std::string_view lit, Json val) {
        if (src_.substr(pos_, lit.size()) != lit) {
            return Error::make(ErrorCode::ParseError, "JSON 字面量解析失败",
                               "位置 " + std::to_string(pos_));
        }
        pos_ += lit.size();
        return val;
    }

    Result<uint32_t> parse_hex4() {
        if (pos_ + 4 > src_.size()) {
            return Error::make(ErrorCode::ParseError, "JSON Unicode 转义不完整");
        }
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char ch = src_[pos_++];
            val <<= 4;
            if (ch >= '0' && ch <= '9') val |= static_cast<uint32_t>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') val |= static_cast<uint32_t>(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F') val |= static_cast<uint32_t>(ch - 'A' + 10);
            else return Error::make(ErrorCode::ParseError, "JSON Unicode 转义包含非法十六进制字符");
        }
        return val;
    }

    Result<std::string> parse_string() {
        if (pos_ >= src_.size() || src_[pos_] != '"') {
            return Error::make(ErrorCode::ParseError, "JSON 字符串缺少起始引号");
        }
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            unsigned char ch = static_cast<unsigned char>(src_[pos_++]);
            if (ch == '"') {
                return out;
            }
            if (ch < 0x20) {
                return Error::make(ErrorCode::ParseError, "JSON 字符串包含未转义控制字符");
            }
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (pos_ >= src_.size()) {
                return Error::make(ErrorCode::ParseError, "JSON 转义序列意外结束");
            }
            char esc = src_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    AURRY_TRY(cp, parse_hex4());
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            AURRY_TRY(low, parse_hex4());
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            } else {
                                return Error::make(ErrorCode::ParseError, "JSON 无效 UTF-16 代理对");
                            }
                        }
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return Error::make(ErrorCode::ParseError, "JSON 未知转义字符");
            }
        }
        return Error::make(ErrorCode::ParseError, "JSON 字符串未闭合");
    }

    Result<Json> parse_number() {
        size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) {
            return Error::make(ErrorCode::ParseError, "JSON 数字格式无效");
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            return Error::make(ErrorCode::ParseError, "JSON 数字格式无效");
        }

        bool is_float = false;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                return Error::make(ErrorCode::ParseError, "JSON 小数部分无效");
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                return Error::make(ErrorCode::ParseError, "JSON 指数部分无效");
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }

        std::string_view token = src_.substr(start, pos_ - start);
        if (!is_float) {
            int64_t iv = 0;
            auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), iv);
            if (ec == std::errc{} && ptr == token.data() + token.size()) {
                return Json(iv);
            }
        }
        double dv = 0.0;
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000
        std::string tmp(token);
        errno = 0;
        char* end = nullptr;
#if defined(__APPLE__)
        dv = ::strtod_l(tmp.c_str(), &end, nullptr);
#else
        dv = std::strtod(tmp.c_str(), &end);
#endif
        if (errno == ERANGE || end != tmp.c_str() + tmp.size() || !std::isfinite(dv)) {
            return Error::make(ErrorCode::ParseError, "JSON 浮点数解析失败");
        }
#else
        auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), dv);
        if (ec != std::errc{} || ptr != token.data() + token.size() || !std::isfinite(dv)) {
            return Error::make(ErrorCode::ParseError, "JSON 浮点数解析失败");
        }
#endif
        return Json(dv);
    }

    Result<Json> parse_array(int depth) {
        ++pos_; // '['
        Json::Array arr;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return Json(std::move(arr));
        }
        while (true) {
            AURRY_TRY(item, parse_value(depth));
            arr.push_back(std::move(item));
            skip_ws();
            if (pos_ >= src_.size()) {
                return Error::make(ErrorCode::ParseError, "JSON 数组未闭合");
            }
            if (src_[pos_] == ']') {
                ++pos_;
                return Json(std::move(arr));
            }
            if (src_[pos_] != ',') {
                return Error::make(ErrorCode::ParseError, "JSON 数组缺少逗号分隔符");
            }
            ++pos_;
        }
    }

    Result<Json> parse_object(int depth) {
        ++pos_; // '{'
        Json::Object obj;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return Json(std::move(obj));
        }
        while (true) {
            skip_ws();
            AURRY_TRY(key, parse_string());
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                return Error::make(ErrorCode::ParseError, "JSON 对象缺少冒号");
            }
            ++pos_;
            AURRY_TRY(val, parse_value(depth));
            // 同名键覆盖，保持首次插入位置
            bool replaced = false;
            for (auto& kv : obj) {
                if (kv.first == key) {
                    kv.second = std::move(val);
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                obj.emplace_back(std::move(key), std::move(val));
            }
            skip_ws();
            if (pos_ >= src_.size()) {
                return Error::make(ErrorCode::ParseError, "JSON 对象未闭合");
            }
            if (src_[pos_] == '}') {
                ++pos_;
                return Json(std::move(obj));
            }
            if (src_[pos_] != ',') {
                return Error::make(ErrorCode::ParseError, "JSON 对象缺少逗号分隔符");
            }
            ++pos_;
        }
    }

    std::string_view src_;
    size_t pos_ = 0;
};

void escape_json_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void dump_impl(const Json& j, std::string& out, int indent, int level) {
    switch (j.type()) {
        case Json::Type::Null:
            out += "null";
            return;
        case Json::Type::Bool:
            out += (j.as_bool() ? "true" : "false");
            return;
        case Json::Type::Int:
            out += std::to_string(j.as_int());
            return;
        case Json::Type::Double: {
            double d = j.as_double();
            if (!std::isfinite(d)) {
                out += "null";
            } else {
                char buf[64];
                auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), d);
                if (ec == std::errc{}) {
                    out.append(buf, static_cast<size_t>(ptr - buf));
                } else {
                    out += "null";
                }
            }
            return;
        }
        case Json::Type::String:
            escape_json_string(out, j.as_string());
            return;
        case Json::Type::Array: {
            const auto& arr = j.as_array();
            if (arr.empty()) {
                out += "[]";
                return;
            }
            out.push_back('[');
            for (size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (indent >= 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>((level + 1) * indent), ' ');
                }
                dump_impl(arr[i], out, indent, level + 1);
            }
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>(level * indent), ' ');
            }
            out.push_back(']');
            return;
        }
        case Json::Type::Object: {
            const auto& obj = j.as_object();
            if (obj.empty()) {
                out += "{}";
                return;
            }
            out.push_back('{');
            for (size_t i = 0; i < obj.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (indent >= 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>((level + 1) * indent), ' ');
                }
                escape_json_string(out, obj[i].first);
                out += (indent >= 0 ? ": " : ":");
                dump_impl(obj[i].second, out, indent, level + 1);
            }
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<size_t>(level * indent), ' ');
            }
            out.push_back('}');
            return;
        }
    }
}

} // namespace

Result<Json> Json::parse(std::string_view input) {
    JsonParser parser(input);
    return parser.parse_document();
}

bool Json::as_bool(bool fallback) const noexcept {
    if (auto* p = std::get_if<bool>(&value_)) return *p;
    return fallback;
}

int64_t Json::as_int(int64_t fallback) const noexcept {
    if (auto* p = std::get_if<int64_t>(&value_)) return *p;
    if (auto* p = std::get_if<double>(&value_)) return static_cast<int64_t>(*p);
    return fallback;
}

double Json::as_double(double fallback) const noexcept {
    if (auto* p = std::get_if<double>(&value_)) return *p;
    if (auto* p = std::get_if<int64_t>(&value_)) return static_cast<double>(*p);
    return fallback;
}

std::string Json::as_string(std::string_view fallback) const {
    if (auto* p = std::get_if<std::string>(&value_)) return *p;
    return std::string(fallback);
}

const Json::Array& Json::as_array() const { return std::get<Array>(value_); }
Json::Array& Json::as_array() { return std::get<Array>(value_); }
const Json::Object& Json::as_object() const { return std::get<Object>(value_); }
Json::Object& Json::as_object() { return std::get<Object>(value_); }

bool Json::contains(std::string_view key) const { return find(key) != nullptr; }

const Json* Json::find(std::string_view key) const {
    if (!is_object()) return nullptr;
    for (const auto& kv : as_object()) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

Json* Json::find(std::string_view key) {
    if (!is_object()) return nullptr;
    for (auto& kv : as_object()) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

const Json& Json::at_or_null(std::string_view key) const {
    const Json* p = find(key);
    return p ? *p : kNullJson;
}

Json& Json::operator[](std::string_view key) {
    if (!is_object()) {
        value_ = Object{};
    }
    if (Json* existing = find(key)) {
        return *existing;
    }
    auto& obj = as_object();
    obj.emplace_back(std::string(key), Json{});
    return obj.back().second;
}

void Json::set(std::string key, Json val) {
    (*this)[key] = std::move(val);
}

void Json::push_back(Json val) {
    if (!is_array()) {
        value_ = Array{};
    }
    as_array().push_back(std::move(val));
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_impl(*this, out, indent, 0);
    return out;
}

} // namespace aurry
