#include "script_internal.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <string>

namespace astral::script::detail {

namespace {

[[nodiscard]] int64_t read_enum_raw(const core::FieldDesc& f, const void* field_ptr) noexcept {
    if (f.size == 1U) {
        if (f.is_signed_enum) {
            int8_t v = 0;
            std::memcpy(&v, field_ptr, 1U);
            return static_cast<int64_t>(v);
        }
        uint8_t v = 0;
        std::memcpy(&v, field_ptr, 1U);
        return static_cast<int64_t>(v);
    }
    if (f.size == 2U) {
        if (f.is_signed_enum) {
            int16_t v = 0;
            std::memcpy(&v, field_ptr, 2U);
            return static_cast<int64_t>(v);
        }
        uint16_t v = 0;
        std::memcpy(&v, field_ptr, 2U);
        return static_cast<int64_t>(v);
    }
    if (f.size == 4U) {
        if (f.is_signed_enum) {
            int32_t v = 0;
            std::memcpy(&v, field_ptr, 4U);
            return static_cast<int64_t>(v);
        }
        uint32_t v = 0;
        std::memcpy(&v, field_ptr, 4U);
        return static_cast<int64_t>(v);
    }
    int64_t v = 0;
    if (f.size == 8U) {
        std::memcpy(&v, field_ptr, 8U);
    }
    return v;
}

[[nodiscard]] bool enum_value_fits(const core::FieldDesc& f, int64_t iv) noexcept {
    if (f.size == 1U) {
        return f.is_signed_enum ? (iv >= -128 && iv <= 127) : (iv >= 0 && iv <= 255);
    }
    if (f.size == 2U) {
        return f.is_signed_enum ? (iv >= -32768 && iv <= 32767) : (iv >= 0 && iv <= 65535);
    }
    if (f.size == 4U) {
        return f.is_signed_enum ? (iv >= -2147483648LL && iv <= 2147483647LL)
                                : (iv >= 0 && iv <= 4294967295LL);
    }
    return f.size == 8U && (f.is_signed_enum || iv >= 0);
}

void write_enum_raw(const core::FieldDesc& f, void* field_ptr, int64_t value) noexcept {
    if (f.size == 1U) {
        const auto v = static_cast<uint8_t>(value);
        std::memcpy(field_ptr, &v, 1U);
    } else if (f.size == 2U) {
        const auto v = static_cast<uint16_t>(value);
        std::memcpy(field_ptr, &v, 2U);
    } else if (f.size == 4U) {
        const auto v = static_cast<uint32_t>(value);
        std::memcpy(field_ptr, &v, 4U);
    } else if (f.size == 8U) {
        std::memcpy(field_ptr, &value, 8U);
    }
}

void push_reflected_struct_impl(lua_State* L, const core::TypeRegistry& reg,
                                const core::TypeDescriptor& td, const void* ptr, int depth);

void push_field_value(lua_State* L, const core::TypeRegistry& reg, const core::FieldDesc& f,
                      const unsigned char* base, int depth) {
    using core::FieldKind;
    const void* fp = base + f.offset;
    switch (f.kind) {
    case FieldKind::Bool:
        lua_pushboolean(L, *static_cast<const bool*>(fp) ? 1 : 0);
        return;
    case FieldKind::Int32:
        lua_pushnumber(L, static_cast<double>(*static_cast<const int32_t*>(fp)));
        return;
    case FieldKind::UInt32:
        lua_pushnumber(L, static_cast<double>(*static_cast<const uint32_t*>(fp)));
        return;
    case FieldKind::Int64:
        lua_pushnumber(L, static_cast<double>(*static_cast<const int64_t*>(fp)));
        return;
    case FieldKind::UInt64:
        lua_pushnumber(L, static_cast<double>(*static_cast<const uint64_t*>(fp)));
        return;
    case FieldKind::Float:
        lua_pushnumber(L, static_cast<double>(*static_cast<const float*>(fp)));
        return;
    case FieldKind::Double:
        lua_pushnumber(L, *static_cast<const double*>(fp));
        return;
    case FieldKind::String: {
        const auto& s = *static_cast<const std::string*>(fp);
        lua_pushlstring(L, s.empty() ? "" : s.data(), s.size());
        return;
    }
    case FieldKind::Vec2:
        push_vec2(L, *static_cast<const math::Vec2*>(fp));
        return;
    case FieldKind::Vec3:
        push_vec3(L, *static_cast<const math::Vec3*>(fp));
        return;
    case FieldKind::Vec4:
        push_vec4(L, *static_cast<const math::Vec4*>(fp));
        return;
    case FieldKind::Quat:
        push_quat(L, *static_cast<const math::Quat*>(fp));
        return;
    case FieldKind::Color:
        push_color(L, *static_cast<const math::Color*>(fp));
        return;
    case FieldKind::Transform:
        push_transform(L, *static_cast<const math::Transform*>(fp));
        return;
    case FieldKind::AssetId: {
        const std::string s = static_cast<const core::AssetId*>(fp)->to_string();
        lua_pushlstring(L, s.empty() ? "" : s.data(), s.size());
        return;
    }
    case FieldKind::Enum: {
        const int64_t raw = read_enum_raw(f, fp);
        if (const auto* et = reg.find(f.field_type_id)) {
            for (const auto& entry : et->enum_entries) {
                if (entry.value == raw) {
                    lua_pushlstring(L, entry.name.empty() ? "" : entry.name.data(),
                                    entry.name.size());
                    return;
                }
            }
        }
        lua_pushnumber(L, static_cast<double>(raw));
        return;
    }
    case FieldKind::Struct:
        if (const auto* st = reg.find(f.field_type_id)) {
            push_reflected_struct_impl(L, reg, *st, fp, depth + 1);
            return;
        }
        lua_pushnil(L);
        return;
    }
}

void push_reflected_struct_impl(lua_State* L, const core::TypeRegistry& reg,
                                const core::TypeDescriptor& td, const void* ptr, int depth) {
    if (depth > 16) {
        lua_pushnil(L);
        return;
    }
    if (!lua_checkstack(L, 8)) {
        luaL_error(L, "Luau stack overflow while reading component");
    }
    lua_createtable(L, 0, static_cast<int>(td.fields.size()));
    const auto* base = static_cast<const unsigned char*>(ptr);
    for (const core::FieldDesc& f : td.fields) {
        lua_pushlstring(L, f.name.empty() ? "" : f.name.data(), f.name.size());
        push_field_value(L, reg, f, base, depth);
        lua_rawset(L, -3);
    }
}

[[nodiscard]] bool write_scalar_field(lua_State* L, int val_idx, const core::FieldDesc& f, void* fp,
                                      std::string& err_out) {
    using core::FieldKind;
    if (f.kind == FieldKind::Bool) {
        if (!lua_isboolean(L, val_idx)) {
            err_out = "expected boolean for field " + std::string(f.name);
            return false;
        }
        *static_cast<bool*>(fp) = lua_toboolean(L, val_idx) != 0;
        return true;
    }
    if (f.kind == FieldKind::String) {
        if (lua_type(L, val_idx) != LUA_TSTRING) {
            err_out = "expected string for field " + std::string(f.name);
            return false;
        }
        size_t len = 0U;
        const char* s = lua_tolstring(L, val_idx, &len);
        static_cast<std::string*>(fp)->assign(s != nullptr ? s : "", len);
        return true;
    }
    if (lua_type(L, val_idx) != LUA_TNUMBER) {
        err_out = "expected finite number for field " + std::string(f.name);
        return false;
    }
    const double d = lua_tonumber(L, val_idx);
    if (!std::isfinite(d)) {
        err_out = "non-finite number for field " + std::string(f.name);
        return false;
    }
    if (core::has_flag(f.attr.flags, core::FieldAttrFlags::HasRange) &&
        (d < f.attr.min_value || d > f.attr.max_value)) {
        err_out = "value out of allowed range for field " + std::string(f.name);
        return false;
    }
    if (f.kind == FieldKind::Float) {
        if (std::abs(d) > static_cast<double>(std::numeric_limits<float>::max())) {
            err_out = "float overflow for field " + std::string(f.name);
            return false;
        }
        *static_cast<float*>(fp) = static_cast<float>(d);
        return true;
    }
    if (f.kind == FieldKind::Double) {
        *static_cast<double*>(fp) = d;
        return true;
    }
    if (std::trunc(d) != d) {
        err_out = "expected integer for field " + std::string(f.name);
        return false;
    }
    if (f.kind == FieldKind::Int32 && d >= -2147483648.0 && d <= 2147483647.0) {
        *static_cast<int32_t*>(fp) = static_cast<int32_t>(d);
        return true;
    }
    if (f.kind == FieldKind::UInt32 && d >= 0.0 && d <= 4294967295.0) {
        *static_cast<uint32_t*>(fp) = static_cast<uint32_t>(d);
        return true;
    }
    if (f.kind == FieldKind::Int64 && d >= -9007199254740992.0 && d <= 9007199254740992.0) {
        *static_cast<int64_t*>(fp) = static_cast<int64_t>(d);
        return true;
    }
    if (f.kind == FieldKind::UInt64 && d >= 0.0 && d <= 9007199254740992.0) {
        *static_cast<uint64_t*>(fp) = static_cast<uint64_t>(d);
        return true;
    }
    err_out = "integer out of range for field " + std::string(f.name);
    return false;
}

[[nodiscard]] bool write_asset_id_field(lua_State* L, int val_idx, const core::FieldDesc& f,
                                        void* fp, std::string& err_out) {
    if (lua_type(L, val_idx) != LUA_TSTRING) {
        err_out = "expected AssetId string for field " + std::string(f.name);
        return false;
    }
    size_t len = 0U;
    const char* s = lua_tolstring(L, val_idx, &len);
    const std::string_view sv(s != nullptr ? s : "", len);
    if (sv.empty()) {
        *static_cast<core::AssetId*>(fp) = core::AssetId{};
        return true;
    }
    uint32_t sub_id = 0U;
    std::string_view uuid_part = sv;
    const size_t colon = sv.find(':');
    if (colon != std::string_view::npos) {
        uuid_part = sv.substr(0U, colon);
        const std::string_view sub_part = sv.substr(colon + 1U);
        if (sub_part.empty()) {
            err_out = "empty sub_id in AssetId for field " + std::string(f.name);
            return false;
        }
        const auto [ptr_end, ec] =
            std::from_chars(sub_part.data(), sub_part.data() + sub_part.size(), sub_id);
        if (ec != std::errc{} || ptr_end != sub_part.data() + sub_part.size()) {
            err_out = "invalid sub_id in AssetId for field " + std::string(f.name);
            return false;
        }
    }
    auto parsed = core::Uuid128::parse(uuid_part);
    if (!parsed) {
        err_out = "invalid AssetId UUID for field " + std::string(f.name);
        return false;
    }
    *static_cast<core::AssetId*>(fp) = core::AssetId{parsed.value(), sub_id};
    return true;
}

[[nodiscard]] bool write_enum_field(lua_State* L, int val_idx, const core::TypeRegistry& reg,
                                    const core::FieldDesc& f, void* fp, std::string& err_out) {
    const core::TypeDescriptor* et = reg.find(f.field_type_id);
    if (lua_type(L, val_idx) == LUA_TSTRING) {
        size_t len = 0U;
        const char* s = lua_tolstring(L, val_idx, &len);
        const std::string_view sv(s != nullptr ? s : "", len);
        if (et != nullptr) {
            for (const auto& entry : et->enum_entries) {
                if (entry.name == sv) {
                    write_enum_raw(f, fp, entry.value);
                    return true;
                }
            }
        }
        err_out = "unknown enum value '" + std::string(sv) + "' for field " + std::string(f.name);
        return false;
    }
    if (lua_type(L, val_idx) == LUA_TNUMBER) {
        const double d = lua_tonumber(L, val_idx);
        if (!std::isfinite(d) || std::trunc(d) != d || d < -9007199254740992.0 ||
            d > 9007199254740992.0) {
            err_out = "invalid enum numeric value for field " + std::string(f.name);
            return false;
        }
        const auto iv = static_cast<int64_t>(d);
        if (!enum_value_fits(f, iv)) {
            err_out = "enum numeric value out of range for field " + std::string(f.name);
            return false;
        }
        if (et != nullptr && !et->enum_entries.empty()) {
            bool matched = false;
            for (const auto& entry : et->enum_entries) {
                if (entry.value == iv) {
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                err_out = "enum numeric value not in enum for field " + std::string(f.name);
                return false;
            }
        }
        write_enum_raw(f, fp, iv);
        return true;
    }
    err_out = "expected enum string or integer for field " + std::string(f.name);
    return false;
}

[[nodiscard]] bool write_reflected_struct_impl(lua_State* L, int table_idx,
                                               const core::TypeRegistry& reg,
                                               const core::TypeDescriptor& td, void* ptr, int depth,
                                               std::string& err_out);

struct AlignedTypeBuffer {
    const core::TypeDescriptor& td;
    void* mem = nullptr;
    bool constructed = false;

    explicit AlignedTypeBuffer(const core::TypeDescriptor& desc) : td(desc) {
        const size_t align = std::max<size_t>(td.alignment, alignof(std::max_align_t));
        mem = ::operator new(std::max<size_t>(td.size, 1U), std::align_val_t(align));
    }
    ~AlignedTypeBuffer() {
        if (constructed && td.vtable.destruct != nullptr) {
            td.vtable.destruct(mem);
        }
        if (mem != nullptr) {
            const size_t align = std::max<size_t>(td.alignment, alignof(std::max_align_t));
            ::operator delete(mem, std::align_val_t(align));
        }
    }
    AlignedTypeBuffer(const AlignedTypeBuffer&) = delete;
    AlignedTypeBuffer& operator=(const AlignedTypeBuffer&) = delete;
};

[[nodiscard]] bool write_single_field(lua_State* L, int val_idx, const core::TypeRegistry& reg,
                                      const core::FieldDesc& f, void* fp, int depth,
                                      std::string& err_out) {
    switch (f.kind) {
    case core::FieldKind::Bool:
    case core::FieldKind::Int32:
    case core::FieldKind::UInt32:
    case core::FieldKind::Int64:
    case core::FieldKind::UInt64:
    case core::FieldKind::Float:
    case core::FieldKind::Double:
    case core::FieldKind::String:
        return write_scalar_field(L, val_idx, f, fp, err_out);
    case core::FieldKind::AssetId:
        return write_asset_id_field(L, val_idx, f, fp, err_out);
    case core::FieldKind::Vec2:
    case core::FieldKind::Vec3:
    case core::FieldKind::Vec4:
    case core::FieldKind::Quat:
    case core::FieldKind::Color:
    case core::FieldKind::Transform:
        return write_math_field(L, val_idx, f, fp, err_out);
    case core::FieldKind::Enum:
        return write_enum_field(L, val_idx, reg, f, fp, err_out);
    case core::FieldKind::Struct:
        if (const auto* st = reg.find(f.field_type_id)) {
            return write_reflected_struct_impl(L, val_idx, reg, *st, fp, depth + 1, err_out);
        }
        err_out = "unregistered nested struct for field " + std::string(f.name);
        return false;
    }
    return false;
}

bool write_reflected_struct_impl(lua_State* L, int table_idx, const core::TypeRegistry& reg,
                                 const core::TypeDescriptor& td, void* ptr, int depth,
                                 std::string& err_out) {
    if (depth > 16) {
        err_out = "maximum struct nesting depth exceeded";
        return false;
    }
    if (!lua_checkstack(L, 8)) {
        err_out = "Luau stack overflow while writing component";
        return false;
    }
    const int abs_tbl = (table_idx < 0 && table_idx > LUA_REGISTRYINDEX)
                            ? (lua_gettop(L) + table_idx + 1)
                            : table_idx;
    if (!lua_istable(L, abs_tbl)) {
        err_out = "expected table for component " + std::string(td.name);
        return false;
    }
    if (lua_getmetatable(L, abs_tbl) != 0) {
        lua_pop(L, 1);
        err_out = "component table must not have a metatable";
        return false;
    }
    auto* base = static_cast<unsigned char*>(ptr);
    lua_pushnil(L);
    while (lua_next(L, abs_tbl) != 0) {
        if (lua_type(L, -2) != LUA_TSTRING) {
            lua_pop(L, 2);
            err_out = "component field keys must be strings";
            return false;
        }
        size_t klen = 0U;
        const char* kstr = lua_tolstring(L, -2, &klen);
        const std::string_view key_sv(kstr != nullptr ? kstr : "", klen);
        const core::FieldDesc* f = td.find_field(key_sv);
        if (f == nullptr) {
            lua_pop(L, 2);
            err_out = "unknown field '" + std::string(key_sv) + "' on " + std::string(td.name);
            return false;
        }
        if (core::has_flag(f->attr.flags, core::FieldAttrFlags::ReadOnly)) {
            lua_pop(L, 2);
            err_out = "cannot modify read-only field '" + std::string(f->name) + "'";
            return false;
        }
        const int vidx = lua_gettop(L);
        const bool ok = write_single_field(L, vidx, reg, *f, base + f->offset, depth, err_out);
        lua_pop(L, 1);
        if (!ok) {
            lua_pop(L, 1);
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool stage_and_commit(lua_State* L, int table_idx, const core::TypeRegistry& reg,
                                    const core::TypeDescriptor& td, const void* copy_src,
                                    const std::function<bool(void*)>& commit_fn,
                                    std::string& err_out) {
    if (td.size == 0U) {
        alignas(std::max_align_t) unsigned char dummy[1]{};
        if (!write_reflected_struct_impl(L, table_idx, reg, td, dummy, 0, err_out)) {
            return false;
        }
        if (!commit_fn(nullptr)) {
            err_out = "component unavailable";
            return false;
        }
        return true;
    }
    const bool has_init_fn = copy_src != nullptr ? (td.vtable.copy_construct != nullptr)
                                                 : (td.vtable.construct != nullptr);
    if (!has_init_fn || td.vtable.destruct == nullptr || td.vtable.move_construct == nullptr) {
        err_out = "component type lacks staging vtable";
        return false;
    }
    AlignedTypeBuffer staging(td);
    if (copy_src != nullptr) {
        td.vtable.copy_construct(staging.mem, copy_src);
    } else {
        td.vtable.construct(staging.mem);
    }
    staging.constructed = true;
    if (!write_reflected_struct_impl(L, table_idx, reg, td, staging.mem, 0, err_out)) {
        return false;
    }
    if (!commit_fn(staging.mem)) {
        err_out = "component unavailable";
        return false;
    }
    return true;
}

} // namespace

void push_reflected_struct(lua_State* L, const core::TypeRegistry& reg,
                           const core::TypeDescriptor& td, const void* ptr) {
    push_reflected_struct_impl(L, reg, td, ptr, 0);
}

bool write_reflected_struct_staged(lua_State* L, int table_idx, const core::TypeRegistry& reg,
                                   const core::TypeDescriptor& td, const void* current_ptr,
                                   const std::function<void*()>& acquire_mut_fn,
                                   std::string& err_out) {
    if (current_ptr == nullptr) {
        err_out = "component unavailable";
        return false;
    }
    return stage_and_commit(
        L, table_idx, reg, td, current_ptr,
        [&](void* staged) -> bool {
            void* dst = acquire_mut_fn();
            if (dst == nullptr) {
                return false;
            }
            if (staged != nullptr) {
                td.vtable.destruct(dst);
                td.vtable.move_construct(dst, staged);
            }
            return true;
        },
        err_out);
}

bool write_reflected_struct_add_staged(lua_State* L, int table_idx, const core::TypeRegistry& reg,
                                       const core::TypeDescriptor& td,
                                       const std::function<void*(void*)>& add_move_fn,
                                       std::string& err_out) {
    return stage_and_commit(
        L, table_idx, reg, td, nullptr,
        [&](void* staged) -> bool { return add_move_fn(staged) != nullptr; }, err_out);
}

} // namespace astral::script::detail
