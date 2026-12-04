#include "astral/editor_core/scene_serializer.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace astral::editor_core {

namespace {

[[nodiscard]] std::string escape_pointer_token(std::string_view tok) {
    std::string out;
    out.reserve(tok.size());
    for (char c : tok) {
        if (c == '~') {
            out += "~0";
        } else if (c == '/') {
            out += "~1";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

[[nodiscard]] core::Result<std::vector<std::string>> parse_json_pointer(std::string_view ptr) {
    std::vector<std::string> tokens;
    if (ptr.empty()) {
        return tokens;
    }
    if (ptr[0] != '/') {
        return core::Error::make(core::ErrorCode::ParseError, "JSON Pointer must start with '/'");
    }
    size_t pos = 1U;
    while (pos <= ptr.size()) {
        const size_t slash = ptr.find('/', pos);
        const std::string_view raw =
            slash == std::string_view::npos ? ptr.substr(pos) : ptr.substr(pos, slash - pos);
        std::string decoded;
        decoded.reserve(raw.size());
        for (size_t i = 0U; i < raw.size(); ++i) {
            if (raw[i] == '~') {
                if (i + 1U >= raw.size()) {
                    return core::Error::make(core::ErrorCode::ParseError,
                                             "Dangling '~' in JSON Pointer");
                }
                if (raw[i + 1U] == '0') {
                    decoded.push_back('~');
                } else if (raw[i + 1U] == '1') {
                    decoded.push_back('/');
                } else {
                    return core::Error::make(core::ErrorCode::ParseError,
                                             "Invalid escape sequence in JSON Pointer");
                }
                ++i;
            } else {
                decoded.push_back(raw[i]);
            }
        }
        tokens.push_back(std::move(decoded));
        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1U;
    }
    return tokens;
}

void push_patch_op(core::JsonValue::Array& ops, std::string_view op, std::string_view path,
                   const core::JsonValue* val = nullptr) {
    core::JsonValue::Object o;
    o.emplace("op", core::JsonValue(op));
    o.emplace("path", core::JsonValue(path));
    if (val) {
        o.emplace("value", *val);
    }
    ops.emplace_back(std::move(o));
}

void diff_json_impl(const core::JsonValue& before, const core::JsonValue& after,
                    const std::string& path, core::JsonValue::Array& ops) {
    if (before == after) {
        return;
    }
    if (before.is_object() && after.is_object()) {
        const auto& bo = *before.as_object();
        const auto& ao = *after.as_object();
        for (const auto& [k, _] : bo) {
            if (ao.find(k) == ao.end()) {
                push_patch_op(ops, "remove", path + "/" + escape_pointer_token(k));
            }
        }
        for (const auto& [k, av] : ao) {
            const std::string child = path + "/" + escape_pointer_token(k);
            const auto it = bo.find(k);
            if (it == bo.end()) {
                push_patch_op(ops, "add", child, &av);
            } else {
                diff_json_impl(it->second, av, child, ops);
            }
        }
        return;
    }
    if (before.is_array() && after.is_array()) {
        const auto& ba = *before.as_array();
        const auto& aa = *after.as_array();
        const size_t min_len = std::min(ba.size(), aa.size());
        for (size_t i = 0U; i < min_len; ++i) {
            diff_json_impl(ba[i], aa[i], path + "/" + std::to_string(i), ops);
        }
        for (size_t i = min_len; i < aa.size(); ++i) {
            push_patch_op(ops, "add", path + "/" + std::to_string(i), &aa[i]);
        }
        for (size_t i = ba.size(); i > min_len; --i) {
            push_patch_op(ops, "remove", path + "/" + std::to_string(i - 1U));
        }
        return;
    }
    push_patch_op(ops, "replace", path, &after);
}

[[nodiscard]] core::Result<size_t> parse_array_index(std::string_view tok, size_t max_inclusive) {
    if (tok.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Empty array index token");
    }
    if (tok.size() > 1U && tok[0] == '0') {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Leading zeroes are disallowed in RFC 6901 array indices");
    }
    for (char c : tok) {
        if (c < '0' || c > '9') {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid character in array index");
        }
    }
    size_t idx = 0U;
    const auto [p, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), idx);
    if (ec != std::errc{} || p != tok.data() + tok.size() || idx > max_inclusive) {
        return core::Error::make(core::ErrorCode::OutOfRange, "Invalid JSON array index");
    }
    return idx;
}

[[nodiscard]] core::Result<core::JsonValue*> navigate_parent(core::JsonValue& doc,
                                                             std::span<const std::string> tokens) {
    core::JsonValue* cur = &doc;
    for (size_t i = 0U; i + 1U < tokens.size(); ++i) {
        const std::string& tok = tokens[i];
        if (auto* obj = cur->as_object()) {
            const auto it = obj->find(tok);
            if (it == obj->end()) {
                return core::Error::make(core::ErrorCode::NotFound,
                                         "Missing JSON object key: " + tok);
            }
            cur = &it->second;
        } else if (auto* arr = cur->as_array()) {
            if (arr->empty()) {
                return core::Error::make(core::ErrorCode::OutOfRange, "Empty array in path");
            }
            auto idx = parse_array_index(tok, arr->size() - 1U);
            if (!idx) {
                return idx.error();
            }
            cur = &(*arr)[idx.value()];
        } else {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Cannot traverse primitive JSON value");
        }
    }
    return cur;
}

[[nodiscard]] bool i64_equals_f64(int64_t iv, double dv) noexcept {
    if (!std::isfinite(dv)) {
        return false;
    }
    double intpart = 0.0;
    if (std::modf(dv, &intpart) != 0.0) {
        return false;
    }
    constexpr double kMinI64 = -9223372036854775808.0;
    constexpr double kMaxExclusiveI64 = 9223372036854775808.0;
    if (intpart < kMinI64 || intpart >= kMaxExclusiveI64) {
        return false;
    }
    return static_cast<int64_t>(intpart) == iv;
}

[[nodiscard]] bool json_equal_rfc8259(const core::JsonValue& a, const core::JsonValue& b) noexcept {
    if (a.is_null() || b.is_null()) {
        return a.is_null() && b.is_null();
    }
    if (a.is_bool() || b.is_bool()) {
        return a.is_bool() && b.is_bool() && a.as_bool() == b.as_bool();
    }
    if (a.is_number() || b.is_number()) {
        if (!a.is_number() || !b.is_number()) {
            return false;
        }
        if (a.is_int() && b.is_int()) {
            return a.as_int() == b.as_int();
        }
        if (a.is_int()) {
            return i64_equals_f64(a.as_int(), b.as_double());
        }
        if (b.is_int()) {
            return i64_equals_f64(b.as_int(), a.as_double());
        }
        const double da = a.as_double();
        const double db = b.as_double();
        return !std::isnan(da) && !std::isnan(db) && da == db;
    }
    if (a.is_string() || b.is_string()) {
        return a.is_string() && b.is_string() && a.as_string() == b.as_string();
    }
    if (a.is_array() || b.is_array()) {
        if (!a.is_array() || !b.is_array()) {
            return false;
        }
        const auto& aa = *a.as_array();
        const auto& ba = *b.as_array();
        if (aa.size() != ba.size()) {
            return false;
        }
        for (size_t i = 0U; i < aa.size(); ++i) {
            if (!json_equal_rfc8259(aa[i], ba[i])) {
                return false;
            }
        }
        return true;
    }
    if (!a.is_object() || !b.is_object()) {
        return false;
    }
    const auto& ao = *a.as_object();
    const auto& bo = *b.as_object();
    if (ao.size() != bo.size()) {
        return false;
    }
    for (const auto& [k, av] : ao) {
        const auto it = bo.find(k);
        if (it == bo.end() || !json_equal_rfc8259(av, it->second)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] core::Result<void> apply_array_patch_op(core::JsonValue::Array& arr,
                                                      std::string_view op, std::string_view leaf,
                                                      const core::JsonValue* val_v) {
    if (op == "add") {
        if (!val_v) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Missing 'value'");
        }
        size_t ins = arr.size();
        if (leaf != "-") {
            auto idx = parse_array_index(leaf, arr.size());
            if (!idx) {
                return idx.error();
            }
            ins = idx.value();
        }
        arr.insert(arr.begin() + static_cast<ptrdiff_t>(ins), *val_v);
        return core::Result<void>::success();
    }
    if (op == "remove" || op == "replace" || op == "test") {
        if (arr.empty()) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Empty array target");
        }
        auto idx = parse_array_index(leaf, arr.size() - 1U);
        if (!idx) {
            return idx.error();
        }
        if (op == "remove") {
            arr.erase(arr.begin() + static_cast<ptrdiff_t>(idx.value()));
        } else if (op == "test") {
            if (!val_v || !json_equal_rfc8259(arr[idx.value()], *val_v)) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "RFC 6902 test op mismatch");
            }
        } else {
            if (!val_v) {
                return core::Error::make(core::ErrorCode::InvalidArgument, "Missing value");
            }
            arr[idx.value()] = *val_v;
        }
        return core::Result<void>::success();
    }
    return core::Error::make(core::ErrorCode::Unsupported, "Unsupported RFC 6902 op");
}

[[nodiscard]] core::Result<void> apply_root_patch_op(core::JsonValue& doc, std::string_view op,
                                                     const core::JsonValue* val_v) {
    if (op == "add" || op == "replace") {
        if (!val_v) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Missing 'value'");
        }
        doc = *val_v;
        return core::Result<void>::success();
    }
    if (op == "test") {
        if (!val_v || !json_equal_rfc8259(doc, *val_v)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "RFC 6902 root test op mismatch");
        }
        return core::Result<void>::success();
    }
    if (op == "remove") {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot remove root JSON document");
    }
    return core::Error::make(core::ErrorCode::Unsupported, "Unsupported RFC 6902 op");
}

[[nodiscard]] core::Result<core::JsonValue>
read_value_at_tokens(const core::JsonValue& doc, std::span<const std::string> tokens) {
    const core::JsonValue* cur = &doc;
    for (const std::string& tok : tokens) {
        if (const auto* obj = cur->as_object()) {
            const auto it = obj->find(tok);
            if (it == obj->end()) {
                return core::Error::make(core::ErrorCode::NotFound,
                                         "Missing JSON object key: " + tok);
            }
            cur = &it->second;
        } else if (const auto* arr = cur->as_array()) {
            if (arr->empty()) {
                return core::Error::make(core::ErrorCode::OutOfRange, "Empty array in path");
            }
            auto idx = parse_array_index(tok, arr->size() - 1U);
            if (!idx) {
                return idx.error();
            }
            cur = &(*arr)[idx.value()];
        } else {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Cannot traverse primitive JSON value");
        }
    }
    return *cur;
}

[[nodiscard]] bool is_proper_prefix(std::span<const std::string> a,
                                    std::span<const std::string> b) noexcept {
    if (a.size() >= b.size()) {
        return false;
    }
    for (size_t i = 0U; i < a.size(); ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] core::Result<void> apply_single_patch_op(core::JsonValue& doc,
                                                       const core::JsonValue& entry);

[[nodiscard]] core::Result<void> apply_from_patch_op(core::JsonValue& doc, std::string_view op,
                                                     const core::JsonValue& from_val,
                                                     const core::JsonValue& path_val) {
    if (!from_val.is_string()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "RFC 6902 move/copy requires 'from' string");
    }
    auto from_toks = parse_json_pointer(from_val.as_string());
    auto to_toks = parse_json_pointer(path_val.as_string());
    if (!from_toks) {
        return from_toks.error();
    }
    if (!to_toks) {
        return to_toks.error();
    }
    if (op == "move" && is_proper_prefix(from_toks.value(), to_toks.value())) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "RFC 6902 move cannot target child of 'from'");
    }
    auto fetched = read_value_at_tokens(doc, from_toks.value());
    if (!fetched) {
        return fetched.error();
    }
    if (op == "move") {
        if (from_toks.value() == to_toks.value()) {
            return core::Result<void>::success();
        }
        core::JsonValue::Object rm_op;
        rm_op.emplace("op", core::JsonValue("remove"));
        rm_op.emplace("path", from_val);
        if (auto r = apply_single_patch_op(doc, core::JsonValue(std::move(rm_op))); !r) {
            return r.error();
        }
    }
    core::JsonValue::Object add_op;
    add_op.emplace("op", core::JsonValue("add"));
    add_op.emplace("path", path_val);
    add_op.emplace("value", std::move(fetched.value()));
    return apply_single_patch_op(doc, core::JsonValue(std::move(add_op)));
}

[[nodiscard]] core::Result<void> apply_single_patch_op(core::JsonValue& doc,
                                                       const core::JsonValue& entry) {
    const auto* op_v = entry.find("op");
    const auto* path_v = entry.find("path");
    if (!op_v || !op_v->is_string() || !path_v || !path_v->is_string()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Patch op requires 'op' and 'path' strings");
    }
    const std::string_view op = op_v->as_string();
    const std::string_view pstr = path_v->as_string();
    const auto* val_v = entry.find("value");
    if (op == "move" || op == "copy") {
        const auto* from_v = entry.find("from");
        if (!from_v) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "RFC 6902 move/copy requires 'from'");
        }
        return apply_from_patch_op(doc, op, *from_v, *path_v);
    }
    if (pstr.empty()) {
        return apply_root_patch_op(doc, op, val_v);
    }
    auto toks_res = parse_json_pointer(pstr);
    if (!toks_res) {
        return toks_res.error();
    }
    const auto& toks = toks_res.value();
    auto parent_res = navigate_parent(doc, toks);
    if (!parent_res) {
        return parent_res.error();
    }
    core::JsonValue* parent = parent_res.value();
    const std::string& leaf = toks.back();

    if (auto* obj = parent->as_object()) {
        if (op == "remove") {
            return obj->erase(leaf) > 0U
                       ? core::Result<void>::success()
                       : core::Error::make(core::ErrorCode::NotFound, "Missing key to remove");
        }
        if (op == "test") {
            const auto it = obj->find(leaf);
            if (!val_v || it == obj->end() || !json_equal_rfc8259(it->second, *val_v)) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "RFC 6902 object test op mismatch");
            }
            return core::Result<void>::success();
        }
        if (op == "add" || op == "replace") {
            if (!val_v || (op == "replace" && obj->find(leaf) == obj->end())) {
                return core::Error::make(core::ErrorCode::NotFound, "Invalid replace/add op");
            }
            obj->insert_or_assign(leaf, *val_v);
            return core::Result<void>::success();
        }
        return core::Error::make(core::ErrorCode::Unsupported, "Unsupported RFC 6902 op");
    }
    if (auto* arr = parent->as_array()) {
        return apply_array_patch_op(*arr, op, leaf, val_v);
    }
    return core::Error::make(core::ErrorCode::InvalidArgument,
                             "Parent target is neither object nor array");
}

} // namespace

core::JsonValue compute_rfc6902_diff(const core::JsonValue& before, const core::JsonValue& after) {
    core::JsonValue::Array ops;
    diff_json_impl(before, after, "", ops);
    return core::JsonValue(std::move(ops));
}

core::Result<core::JsonValue> apply_rfc6902_diff(const core::JsonValue& base,
                                                 const core::JsonValue& patch) {
    if (!patch.is_array()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "RFC 6902 patch must be array");
    }
    core::JsonValue doc = base;
    for (const core::JsonValue& entry : *patch.as_array()) {
        if (auto r = apply_single_patch_op(doc, entry); !r) {
            return r.error();
        }
    }
    return doc;
}

} // namespace astral::editor_core
