#include "astral/core/visitor.hpp"

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>

namespace astral::core {

bool Visitor::visit_vec2(std::string_view key, math::Vec2& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok = visit_f32("x", v.x) && visit_f32("y", v.y);
    end_object();
    return ok;
}

bool Visitor::visit_vec3(std::string_view key, math::Vec3& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok = visit_f32("x", v.x) && visit_f32("y", v.y) && visit_f32("z", v.z);
    end_object();
    return ok;
}

bool Visitor::visit_vec4(std::string_view key, math::Vec4& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok =
        visit_f32("x", v.x) && visit_f32("y", v.y) && visit_f32("z", v.z) && visit_f32("w", v.w);
    end_object();
    return ok;
}

bool Visitor::visit_quat(std::string_view key, math::Quat& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok =
        visit_f32("x", v.x) && visit_f32("y", v.y) && visit_f32("z", v.z) && visit_f32("w", v.w);
    end_object();
    return ok;
}

bool Visitor::visit_color(std::string_view key, math::Color& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok =
        visit_f32("r", v.r) && visit_f32("g", v.g) && visit_f32("b", v.b) && visit_f32("a", v.a);
    end_object();
    return ok;
}

bool Visitor::visit_transform(std::string_view key, math::Transform& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok = visit_vec3("position", v.position) && visit_quat("rotation", v.rotation) &&
                    visit_vec3("scale", v.scale);
    end_object();
    return ok;
}

bool Visitor::visit_asset_id(std::string_view key, AssetId& v) {
    if (!begin_object(key)) {
        return false;
    }
    const bool ok = visit_u64("high", v.guid.high) && visit_u64("low", v.guid.low) &&
                    visit_u32("sub_id", v.sub_id);
    end_object();
    return ok;
}

namespace {

template <typename Int>
int64_t read_int_bytes(const void* ptr) noexcept {
    Int val{};
    std::memcpy(&val, ptr, sizeof(Int));
    return static_cast<int64_t>(val);
}

template <typename Int>
[[nodiscard]] bool write_int_bytes(void* ptr, int64_t raw) noexcept {
    if (raw < static_cast<int64_t>(std::numeric_limits<Int>::min()) ||
        raw > static_cast<int64_t>(std::numeric_limits<Int>::max())) {
        return false;
    }
    const auto val = static_cast<Int>(raw);
    std::memcpy(ptr, &val, sizeof(Int));
    return true;
}

[[nodiscard]] bool enum_value_declared(const TypeDescriptor* etd, int64_t raw) noexcept {
    if (!etd || etd->enum_entries.empty()) {
        return true;
    }
    for (const EnumEntry& e : etd->enum_entries) {
        if (e.value == raw) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool enum_value_declared_u64(const TypeDescriptor* etd, uint64_t raw) noexcept {
    if (!etd || etd->enum_entries.empty()) {
        return true;
    }
    for (const EnumEntry& e : etd->enum_entries) {
        if (static_cast<uint64_t>(e.value) == raw) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool read_narrow_enum(const FieldDesc& f, const void* ptr, int64_t& out) noexcept {
    if (f.size == 1U) {
        out = f.is_signed_enum ? read_int_bytes<int8_t>(ptr) : read_int_bytes<uint8_t>(ptr);
        return true;
    }
    if (f.size == 2U) {
        out = f.is_signed_enum ? read_int_bytes<int16_t>(ptr) : read_int_bytes<uint16_t>(ptr);
        return true;
    }
    if (f.size == 4U) {
        out = f.is_signed_enum ? read_int_bytes<int32_t>(ptr) : read_int_bytes<uint32_t>(ptr);
        return true;
    }
    if (f.size == 8U) {
        out = read_int_bytes<int64_t>(ptr);
        return true;
    }
    return false;
}

[[nodiscard]] bool write_narrow_enum(const FieldDesc& f, void* ptr, int64_t raw) noexcept {
    if (f.size == 1U) {
        return f.is_signed_enum ? write_int_bytes<int8_t>(ptr, raw)
                                : write_int_bytes<uint8_t>(ptr, raw);
    }
    if (f.size == 2U) {
        return f.is_signed_enum ? write_int_bytes<int16_t>(ptr, raw)
                                : write_int_bytes<uint16_t>(ptr, raw);
    }
    if (f.size == 4U) {
        return f.is_signed_enum ? write_int_bytes<int32_t>(ptr, raw)
                                : write_int_bytes<uint32_t>(ptr, raw);
    }
    if (f.size == 8U) {
        if (!f.is_signed_enum && raw < 0) {
            return false;
        }
        return write_int_bytes<int64_t>(ptr, raw);
    }
    return false;
}

bool visit_enum_field(Visitor& visitor, const FieldDesc& f, void* ptr, const TypeRegistry* reg) {
    const TypeDescriptor* etd = reg ? reg->find(f.field_type_id) : nullptr;
    if (f.size == 8U && !f.is_signed_enum) {
        uint64_t uval = 0U;
        if (!visitor.is_reading()) {
            std::memcpy(&uval, ptr, sizeof(uint64_t));
            if (visitor.strict_enum_validation() && !enum_value_declared_u64(etd, uval)) {
                return false;
            }
        }
        const bool ok = visitor.visit_u64(f.name, uval);
        if (visitor.is_reading()) {
            if (!ok || (visitor.strict_enum_validation() && !enum_value_declared_u64(etd, uval))) {
                return false;
            }
            std::memcpy(ptr, &uval, sizeof(uint64_t));
        }
        return ok;
    }
    int64_t raw = 0;
    if (!visitor.is_reading()) {
        if (!read_narrow_enum(f, ptr, raw)) {
            return false;
        }
        if (visitor.strict_enum_validation() && !enum_value_declared(etd, raw)) {
            return false;
        }
    }
    const bool ok = visitor.visit_i64(f.name, raw);
    if (visitor.is_reading()) {
        if (!ok || (visitor.strict_enum_validation() && !enum_value_declared(etd, raw))) {
            return false;
        }
        return write_narrow_enum(f, ptr, raw);
    }
    return ok;
}

} // namespace

bool Visitor::visit_reflected(const TypeDescriptor& desc, void* instance, const TypeRegistry* reg) {
    if (!instance) {
        return false;
    }
    auto* base = static_cast<unsigned char*>(instance);
    bool all_ok = true;
    for (const FieldDesc& f : desc.fields) {
        void* ptr = base + f.offset;
        bool field_ok = false;
        switch (f.kind) {
        case FieldKind::Bool:
            field_ok = visit_bool(f.name, *static_cast<bool*>(ptr));
            break;
        case FieldKind::Int32:
            field_ok = visit_i32(f.name, *static_cast<int32_t*>(ptr));
            break;
        case FieldKind::UInt32:
            field_ok = visit_u32(f.name, *static_cast<uint32_t*>(ptr));
            break;
        case FieldKind::Int64:
            field_ok = visit_i64(f.name, *static_cast<int64_t*>(ptr));
            break;
        case FieldKind::UInt64:
            field_ok = visit_u64(f.name, *static_cast<uint64_t*>(ptr));
            break;
        case FieldKind::Float:
            field_ok = visit_f32(f.name, *static_cast<float*>(ptr));
            break;
        case FieldKind::Double:
            field_ok = visit_f64(f.name, *static_cast<double*>(ptr));
            break;
        case FieldKind::String:
            field_ok = visit_string(f.name, *static_cast<std::string*>(ptr));
            break;
        case FieldKind::Vec2:
            field_ok = visit_vec2(f.name, *static_cast<math::Vec2*>(ptr));
            break;
        case FieldKind::Vec3:
            field_ok = visit_vec3(f.name, *static_cast<math::Vec3*>(ptr));
            break;
        case FieldKind::Vec4:
            field_ok = visit_vec4(f.name, *static_cast<math::Vec4*>(ptr));
            break;
        case FieldKind::Quat:
            field_ok = visit_quat(f.name, *static_cast<math::Quat*>(ptr));
            break;
        case FieldKind::Color:
            field_ok = visit_color(f.name, *static_cast<math::Color*>(ptr));
            break;
        case FieldKind::Transform:
            field_ok = visit_transform(f.name, *static_cast<math::Transform*>(ptr));
            break;
        case FieldKind::AssetId:
            field_ok = visit_asset_id(f.name, *static_cast<AssetId*>(ptr));
            break;
        case FieldKind::Enum:
            field_ok = visit_enum_field(*this, f, ptr, reg);
            break;
        case FieldKind::Struct: {
            const TypeDescriptor* nested = reg ? reg->find(f.field_type_id) : nullptr;
            if (nested && begin_object(f.name)) {
                field_ok = visit_reflected(*nested, ptr, reg);
                end_object();
            }
            break;
        }
        }
        all_ok = all_ok && field_ok;
    }
    return all_ok;
}

// --- JsonWriteVisitor ---

JsonWriteVisitor::JsonWriteVisitor() : root_(JsonValue::Object{}) {
    stack_.push_back(&root_);
}

void JsonWriteVisitor::set_field(std::string_view key, JsonValue val) {
    if (stack_.empty()) {
        return;
    }
    auto* obj = stack_.back()->as_object();
    if (obj) {
        obj->insert_or_assign(std::string(key), std::move(val));
    }
}

bool JsonWriteVisitor::visit_bool(std::string_view key, bool& v) {
    set_field(key, JsonValue(v));
    return true;
}
bool JsonWriteVisitor::visit_i32(std::string_view key, int32_t& v) {
    set_field(key, JsonValue(static_cast<int64_t>(v)));
    return true;
}
bool JsonWriteVisitor::visit_u32(std::string_view key, uint32_t& v) {
    set_field(key, JsonValue(static_cast<int64_t>(v)));
    return true;
}
bool JsonWriteVisitor::visit_i64(std::string_view key, int64_t& v) {
    set_field(key, JsonValue(v));
    return true;
}
bool JsonWriteVisitor::visit_u64(std::string_view key, uint64_t& v) {
    if (v <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        set_field(key, JsonValue(static_cast<int64_t>(v)));
    } else {
        set_field(key, JsonValue(std::to_string(v)));
    }
    return true;
}
bool JsonWriteVisitor::visit_f32(std::string_view key, float& v) {
    if (!std::isfinite(v)) {
        return false;
    }
    set_field(key, JsonValue(static_cast<double>(v)));
    return true;
}
bool JsonWriteVisitor::visit_f64(std::string_view key, double& v) {
    if (!std::isfinite(v)) {
        return false;
    }
    set_field(key, JsonValue(v));
    return true;
}
bool JsonWriteVisitor::visit_string(std::string_view key, std::string& v) {
    set_field(key, JsonValue(v));
    return true;
}
bool JsonWriteVisitor::begin_object(std::string_view key) {
    if (stack_.empty()) {
        return false;
    }
    auto* obj = stack_.back()->as_object();
    if (!obj) {
        return false;
    }
    auto [it, inserted] = obj->insert_or_assign(std::string(key), JsonValue(JsonValue::Object{}));
    (void)inserted;
    stack_.push_back(&it->second);
    return true;
}
void JsonWriteVisitor::end_object() {
    if (stack_.size() > 1U) {
        stack_.pop_back();
    }
}

// --- JsonReadVisitor ---

JsonReadVisitor::JsonReadVisitor(const JsonValue& root) {
    stack_.push_back(&root);
}

const JsonValue* JsonReadVisitor::lookup(std::string_view key) const noexcept {
    if (stack_.empty() || !stack_.back()) {
        return nullptr;
    }
    return stack_.back()->find(key);
}

bool JsonReadVisitor::visit_bool(std::string_view key, bool& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_bool()) {
        return false;
    }
    v = found->as_bool();
    return true;
}
bool JsonReadVisitor::visit_i32(std::string_view key, int32_t& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_int()) {
        return false;
    }
    const int64_t ival = found->as_int();
    if (ival < std::numeric_limits<int32_t>::min() || ival > std::numeric_limits<int32_t>::max()) {
        return false;
    }
    v = static_cast<int32_t>(ival);
    return true;
}
bool JsonReadVisitor::visit_u32(std::string_view key, uint32_t& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_number()) {
        return false;
    }
    const int64_t ival = found->as_int(-1);
    if (ival < 0 || ival > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
        return false;
    }
    v = static_cast<uint32_t>(ival);
    return true;
}
bool JsonReadVisitor::visit_i64(std::string_view key, int64_t& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_number()) {
        return false;
    }
    v = found->as_int();
    return true;
}
bool JsonReadVisitor::visit_u64(std::string_view key, uint64_t& v) {
    const JsonValue* found = lookup(key);
    if (!found) {
        return false;
    }
    if (found->is_number()) {
        const int64_t ival = found->as_int(-1);
        if (ival < 0) {
            return false;
        }
        v = static_cast<uint64_t>(ival);
        return true;
    }
    if (found->is_string()) {
        const std::string_view sv = found->as_string();
        if (sv.empty()) {
            return false;
        }
        uint64_t parsed = 0;
        const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
        if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
            return false;
        }
        v = parsed;
        return true;
    }
    return false;
}
bool JsonReadVisitor::visit_f32(std::string_view key, float& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_number()) {
        return false;
    }
    const double d = found->as_double();
    if (!std::isfinite(d) || std::abs(d) > static_cast<double>(std::numeric_limits<float>::max())) {
        return false;
    }
    v = static_cast<float>(d);
    return true;
}
bool JsonReadVisitor::visit_f64(std::string_view key, double& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_number()) {
        return false;
    }
    const double d = found->as_double();
    if (!std::isfinite(d)) {
        return false;
    }
    v = d;
    return true;
}
bool JsonReadVisitor::visit_string(std::string_view key, std::string& v) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_string()) {
        return false;
    }
    v = std::string(found->as_string());
    return true;
}
bool JsonReadVisitor::begin_object(std::string_view key) {
    const JsonValue* found = lookup(key);
    if (!found || !found->is_object()) {
        return false;
    }
    stack_.push_back(found);
    return true;
}
void JsonReadVisitor::end_object() {
    if (stack_.size() > 1U) {
        stack_.pop_back();
    }
}

// --- BinaryWriteVisitor / BinaryReadVisitor ---

BinaryWriteVisitor::BinaryWriteVisitor(uint32_t version, bool strict_enums)
    : strict_enums_(strict_enums) {
    const uint32_t magic = kMagic;
    write_raw(&magic, sizeof(magic));
    write_raw(&version, sizeof(version));
}

void BinaryWriteVisitor::write_raw(const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    buffer_.insert(buffer_.end(), bytes, bytes + len);
}

bool BinaryWriteVisitor::visit_bool(std::string_view, bool& v) {
    const uint8_t b = v ? 1U : 0U;
    write_raw(&b, sizeof(b));
    return true;
}
bool BinaryWriteVisitor::visit_i32(std::string_view, int32_t& v) {
    write_raw(&v, sizeof(v));
    return true;
}
bool BinaryWriteVisitor::visit_u32(std::string_view, uint32_t& v) {
    write_raw(&v, sizeof(v));
    return true;
}
bool BinaryWriteVisitor::visit_i64(std::string_view, int64_t& v) {
    write_raw(&v, sizeof(v));
    return true;
}
bool BinaryWriteVisitor::visit_u64(std::string_view, uint64_t& v) {
    write_raw(&v, sizeof(v));
    return true;
}
bool BinaryWriteVisitor::visit_f32(std::string_view, float& v) {
    if (strict_enums_ && !std::isfinite(v)) {
        return false;
    }
    write_raw(&v, sizeof(v));
    return true;
}
bool BinaryWriteVisitor::visit_f64(std::string_view, double& v) {
    if (strict_enums_ && !std::isfinite(v)) {
        return false;
    }
    write_raw(&v, sizeof(v));
    return true;
}
bool BinaryWriteVisitor::visit_string(std::string_view, std::string& v) {
    const uint32_t len = static_cast<uint32_t>(v.size());
    write_raw(&len, sizeof(len));
    if (len > 0U) {
        write_raw(v.data(), len);
    }
    return true;
}
bool BinaryWriteVisitor::begin_object(std::string_view) {
    return true;
}
void BinaryWriteVisitor::end_object() {}

BinaryReadVisitor::BinaryReadVisitor(std::span<const uint8_t> bytes, bool strict_enums)
    : bytes_(bytes), strict_enums_(strict_enums) {
    uint32_t magic = 0;
    if (read_raw_unchecked(&magic, sizeof(magic)) &&
        read_raw_unchecked(&version_, sizeof(version_)) && magic == BinaryWriteVisitor::kMagic) {
        valid_ = true;
    }
}

bool BinaryReadVisitor::read_raw_unchecked(void* dst, size_t len) noexcept {
    if (len > bytes_.size() - cursor_) {
        return false;
    }
    if (len > 0U) {
        std::memcpy(dst, bytes_.data() + cursor_, len);
        cursor_ += len;
    }
    return true;
}

bool BinaryReadVisitor::read_raw(void* dst, size_t len) noexcept {
    if (!valid_) {
        return false;
    }
    return read_raw_unchecked(dst, len);
}

bool BinaryReadVisitor::visit_bool(std::string_view, bool& v) {
    uint8_t b = 0;
    if (!read_raw(&b, sizeof(b)) || (b != 0U && b != 1U)) {
        return false;
    }
    v = (b != 0U);
    return true;
}
bool BinaryReadVisitor::visit_i32(std::string_view, int32_t& v) {
    return read_raw(&v, sizeof(v));
}
bool BinaryReadVisitor::visit_u32(std::string_view, uint32_t& v) {
    return read_raw(&v, sizeof(v));
}
bool BinaryReadVisitor::visit_i64(std::string_view, int64_t& v) {
    return read_raw(&v, sizeof(v));
}
bool BinaryReadVisitor::visit_u64(std::string_view, uint64_t& v) {
    return read_raw(&v, sizeof(v));
}
bool BinaryReadVisitor::visit_f32(std::string_view, float& v) {
    float tmp = 0.0f;
    if (!read_raw(&tmp, sizeof(tmp)) || (strict_enums_ && !std::isfinite(tmp))) {
        return false;
    }
    v = tmp;
    return true;
}
bool BinaryReadVisitor::visit_f64(std::string_view, double& v) {
    double tmp = 0.0;
    if (!read_raw(&tmp, sizeof(tmp)) || (strict_enums_ && !std::isfinite(tmp))) {
        return false;
    }
    v = tmp;
    return true;
}
bool BinaryReadVisitor::visit_string(std::string_view, std::string& v) {
    uint32_t len = 0;
    if (!read_raw(&len, sizeof(len)) || len > bytes_.size() - cursor_) {
        return false;
    }
    v.assign(reinterpret_cast<const char*>(bytes_.data() + cursor_), len);
    cursor_ += len;
    return true;
}
bool BinaryReadVisitor::begin_object(std::string_view) {
    return valid_;
}
void BinaryReadVisitor::end_object() {}

} // namespace astral::core
