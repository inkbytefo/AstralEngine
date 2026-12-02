#include "astral/core/visitor.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>

namespace astral::core {

double JsonValue::as_double(double fallback) const noexcept {
    if (const auto* d = std::get_if<double>(&data)) {
        return *d;
    }
    if (const auto* i = std::get_if<int64_t>(&data)) {
        return static_cast<double>(*i);
    }
    return fallback;
}

int64_t JsonValue::as_int(int64_t fallback) const noexcept {
    if (const auto* i = std::get_if<int64_t>(&data)) {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&data)) {
        if (!std::isfinite(*d)) {
            return fallback;
        }
        // Range-check safely before float->int64 conversion (avoids UB per [conv.fpint]/1).
        constexpr double kMinI64 = -9223372036854775808.0;
        constexpr double kMaxI64Exclusive = 9223372036854775808.0;
        if (*d < kMinI64 || *d >= kMaxI64Exclusive) {
            return fallback;
        }
        return static_cast<int64_t>(*d);
    }
    return fallback;
}

bool JsonValue::as_bool(bool fallback) const noexcept {
    if (const auto* b = std::get_if<bool>(&data)) {
        return *b;
    }
    return fallback;
}

std::string_view JsonValue::as_string(std::string_view fallback) const noexcept {
    if (const auto* s = std::get_if<std::string>(&data)) {
        return *s;
    }
    return fallback;
}

const JsonValue* JsonValue::find(std::string_view key) const noexcept {
    const auto* obj = as_object();
    if (!obj) {
        return nullptr;
    }
    const auto it = obj->find(key);
    return it != obj->end() ? &it->second : nullptr;
}

namespace {

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0x10FFFFU) {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

class JsonParser {
public:
    explicit JsonParser(std::string_view src) noexcept : src_(src) {}

    Result<JsonValue> parse_root() {
        skip_ws();
        auto val = parse_value(0);
        if (!val) {
            return val;
        }
        skip_ws();
        if (pos_ != src_.size()) {
            return Error::make(ErrorCode::ParseError, "Trailing characters after JSON root");
        }
        return val;
    }

private:
    static constexpr int kMaxDepth = 128;

    void skip_ws() noexcept {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    Result<JsonValue> parse_value(int depth) {
        if (depth > kMaxDepth) {
            return Error::make(ErrorCode::ParseError, "JSON nesting exceeds maximum depth");
        }
        skip_ws();
        if (pos_ >= src_.size()) {
            return Error::make(ErrorCode::ParseError, "Unexpected end of JSON input");
        }
        const char c = src_[pos_];
        if (c == '{') {
            return parse_object(depth + 1);
        }
        if (c == '[') {
            return parse_array(depth + 1);
        }
        if (c == '"') {
            auto s = parse_string();
            return s ? Result<JsonValue>(std::move(s.value())) : Result<JsonValue>(s.error());
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            return JsonValue(true);
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            return JsonValue(false);
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return JsonValue(nullptr);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number();
        }
        return Error::make(ErrorCode::ParseError, "Unexpected token in JSON");
    }

    bool parse_hex4(uint16_t& out) noexcept {
        if (pos_ + 4U > src_.size()) {
            return false;
        }
        uint16_t val = 0;
        for (size_t k = 0; k < 4U; ++k) {
            const char c = src_[pos_ + k];
            uint16_t d = 0;
            if (c >= '0' && c <= '9') {
                d = static_cast<uint16_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                d = static_cast<uint16_t>(10 + (c - 'a'));
            } else if (c >= 'A' && c <= 'F') {
                d = static_cast<uint16_t>(10 + (c - 'A'));
            } else {
                return false;
            }
            val = static_cast<uint16_t>((val << 4U) | d);
        }
        pos_ += 4U;
        out = val;
        return true;
    }

    Result<void> parse_unicode_escape(std::string& out) {
        uint16_t hi = 0;
        if (!parse_hex4(hi)) {
            return Error::make(ErrorCode::ParseError, "Invalid \\uXXXX escape");
        }
        uint32_t cp = hi;
        if (hi >= 0xD800U && hi <= 0xDBFFU) {
            if (pos_ + 2U > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1U] != 'u') {
                return Error::make(ErrorCode::ParseError, "Missing low surrogate in JSON string");
            }
            pos_ += 2U;
            uint16_t lo = 0;
            if (!parse_hex4(lo) || lo < 0xDC00U || lo > 0xDFFFU) {
                return Error::make(ErrorCode::ParseError, "Invalid low surrogate in JSON string");
            }
            cp = 0x10000U + ((static_cast<uint32_t>(hi - 0xD800U) << 10U) |
                             static_cast<uint32_t>(lo - 0xDC00U));
        } else if (hi >= 0xDC00U && hi <= 0xDFFFU) {
            return Error::make(ErrorCode::ParseError, "Unpaired low surrogate in JSON string");
        }
        append_utf8(out, cp);
        return Result<void>::success();
    }

    Result<std::string> parse_string() {
        if (pos_ >= src_.size() || src_[pos_] != '"') {
            return Error::make(ErrorCode::ParseError, "Expected '\"'");
        }
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') {
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20U) {
                return Error::make(ErrorCode::ParseError, "Unescaped control char in JSON string");
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    return Error::make(ErrorCode::ParseError, "Incomplete escape in JSON string");
                }
                const char esc = src_[pos_++];
                switch (esc) {
                case '"':
                case '\\':
                case '/':
                    out.push_back(esc);
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    auto ures = parse_unicode_escape(out);
                    if (!ures) {
                        return ures.error();
                    }
                    break;
                }
                default:
                    return Error::make(ErrorCode::ParseError, "Unsupported JSON escape sequence");
                }
            } else {
                out.push_back(c);
            }
        }
        return Error::make(ErrorCode::ParseError, "Unterminated JSON string");
    }

    // Strict RFC 8259 number parser using locale-independent std::from_chars.
    Result<JsonValue> parse_number() {
        const size_t start = pos_;
        bool is_float = false;
        if (src_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= src_.size()) {
            return Error::make(ErrorCode::ParseError, "Incomplete JSON number");
        }
        if (src_[pos_] == '0') {
            ++pos_;
            if (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
                return Error::make(ErrorCode::ParseError, "Leading zero in JSON number");
            }
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
                ++pos_;
            }
        } else {
            return Error::make(ErrorCode::ParseError, "Invalid JSON number");
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            is_float = true;
            ++pos_;
            const size_t frac_start = pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
                ++pos_;
            }
            if (pos_ == frac_start) {
                return Error::make(ErrorCode::ParseError,
                                   "Missing fractional digits in JSON number");
            }
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
                ++pos_;
            }
            const size_t exp_start = pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
                ++pos_;
            }
            if (pos_ == exp_start) {
                return Error::make(ErrorCode::ParseError, "Missing exponent digits in JSON number");
            }
        }
        const std::string_view token = src_.substr(start, pos_ - start);
        if (!is_float) {
            int64_t ival = 0;
            const auto res = std::from_chars(token.data(), token.data() + token.size(), ival);
            if (res.ec == std::errc{} && res.ptr == token.data() + token.size()) {
                return JsonValue(ival);
            }
        }
        double dval = 0.0;
        const auto res = std::from_chars(token.data(), token.data() + token.size(), dval);
        if (res.ec != std::errc{} || res.ptr != token.data() + token.size() ||
            !std::isfinite(dval)) {
            return Error::make(ErrorCode::ParseError, "Invalid JSON floating-point number");
        }
        return JsonValue(dval);
    }

    Result<JsonValue> parse_array(int depth) {
        ++pos_;
        JsonValue::Array arr;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return JsonValue(std::move(arr));
        }
        while (pos_ < src_.size()) {
            auto elem = parse_value(depth);
            if (!elem) {
                return elem;
            }
            arr.push_back(std::move(elem.value()));
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return JsonValue(std::move(arr));
            }
            return Error::make(ErrorCode::ParseError, "Expected ',' or ']' in JSON array");
        }
        return Error::make(ErrorCode::ParseError, "Unterminated JSON array");
    }

    Result<JsonValue> parse_object(int depth) {
        ++pos_;
        JsonValue::Object obj;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return JsonValue(std::move(obj));
        }
        while (pos_ < src_.size()) {
            skip_ws();
            auto key = parse_string();
            if (!key) {
                return key.error();
            }
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                return Error::make(ErrorCode::ParseError, "Expected ':' in JSON object");
            }
            ++pos_;
            auto val = parse_value(depth);
            if (!val) {
                return val;
            }
            obj.insert_or_assign(std::move(key.value()), std::move(val.value()));
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return JsonValue(std::move(obj));
            }
            return Error::make(ErrorCode::ParseError, "Expected ',' or '}' in JSON object");
        }
        return Error::make(ErrorCode::ParseError, "Unterminated JSON object");
    }

    std::string_view src_;
    size_t pos_ = 0;
};

void escape_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (u < 0x20U) {
                std::array<char, 7> esc{};
                std::snprintf(esc.data(), esc.size(), "\\u%04x", static_cast<unsigned>(u));
                out += esc.data();
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back('"');
}

void dump_double(std::string& out, double d) {
    if (!std::isfinite(d)) {
        out += "null";
        return;
    }
    std::array<char, 64> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), d);
    if (res.ec == std::errc{}) {
        out.append(buf.data(), static_cast<size_t>(res.ptr - buf.data()));
    } else {
        out += "0";
    }
}

void dump_impl(const JsonValue& v, std::string& out, bool pretty, int indent) {
    auto newline = [&]() {
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<size_t>(indent) * 2U, ' ');
        }
    };
    if (v.is_null()) {
        out += "null";
    } else if (v.is_bool()) {
        out += v.as_bool() ? "true" : "false";
    } else if (v.is_int()) {
        out += std::to_string(v.as_int());
    } else if (v.is_number()) {
        dump_double(out, v.as_double());
    } else if (v.is_string()) {
        escape_string(out, v.as_string());
    } else if (const auto* arr = v.as_array()) {
        out.push_back('[');
        for (size_t i = 0; i < arr->size(); ++i) {
            if (i > 0U) {
                out.push_back(',');
                if (pretty) {
                    out.push_back(' ');
                }
            }
            dump_impl((*arr)[i], out, pretty, indent + 1);
        }
        out.push_back(']');
    } else if (const auto* obj = v.as_object()) {
        out.push_back('{');
        bool first = true;
        for (const auto& [k, child] : *obj) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>(indent + 1) * 2U, ' ');
            }
            escape_string(out, k);
            out += pretty ? ": " : ":";
            dump_impl(child, out, pretty, indent + 1);
        }
        if (!obj->empty()) {
            newline();
        }
        out.push_back('}');
    }
}

} // namespace

Result<JsonValue> parse_json(std::string_view text) {
    JsonParser parser(text);
    return parser.parse_root();
}

std::string dump_json(const JsonValue& value, bool pretty) {
    std::string out;
    dump_impl(value, out, pretty, 0);
    return out;
}

} // namespace astral::core
