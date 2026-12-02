#include "reflection_parser.hpp"

#include "astral/core/visitor.hpp"

#include <algorithm>
#include <unordered_set>

namespace astral::shader::detail {

namespace {

[[nodiscard]] uint32_t read_u32_field(const core::JsonValue* obj, std::string_view key,
                                      uint32_t fallback = 0U) noexcept {
    if (!obj) {
        return fallback;
    }
    if (const auto* v = obj->find(key); v && v->is_number()) {
        return static_cast<uint32_t>(std::max<int64_t>(0, v->as_int(0)));
    }
    return fallback;
}

[[nodiscard]] uint32_t extract_uniform_size(const core::JsonValue* obj) noexcept {
    if (!obj) {
        return 0U;
    }
    if (const auto* binding = obj->find("binding")) {
        if (const uint32_t sz = read_u32_field(binding, "size", 0U); sz > 0U) {
            return sz;
        }
    }
    if (const auto* evl = obj->find("elementVarLayout")) {
        if (const uint32_t sz = extract_uniform_size(evl); sz > 0U) {
            return sz;
        }
    }
    if (const auto* type = obj->find("type")) {
        if (const uint32_t sz = extract_uniform_size(type); sz > 0U) {
            return sz;
        }
    }
    if (const auto* et = obj->find("elementType")) {
        if (const uint32_t sz = extract_uniform_size(et); sz > 0U) {
            return sz;
        }
    }
    if (const auto* sizes = obj->find("sizes"); sizes && sizes->as_array()) {
        for (const auto& entry : *sizes->as_array()) {
            const auto* k = entry.find("kind");
            if (!k || k->as_string() == "uniform") {
                if (const uint32_t val = read_u32_field(&entry, "value", 0U); val > 0U) {
                    return val;
                }
            }
        }
    }
    return 0U;
}

[[nodiscard]] std::string extract_resource_kind(const core::JsonValue& type) {
    const core::JsonValue* inner = &type;
    if (const auto* k = type.find("kind"); k && k->as_string() == "array") {
        if (const auto* et = type.find("elementType")) {
            inner = et;
        }
    }
    std::string base = "unknown";
    if (const auto* shape = inner->find("baseShape"); shape && shape->is_string()) {
        base = std::string(shape->as_string());
    } else if (const auto* kind = inner->find("kind"); kind && kind->is_string()) {
        base = std::string(kind->as_string());
    }
    if (const auto* acc = inner->find("access"); acc && acc->as_string() == "readWrite") {
        return "rw_" + base;
    }
    return base;
}

[[nodiscard]] uint32_t extract_resource_count(const core::JsonValue& type) noexcept {
    if (const auto* k = type.find("kind"); k && k->as_string() == "array") {
        return read_u32_field(&type, "elementCount", 0U);
    }
    return 1U;
}

void collect_var_layout(const core::JsonValue& node, const std::string& prefix, uint32_t base_set,
                        uint32_t base_binding, ShaderReflection& out);

void collect_struct_fields(const core::JsonValue& type, const std::string& prefix,
                           uint32_t base_set, uint32_t base_binding, ShaderReflection& out) {
    const auto* fields = type.find("fields");
    if (!fields || !fields->as_array()) {
        return;
    }
    for (const auto& f : *fields->as_array()) {
        collect_var_layout(f, prefix, base_set, base_binding, out);
    }
}

void collect_parameter_block(const core::JsonValue& node, const std::string& full_name,
                             uint32_t block_set, ShaderReflection& out) {
    const auto* type = node.find("type");
    if (!type) {
        return;
    }
    if (const auto* cvl = type->find("containerVarLayout")) {
        if (const auto* binds = cvl->find("bindings"); binds && binds->as_array()) {
            for (const auto& b : *binds->as_array()) {
                if (const auto* bk = b.find("kind");
                    bk && bk->as_string() == "descriptorTableSlot") {
                    out.bindings.push_back(ShaderBindingReflection{
                        .name = full_name + ".uniforms",
                        .set = block_set + read_u32_field(&b, "space", 0U),
                        .binding = read_u32_field(&b, "index", 0U),
                        .count = 1U,
                        .kind = "constantBuffer",
                    });
                }
            }
        }
    }
    if (const auto* evl = type->find("elementVarLayout")) {
        if (const auto* et = evl->find("type")) {
            collect_struct_fields(*et, full_name, block_set, 0U, out);
        }
    }
}

void collect_var_layout(const core::JsonValue& node, const std::string& prefix, uint32_t base_set,
                        uint32_t base_binding, ShaderReflection& out) {
    const auto* binding = node.find("binding");
    const auto* type = node.find("type");
    const auto* nm = node.find("name");
    const std::string local_name = (nm && nm->is_string()) ? std::string(nm->as_string()) : "";
    const std::string full_name =
        prefix.empty() ? local_name : (local_name.empty() ? prefix : (prefix + "." + local_name));

    if (!binding) {
        if (type && type->find("kind") && type->find("kind")->as_string() == "struct") {
            collect_struct_fields(*type, full_name, base_set, base_binding, out);
        }
        return;
    }
    const auto* kind = binding->find("kind");
    if (!kind || !kind->is_string()) {
        return;
    }
    const std::string_view bkind = kind->as_string();
    if (bkind == "pushConstantBuffer") {
        out.push_constant_bytes = std::max(out.push_constant_bytes, extract_uniform_size(&node));
    } else if (bkind == "subElementRegisterSpace") {
        const uint32_t block_set = base_set + read_u32_field(binding, "index", 0U);
        collect_parameter_block(node, full_name, block_set, out);
    } else if (bkind == "descriptorTableSlot") {
        const uint32_t set = base_set + read_u32_field(binding, "space", 0U);
        const uint32_t slot = base_binding + read_u32_field(binding, "index", 0U);
        if (type && type->find("kind") && type->find("kind")->as_string() == "struct") {
            collect_struct_fields(*type, full_name, set, slot, out);
            return;
        }
        ShaderBindingReflection br{};
        br.name = full_name;
        br.set = set;
        br.binding = slot;
        br.count = type ? extract_resource_count(*type) : 1U;
        br.kind = type ? extract_resource_kind(*type) : "unknown";
        out.bindings.push_back(std::move(br));
    }
}

void parse_entry_point_scope(const core::JsonValue& ep, ShaderReflection& out) {
    const auto* scope = ep.find("scope");
    if (!scope || !scope->is_object()) {
        return;
    }
    if (const auto* b = scope->find("binding")) {
        if (const auto* k = b->find("kind"); k && k->as_string() == "pushConstantBuffer") {
            uint32_t max_end = extract_uniform_size(scope);
            if (const auto* params = scope->find("parameters"); params && params->as_array()) {
                for (const auto& p : *params->as_array()) {
                    if (const auto* pb = p.find("binding")) {
                        const uint32_t end =
                            read_u32_field(pb, "offset", 0U) + read_u32_field(pb, "size", 0U);
                        max_end = std::max(max_end, end);
                    }
                }
            }
            out.push_constant_bytes = std::max(out.push_constant_bytes, max_end);
        }
    }
    if (const auto* params = scope->find("parameters"); params && params->as_array()) {
        for (const auto& p : *params->as_array()) {
            collect_var_layout(p, "", 0U, 0U, out);
        }
    }
}

[[nodiscard]] core::Result<void> parse_entry_points(const core::JsonValue& root,
                                                    std::string_view entry_point,
                                                    ShaderReflection& out) {
    const auto* eps = root.find("entryPoints");
    if (!eps || !eps->as_array() || eps->as_array()->empty()) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Reflection JSON missing entryPoints");
    }
    const core::JsonValue* chosen = nullptr;
    for (const auto& ep : *eps->as_array()) {
        if (const auto* nm = ep.find("name"); nm && nm->as_string() == entry_point) {
            chosen = &ep;
            break;
        }
    }
    if (!chosen) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Requested entry point not found in reflection JSON: " +
                                     std::string(entry_point));
    }
    if (const auto* tgs = chosen->find("threadGroupSize");
        tgs && tgs->as_array() && tgs->as_array()->size() >= 3U) {
        const auto& arr = *tgs->as_array();
        out.workgroup_size[0] = static_cast<uint32_t>(std::max<int64_t>(0, arr[0].as_int(0)));
        out.workgroup_size[1] = static_cast<uint32_t>(std::max<int64_t>(0, arr[1].as_int(0)));
        out.workgroup_size[2] = static_cast<uint32_t>(std::max<int64_t>(0, arr[2].as_int(0)));
    }
    parse_entry_point_scope(*chosen, out);
    return core::Result<void>::success();
}

} // namespace

core::Result<ShaderReflection> parse_slang_reflection_json(std::string_view json_text,
                                                           ShaderStage stage,
                                                           std::string_view entry_point) {
    auto parsed = core::parse_json(json_text);
    if (!parsed) {
        return parsed.error();
    }
    ShaderReflection out{};
    out.stage = stage;
    out.entry_point = std::string(entry_point);
    if (const auto* params = parsed.value().find("parameters"); params && params->as_array()) {
        for (const auto& p : *params->as_array()) {
            collect_var_layout(p, "", 0U, 0U, out);
        }
    }
    if (auto ep_res = parse_entry_points(parsed.value(), entry_point, out); !ep_res) {
        return ep_res.error();
    }
    return out;
}

std::vector<std::string> parse_depfile(std::string_view depfile_text) {
    // Skip target prefix ending at unescaped ':' followed by whitespace, EOL, or line continuation.
    size_t pos = 0U;
    while (pos < depfile_text.size()) {
        if (depfile_text[pos] == '\\' && pos + 1U < depfile_text.size()) {
            pos += 2U;
            continue;
        }
        if (depfile_text[pos] == ':') {
            const bool at_sep = (pos + 1U >= depfile_text.size()) ||
                                depfile_text[pos + 1U] == ' ' || depfile_text[pos + 1U] == '\t' ||
                                depfile_text[pos + 1U] == '\r' || depfile_text[pos + 1U] == '\n' ||
                                depfile_text[pos + 1U] == '\\';
            if (at_sep) {
                ++pos;
                break;
            }
        }
        ++pos;
    }

    std::vector<std::string> deps;
    std::unordered_set<std::string> seen;
    std::string token;
    auto flush_token = [&]() {
        if (!token.empty() && seen.insert(token).second) {
            deps.push_back(token);
        }
        token.clear();
    };

    while (pos < depfile_text.size()) {
        const char ch = depfile_text[pos];
        if (ch == '\\' && pos + 1U < depfile_text.size()) {
            const char next = depfile_text[pos + 1U];
            if (next == '\n') {
                pos += 2U;
                continue;
            }
            if (next == '\r' && pos + 2U < depfile_text.size() && depfile_text[pos + 2U] == '\n') {
                pos += 3U;
                continue;
            }
            if (next == ' ' || next == ':' || next == '\\' || next == '#') {
                token.push_back(next);
                pos += 2U;
                continue;
            }
        }
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            flush_token();
            ++pos;
            continue;
        }
        token.push_back(ch);
        ++pos;
    }
    flush_token();
    return deps;
}

} // namespace astral::shader::detail
