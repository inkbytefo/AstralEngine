#include "reflect_property_ops.hpp"

#include <charconv>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <utility>

namespace astral::editor_core::detail {

namespace {

template <typename T>
[[nodiscard]] int64_t load_as_i64(const void* ptr) noexcept {
    T v{};
    std::memcpy(&v, ptr, sizeof(T));
    return static_cast<int64_t>(v);
}

template <typename T>
[[nodiscard]] bool store_from_i64(void* ptr, int64_t val) noexcept {
    if (val < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
        val > static_cast<int64_t>(std::numeric_limits<T>::max())) {
        return false;
    }
    const auto v = static_cast<T>(val);
    std::memcpy(ptr, &v, sizeof(T));
    return true;
}

[[nodiscard]] int64_t read_enum_i64(const void* ptr, size_t size, bool is_signed) noexcept {
    if (size == 1U) {
        return is_signed ? load_as_i64<int8_t>(ptr) : load_as_i64<uint8_t>(ptr);
    }
    if (size == 2U) {
        return is_signed ? load_as_i64<int16_t>(ptr) : load_as_i64<uint16_t>(ptr);
    }
    if (size == 4U) {
        return is_signed ? load_as_i64<int32_t>(ptr) : load_as_i64<uint32_t>(ptr);
    }
    return load_as_i64<int64_t>(ptr);
}

[[nodiscard]] bool write_enum_i64(void* ptr, size_t size, bool is_signed, int64_t val) noexcept {
    if (size == 1U) {
        return is_signed ? store_from_i64<int8_t>(ptr, val) : store_from_i64<uint8_t>(ptr, val);
    }
    if (size == 2U) {
        return is_signed ? store_from_i64<int16_t>(ptr, val) : store_from_i64<uint16_t>(ptr, val);
    }
    if (size == 4U) {
        return is_signed ? store_from_i64<int32_t>(ptr, val) : store_from_i64<uint32_t>(ptr, val);
    }
    if (size == 8U) {
        std::memcpy(ptr, &val, sizeof(int64_t));
        return true;
    }
    return false;
}

[[nodiscard]] bool parse_u64_json(const core::JsonValue& v, uint64_t& out) noexcept {
    if (v.is_int()) {
        if (v.as_int() < 0) {
            return false;
        }
        out = static_cast<uint64_t>(v.as_int());
        return true;
    }
    if (v.is_string()) {
        const std::string_view sv = v.as_string();
        if (sv.empty()) {
            return false;
        }
        const auto [p, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
        return ec == std::errc{} && p == sv.data() + sv.size();
    }
    return false;
}

[[nodiscard]] core::Result<core::AssetId> parse_asset_id_json(const core::JsonValue& val) {
    if (val.is_null()) {
        return core::AssetId{};
    }
    if (val.is_string()) {
        const std::string_view sv = val.as_string();
        if (sv.empty() || sv == "null") {
            return core::AssetId{};
        }
        const size_t colon = sv.find(':');
        const std::string_view guid_part =
            colon == std::string_view::npos ? sv : sv.substr(0, colon);
        auto guid_res = core::Uuid128::parse(guid_part);
        if (!guid_res) {
            return guid_res.error();
        }
        uint32_t sub_id = 0U;
        if (colon != std::string_view::npos) {
            const std::string_view sub_sv = sv.substr(colon + 1U);
            const auto [p, ec] =
                std::from_chars(sub_sv.data(), sub_sv.data() + sub_sv.size(), sub_id);
            if (ec != std::errc{} || p != sub_sv.data() + sub_sv.size()) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Invalid AssetId sub_id");
            }
        }
        return core::AssetId{guid_res.value(), sub_id};
    }
    if (val.is_object()) {
        const auto* hi = val.find("high");
        const auto* lo = val.find("low");
        const auto* sub = val.find("sub_id");
        uint64_t hi_u = 0U;
        uint64_t lo_u = 0U;
        if (!hi || !lo || !parse_u64_json(*hi, hi_u) || !parse_u64_json(*lo, lo_u)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "AssetId object requires unsigned 'high' and 'low'");
        }
        uint32_t sub_id = 0U;
        if (sub) {
            if (!sub->is_int() || sub->as_int() < 0 ||
                sub->as_int() > std::numeric_limits<uint32_t>::max()) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Invalid AssetId 'sub_id'");
            }
            sub_id = static_cast<uint32_t>(sub->as_int());
        }
        return core::AssetId{core::Uuid128{hi_u, lo_u}, sub_id};
    }
    return core::Error::make(core::ErrorCode::InvalidArgument, "Expected AssetId string or object");
}

[[nodiscard]] core::Result<void> parse_vec_components(const core::JsonValue& val, float* dst,
                                                      size_t count, const char* const* obj_keys,
                                                      const core::FieldAttr& attr,
                                                      bool enforce_range) {
    const bool has_range =
        enforce_range && core::has_flag(attr.flags, core::FieldAttrFlags::HasRange);
    auto assign_elem = [&](const core::JsonValue& elem, size_t idx) -> core::Result<void> {
        if (!elem.is_number() || !double_fits_float(elem.as_double())) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Vector component must be a finite float");
        }
        const double d = elem.as_double();
        if (has_range && (d < attr.min_value || d > attr.max_value)) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Vector component out of range");
        }
        dst[idx] = static_cast<float>(d);
        return core::Result<void>::success();
    };
    if (val.is_array()) {
        const auto* arr = val.as_array();
        if (!arr || arr->size() != count) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Vector array length mismatch");
        }
        for (size_t i = 0U; i < count; ++i) {
            if (auto r = assign_elem((*arr)[i], i); !r) {
                return r.error();
            }
        }
        return core::Result<void>::success();
    }
    if (val.is_object()) {
        for (size_t i = 0U; i < count; ++i) {
            const auto* fv = val.find(obj_keys[i]);
            if (!fv) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Missing vector component key");
            }
            if (auto r = assign_elem(*fv, i); !r) {
                return r.error();
            }
        }
        return core::Result<void>::success();
    }
    return core::Error::make(core::ErrorCode::InvalidArgument, "Expected vector array or object");
}

[[nodiscard]] core::JsonValue
make_named_floats(std::initializer_list<std::pair<const char*, float>> entries) {
    core::JsonValue::Object o;
    for (const auto& [key, val] : entries) {
        o.emplace(key, core::JsonValue(static_cast<double>(val)));
    }
    return core::JsonValue(std::move(o));
}

[[nodiscard]] core::JsonValue make_transform_json(const math::Transform& tr) {
    core::JsonValue::Object o;
    o.emplace("position", make_named_floats(
                              {{"x", tr.position.x}, {"y", tr.position.y}, {"z", tr.position.z}}));
    o.emplace("rotation", make_named_floats({{"x", tr.rotation.x},
                                             {"y", tr.rotation.y},
                                             {"z", tr.rotation.z},
                                             {"w", tr.rotation.w}}));
    o.emplace("scale",
              make_named_floats({{"x", tr.scale.x}, {"y", tr.scale.y}, {"z", tr.scale.z}}));
    return core::JsonValue(std::move(o));
}

[[nodiscard]] int compare_int_to_double(uint64_t u, double d) noexcept {
    if (d < 0.0) {
        return 1;
    }
    static constexpr double kTwo64 = 18446744073709551616.0;
    if (d >= kTwo64) {
        return -1;
    }
    const double lo = std::floor(d);
    const uint64_t floor_u = static_cast<uint64_t>(lo);
    if (u != floor_u) {
        return u < floor_u ? -1 : 1;
    }
    return (d > lo) ? -1 : 0;
}

[[nodiscard]] int compare_int_to_double(int64_t i, double d) noexcept {
    if (i >= 0) {
        return compare_int_to_double(static_cast<uint64_t>(i), d);
    }
    const uint64_t mag = static_cast<uint64_t>(-(i + 1)) + 1ULL;
    return -compare_int_to_double(mag, -d);
}

template <typename Int>
[[nodiscard]] core::Result<void> check_int_range(Int v, const core::FieldAttr& attr,
                                                 bool enforce_range) {
    if (!enforce_range || !core::has_flag(attr.flags, core::FieldAttrFlags::HasRange)) {
        return core::Result<void>::success();
    }
    if (std::isnan(attr.min_value) || std::isnan(attr.max_value) ||
        compare_int_to_double(v, attr.min_value) < 0 ||
        compare_int_to_double(v, attr.max_value) > 0) {
        return core::Error::make(core::ErrorCode::OutOfRange, "Numeric property out of range");
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void>
write_numeric_resolved(const ResolvedField& rf, const core::JsonValue& val, bool enforce_range) {
    const bool has_range =
        enforce_range && core::has_flag(rf.attr.flags, core::FieldAttrFlags::HasRange);
    auto check_range = [&](double d) -> core::Result<void> {
        if (has_range && (std::isnan(rf.attr.min_value) || std::isnan(rf.attr.max_value) ||
                          d < rf.attr.min_value || d > rf.attr.max_value)) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Numeric property out of range");
        }
        return core::Result<void>::success();
    };
    if (rf.kind == core::FieldKind::Bool) {
        if (!val.is_bool()) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Expected boolean value");
        }
        *static_cast<bool*>(rf.ptr) = val.as_bool();
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::Float) {
        if (!val.is_number() || !double_fits_float(val.as_double())) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Expected finite float");
        }
        if (auto rr = check_range(val.as_double()); !rr) {
            return rr.error();
        }
        *static_cast<float*>(rf.ptr) = static_cast<float>(val.as_double());
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::Double) {
        if (!val.is_number() || !std::isfinite(val.as_double())) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Expected finite double");
        }
        if (auto rr = check_range(val.as_double()); !rr) {
            return rr.error();
        }
        *static_cast<double*>(rf.ptr) = val.as_double();
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::UInt64) {
        uint64_t uv = 0U;
        if (!parse_u64_json(val, uv)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Expected non-negative UInt64");
        }
        if (auto rr = check_int_range(uv, rf.attr, enforce_range); !rr) {
            return rr.error();
        }
        *static_cast<uint64_t*>(rf.ptr) = uv;
        return core::Result<void>::success();
    }
    if (!val.is_int()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Expected integer value");
    }
    const int64_t iv = val.as_int();
    if (auto rr = check_int_range(iv, rf.attr, enforce_range); !rr) {
        return rr.error();
    }
    if (rf.kind == core::FieldKind::Int32) {
        if (iv < std::numeric_limits<int32_t>::min() || iv > std::numeric_limits<int32_t>::max()) {
            return core::Error::make(core::ErrorCode::OutOfRange, "Int32 out of range");
        }
        *static_cast<int32_t*>(rf.ptr) = static_cast<int32_t>(iv);
    } else if (rf.kind == core::FieldKind::UInt32) {
        if (iv < 0 || iv > std::numeric_limits<uint32_t>::max()) {
            return core::Error::make(core::ErrorCode::OutOfRange, "UInt32 out of range");
        }
        *static_cast<uint32_t*>(rf.ptr) = static_cast<uint32_t>(iv);
    } else if (rf.kind == core::FieldKind::Int64) {
        *static_cast<int64_t*>(rf.ptr) = iv;
    }
    return core::Result<void>::success();
}

[[nodiscard]] bool find_enum_entry(const core::TypeDescriptor* etd, std::string_view name,
                                   int64_t& out) noexcept {
    if (!etd) {
        return false;
    }
    for (const core::EnumEntry& e : etd->enum_entries) {
        if (e.name == name) {
            out = e.value;
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool enum_declares_u64(const core::TypeDescriptor* etd, uint64_t val) noexcept {
    if (!etd || etd->enum_entries.empty()) {
        return true;
    }
    for (const core::EnumEntry& e : etd->enum_entries) {
        if (static_cast<uint64_t>(e.value) == val) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] core::Result<void> write_enum_u64_resolved(const ResolvedField& rf,
                                                         const core::JsonValue& val,
                                                         const core::TypeDescriptor* etd) {
    uint64_t uval = 0U;
    int64_t named = 0;
    if (val.is_string() && find_enum_entry(etd, val.as_string(), named)) {
        uval = static_cast<uint64_t>(named);
    } else if (!parse_u64_json(val, uval)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 val.is_string() ? "Unknown enum entry"
                                                 : "Expected enum name or unsigned 64-bit int");
    } else if (!enum_declares_u64(etd, uval)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid enum uint64");
    }
    std::memcpy(rf.ptr, &uval, sizeof(uint64_t));
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> write_enum_resolved(const ResolvedField& rf,
                                                     const core::JsonValue& val,
                                                     const core::TypeRegistry& reg) {
    const core::TypeDescriptor* etd = reg.find(rf.field_type_id);
    if (rf.size == 8U && !rf.is_signed_enum) {
        return write_enum_u64_resolved(rf, val, etd);
    }
    int64_t raw = 0;
    if (val.is_string() && etd) {
        if (!find_enum_entry(etd, val.as_string(), raw)) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Unknown enum entry");
        }
    } else if (val.is_int()) {
        raw = val.as_int();
        if (etd && !etd->enum_entries.empty()) {
            bool valid_val = false;
            for (const core::EnumEntry& e : etd->enum_entries) {
                if (e.value == raw) {
                    valid_val = true;
                    break;
                }
            }
            if (!valid_val) {
                return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid enum int");
            }
        }
    } else {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Expected enum name or int");
    }
    return write_enum_i64(rf.ptr, rf.size, rf.is_signed_enum, raw)
               ? core::Result<void>::success()
               : core::Error::make(core::ErrorCode::OutOfRange, "Enum value out of range");
}

[[nodiscard]] core::Result<void>
write_vec_or_transform(const ResolvedField& rf, const core::JsonValue& val, bool enforce_range) {
    static constexpr const char* kXYZ[] = {"x", "y", "z"};
    static constexpr const char* kXY[] = {"x", "y"};
    static constexpr const char* kXYZW[] = {"x", "y", "z", "w"};
    static constexpr const char* kRGBA[] = {"r", "g", "b", "a"};
    if (rf.kind == core::FieldKind::Vec2) {
        float tmp[2]{};
        if (auto r = parse_vec_components(val, tmp, 2U, kXY, rf.attr, enforce_range); !r) {
            return r.error();
        }
        *static_cast<math::Vec2*>(rf.ptr) = math::Vec2{tmp[0], tmp[1]};
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::Vec3) {
        float tmp[3]{};
        if (auto r = parse_vec_components(val, tmp, 3U, kXYZ, rf.attr, enforce_range); !r) {
            return r.error();
        }
        *static_cast<math::Vec3*>(rf.ptr) = math::Vec3{tmp[0], tmp[1], tmp[2]};
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::Vec4 || rf.kind == core::FieldKind::Quat ||
        rf.kind == core::FieldKind::Color) {
        float tmp[4]{};
        const char* const* keys = rf.kind == core::FieldKind::Color ? kRGBA : kXYZW;
        if (auto r = parse_vec_components(val, tmp, 4U, keys, rf.attr, enforce_range); !r) {
            return r.error();
        }
        if (rf.kind == core::FieldKind::Vec4) {
            *static_cast<math::Vec4*>(rf.ptr) = math::Vec4{tmp[0], tmp[1], tmp[2], tmp[3]};
        } else if (rf.kind == core::FieldKind::Quat) {
            *static_cast<math::Quat*>(rf.ptr) = math::Quat{tmp[0], tmp[1], tmp[2], tmp[3]};
        } else {
            *static_cast<math::Color*>(rf.ptr) = math::Color{tmp[0], tmp[1], tmp[2], tmp[3]};
        }
        return core::Result<void>::success();
    }
    if (!val.is_object()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Expected Transform object");
    }
    if (const auto* obj = val.as_object()) {
        for (const auto& [k, _] : *obj) {
            if (k != "position" && k != "rotation" && k != "scale") {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Unknown Transform field: " + k);
            }
        }
    }
    math::Transform tr = *static_cast<const math::Transform*>(rf.ptr);
    if (const auto* p = val.find("position")) {
        float tmp[3]{};
        if (auto r = parse_vec_components(*p, tmp, 3U, kXYZ, rf.attr, enforce_range); !r) {
            return r.error();
        }
        tr.position = math::Vec3{tmp[0], tmp[1], tmp[2]};
    }
    if (const auto* r = val.find("rotation")) {
        float tmp[4]{};
        if (auto rr = parse_vec_components(*r, tmp, 4U, kXYZW, rf.attr, enforce_range); !rr) {
            return rr.error();
        }
        tr.rotation = math::Quat{tmp[0], tmp[1], tmp[2], tmp[3]};
    }
    if (const auto* s = val.find("scale")) {
        float tmp[3]{};
        if (auto r = parse_vec_components(*s, tmp, 3U, kXYZ, rf.attr, enforce_range); !r) {
            return r.error();
        }
        tr.scale = math::Vec3{tmp[0], tmp[1], tmp[2]};
    }
    *static_cast<math::Transform*>(rf.ptr) = tr;
    return core::Result<void>::success();
}

[[nodiscard]] core::JsonValue read_enum_to_json(const ResolvedField& rf,
                                                const core::TypeRegistry& reg) {
    if (rf.size == 8U && !rf.is_signed_enum) {
        uint64_t uval = 0U;
        std::memcpy(&uval, rf.ptr, sizeof(uint64_t));
        if (const core::TypeDescriptor* etd = reg.find(rf.field_type_id)) {
            for (const core::EnumEntry& e : etd->enum_entries) {
                if (static_cast<uint64_t>(e.value) == uval) {
                    return core::JsonValue(e.name);
                }
            }
        }
        return uval <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())
                   ? core::JsonValue(static_cast<int64_t>(uval))
                   : core::JsonValue(std::to_string(uval));
    }
    const int64_t raw = read_enum_i64(rf.ptr, rf.size, rf.is_signed_enum);
    if (const core::TypeDescriptor* etd = reg.find(rf.field_type_id)) {
        for (const core::EnumEntry& e : etd->enum_entries) {
            if (e.value == raw) {
                return core::JsonValue(e.name);
            }
        }
    }
    return core::JsonValue(raw);
}

} // namespace

bool double_fits_float(double v) noexcept {
    return std::isfinite(v) &&
           std::abs(v) <= static_cast<double>(std::numeric_limits<float>::max());
}

core::JsonValue read_resolved_to_json(const ResolvedField& rf, const core::TypeRegistry& reg) {
    switch (rf.kind) {
    case core::FieldKind::Bool:
        return core::JsonValue(*static_cast<const bool*>(rf.ptr));
    case core::FieldKind::Int32:
        return core::JsonValue(*static_cast<const int32_t*>(rf.ptr));
    case core::FieldKind::UInt32:
        return core::JsonValue(*static_cast<const uint32_t*>(rf.ptr));
    case core::FieldKind::Int64:
        return core::JsonValue(*static_cast<const int64_t*>(rf.ptr));
    case core::FieldKind::UInt64: {
        const uint64_t u = *static_cast<const uint64_t*>(rf.ptr);
        if (u <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
            return core::JsonValue(static_cast<int64_t>(u));
        }
        return core::JsonValue(std::to_string(u));
    }
    case core::FieldKind::Float:
        return core::JsonValue(static_cast<double>(*static_cast<const float*>(rf.ptr)));
    case core::FieldKind::Double:
        return core::JsonValue(*static_cast<const double*>(rf.ptr));
    case core::FieldKind::String:
        return core::JsonValue(*static_cast<const std::string*>(rf.ptr));
    case core::FieldKind::AssetId:
        return core::JsonValue(static_cast<const core::AssetId*>(rf.ptr)->to_string());
    case core::FieldKind::Enum:
        return read_enum_to_json(rf, reg);
    case core::FieldKind::Vec2: {
        const auto* v = static_cast<const math::Vec2*>(rf.ptr);
        return make_named_floats({{"x", v->x}, {"y", v->y}});
    }
    case core::FieldKind::Vec3: {
        const auto* v = static_cast<const math::Vec3*>(rf.ptr);
        return make_named_floats({{"x", v->x}, {"y", v->y}, {"z", v->z}});
    }
    case core::FieldKind::Vec4: {
        const auto* v = static_cast<const math::Vec4*>(rf.ptr);
        return make_named_floats({{"x", v->x}, {"y", v->y}, {"z", v->z}, {"w", v->w}});
    }
    case core::FieldKind::Quat: {
        const auto* q = static_cast<const math::Quat*>(rf.ptr);
        return make_named_floats({{"x", q->x}, {"y", q->y}, {"z", q->z}, {"w", q->w}});
    }
    case core::FieldKind::Color: {
        const auto* c = static_cast<const math::Color*>(rf.ptr);
        return make_named_floats({{"r", c->r}, {"g", c->g}, {"b", c->b}, {"a", c->a}});
    }
    case core::FieldKind::Transform:
        return make_transform_json(*static_cast<const math::Transform*>(rf.ptr));
    case core::FieldKind::Struct: {
        const core::TypeDescriptor* td = reg.find(rf.field_type_id);
        if (!td) {
            return core::JsonValue(nullptr);
        }
        core::JsonWriteVisitor jw;
        (void)jw.visit_reflected(*td, rf.ptr, &reg);
        return jw.take_root();
    }
    }
    return core::JsonValue(nullptr);
}

core::Result<void> write_resolved_from_json_inplace(const ResolvedField& rf,
                                                    const core::JsonValue& val,
                                                    const core::TypeRegistry& reg,
                                                    PropertyWriteMode mode) {
    const bool allow_read_only = (mode != PropertyWriteMode::Authoring);
    const bool enforce_range = (mode == PropertyWriteMode::Authoring);
    if (rf.read_only && !allow_read_only) {
        return core::Error::make(core::ErrorCode::Unsupported, "Cannot modify ReadOnly property");
    }
    if (rf.kind <= core::FieldKind::Double) {
        return write_numeric_resolved(rf, val, enforce_range);
    }
    if (rf.kind == core::FieldKind::String) {
        if (!val.is_string()) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Expected string value");
        }
        *static_cast<std::string*>(rf.ptr) = std::string(val.as_string());
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::AssetId) {
        auto id = parse_asset_id_json(val);
        if (!id) {
            return id.error();
        }
        *static_cast<core::AssetId*>(rf.ptr) = id.value();
        return core::Result<void>::success();
    }
    if (rf.kind == core::FieldKind::Enum) {
        return write_enum_resolved(rf, val, reg);
    }
    if (rf.kind >= core::FieldKind::Vec2 && rf.kind <= core::FieldKind::Transform) {
        return write_vec_or_transform(rf, val, enforce_range);
    }
    const core::TypeDescriptor* nested = reg.find(rf.field_type_id);
    if (!nested || !val.is_object()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Expected reflected struct object");
    }
    if (const auto* obj = val.as_object()) {
        for (const auto& [k, v] : *obj) {
            const core::FieldDesc* child_fd = nested->find_field(k);
            const bool child_ro =
                rf.read_only ||
                (child_fd && core::has_flag(child_fd->attr.flags, core::FieldAttrFlags::ReadOnly));
            if (child_ro && !allow_read_only) {
                return core::Error::make(core::ErrorCode::Unsupported,
                                         "Cannot modify ReadOnly property");
            }
            if (auto r = write_field_path_inplace(*nested, rf.ptr, k, v, reg, mode); !r) {
                return r.error();
            }
        }
    }
    return core::Result<void>::success();
}

} // namespace astral::editor_core::detail
