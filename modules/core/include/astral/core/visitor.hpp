#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/math.hpp"
#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace astral::core {

// Lightweight JSON value for edit-time files, configs, and JSON-RPC 2.0 payloads.
struct JsonValue {
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;
    using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;

    Storage data = nullptr;

    JsonValue() = default;
    JsonValue(std::nullptr_t) : data(nullptr) {}
    JsonValue(bool v) : data(v) {}
    JsonValue(int32_t v) : data(static_cast<int64_t>(v)) {}
    JsonValue(uint32_t v) : data(static_cast<int64_t>(v)) {}
    JsonValue(int64_t v) : data(v) {}
    JsonValue(double v) : data(v) {}
    JsonValue(float v) : data(static_cast<double>(v)) {}
    JsonValue(const char* v) : data(std::string(v)) {}
    JsonValue(std::string v) : data(std::move(v)) {}
    JsonValue(std::string_view v) : data(std::string(v)) {}
    JsonValue(Array v) : data(std::move(v)) {}
    JsonValue(Object v) : data(std::move(v)) {}

    [[nodiscard]] bool is_null() const noexcept {
        return std::holds_alternative<std::nullptr_t>(data);
    }
    [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool is_int() const noexcept { return std::holds_alternative<int64_t>(data); }
    [[nodiscard]] bool is_number() const noexcept {
        return std::holds_alternative<int64_t>(data) || std::holds_alternative<double>(data);
    }
    [[nodiscard]] bool is_string() const noexcept {
        return std::holds_alternative<std::string>(data);
    }
    [[nodiscard]] bool is_array() const noexcept { return std::holds_alternative<Array>(data); }
    [[nodiscard]] bool is_object() const noexcept { return std::holds_alternative<Object>(data); }

    [[nodiscard]] double as_double(double fallback = 0.0) const noexcept;
    [[nodiscard]] int64_t as_int(int64_t fallback = 0) const noexcept;
    [[nodiscard]] bool as_bool(bool fallback = false) const noexcept;
    [[nodiscard]] std::string_view as_string(std::string_view fallback = {}) const noexcept;
    [[nodiscard]] const Array* as_array() const noexcept { return std::get_if<Array>(&data); }
    [[nodiscard]] Array* as_array() noexcept { return std::get_if<Array>(&data); }
    [[nodiscard]] const Object* as_object() const noexcept { return std::get_if<Object>(&data); }
    [[nodiscard]] Object* as_object() noexcept { return std::get_if<Object>(&data); }
    [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept;

    [[nodiscard]] bool operator==(const JsonValue&) const = default;
};

[[nodiscard]] Result<JsonValue> parse_json(std::string_view text);
[[nodiscard]] std::string dump_json(const JsonValue& value, bool pretty = false);

// Dual-format Visitor IR (edit-time JSON + cooked compact Binary).
class Visitor {
public:
    virtual ~Visitor() = default;

    [[nodiscard]] virtual bool is_reading() const noexcept = 0;
    [[nodiscard]] virtual bool strict_enum_validation() const noexcept { return true; }
    virtual bool visit_bool(std::string_view key, bool& v) = 0;
    virtual bool visit_i32(std::string_view key, int32_t& v) = 0;
    virtual bool visit_u32(std::string_view key, uint32_t& v) = 0;
    virtual bool visit_i64(std::string_view key, int64_t& v) = 0;
    virtual bool visit_u64(std::string_view key, uint64_t& v) = 0;
    virtual bool visit_f32(std::string_view key, float& v) = 0;
    virtual bool visit_f64(std::string_view key, double& v) = 0;
    virtual bool visit_string(std::string_view key, std::string& v) = 0;
    virtual bool begin_object(std::string_view key) = 0;
    virtual void end_object() = 0;

    bool visit_vec2(std::string_view key, math::Vec2& v);
    bool visit_vec3(std::string_view key, math::Vec3& v);
    bool visit_vec4(std::string_view key, math::Vec4& v);
    bool visit_quat(std::string_view key, math::Quat& v);
    bool visit_color(std::string_view key, math::Color& v);
    bool visit_transform(std::string_view key, math::Transform& v);
    bool visit_asset_id(std::string_view key, AssetId& v);

    // Automatically visits any reflected C++ struct using TypeDescriptor + TypeRegistry.
    bool visit_reflected(const TypeDescriptor& desc, void* instance,
                         const TypeRegistry* reg = nullptr);
};

class JsonWriteVisitor final : public Visitor {
public:
    JsonWriteVisitor();
    JsonWriteVisitor(const JsonWriteVisitor&) = delete;
    JsonWriteVisitor& operator=(const JsonWriteVisitor&) = delete;
    JsonWriteVisitor(JsonWriteVisitor&&) = delete;
    JsonWriteVisitor& operator=(JsonWriteVisitor&&) = delete;

    [[nodiscard]] bool is_reading() const noexcept override { return false; }
    bool visit_bool(std::string_view key, bool& v) override;
    bool visit_i32(std::string_view key, int32_t& v) override;
    bool visit_u32(std::string_view key, uint32_t& v) override;
    bool visit_i64(std::string_view key, int64_t& v) override;
    bool visit_u64(std::string_view key, uint64_t& v) override;
    bool visit_f32(std::string_view key, float& v) override;
    bool visit_f64(std::string_view key, double& v) override;
    bool visit_string(std::string_view key, std::string& v) override;
    bool begin_object(std::string_view key) override;
    void end_object() override;

    [[nodiscard]] const JsonValue& root() const noexcept { return root_; }
    [[nodiscard]] JsonValue take_root() noexcept { return std::move(root_); }

private:
    void set_field(std::string_view key, JsonValue val);

    JsonValue root_;
    std::vector<JsonValue*> stack_;
};

class JsonReadVisitor final : public Visitor {
public:
    explicit JsonReadVisitor(const JsonValue& root);

    [[nodiscard]] bool is_reading() const noexcept override { return true; }
    bool visit_bool(std::string_view key, bool& v) override;
    bool visit_i32(std::string_view key, int32_t& v) override;
    bool visit_u32(std::string_view key, uint32_t& v) override;
    bool visit_i64(std::string_view key, int64_t& v) override;
    bool visit_u64(std::string_view key, uint64_t& v) override;
    bool visit_f32(std::string_view key, float& v) override;
    bool visit_f64(std::string_view key, double& v) override;
    bool visit_string(std::string_view key, std::string& v) override;
    bool begin_object(std::string_view key) override;
    void end_object() override;

private:
    [[nodiscard]] const JsonValue* lookup(std::string_view key) const noexcept;

    std::vector<const JsonValue*> stack_;
};

// Compact versioned binary stream (cooked runtime format — zero JSON overhead).
class BinaryWriteVisitor final : public Visitor {
public:
    static constexpr uint32_t kMagic = 0x4E425341U; // "ASBN"
    static constexpr uint32_t kFormatVersion = 1U;

    explicit BinaryWriteVisitor(uint32_t version = kFormatVersion, bool strict_enums = true);

    [[nodiscard]] bool is_reading() const noexcept override { return false; }
    [[nodiscard]] bool strict_enum_validation() const noexcept override { return strict_enums_; }
    bool visit_bool(std::string_view key, bool& v) override;
    bool visit_i32(std::string_view key, int32_t& v) override;
    bool visit_u32(std::string_view key, uint32_t& v) override;
    bool visit_i64(std::string_view key, int64_t& v) override;
    bool visit_u64(std::string_view key, uint64_t& v) override;
    bool visit_f32(std::string_view key, float& v) override;
    bool visit_f64(std::string_view key, double& v) override;
    bool visit_string(std::string_view key, std::string& v) override;
    bool begin_object(std::string_view key) override;
    void end_object() override;

    [[nodiscard]] std::span<const uint8_t> bytes() const noexcept { return buffer_; }
    [[nodiscard]] std::vector<uint8_t> take_bytes() noexcept { return std::move(buffer_); }

private:
    void write_raw(const void* data, size_t len);
    std::vector<uint8_t> buffer_;
    bool strict_enums_ = true;
};

class BinaryReadVisitor final : public Visitor {
public:
    explicit BinaryReadVisitor(std::span<const uint8_t> bytes, bool strict_enums = true);

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] uint32_t format_version() const noexcept { return version_; }
    [[nodiscard]] bool at_end() const noexcept { return cursor_ == bytes_.size(); }
    [[nodiscard]] size_t remaining_bytes() const noexcept { return bytes_.size() - cursor_; }

    [[nodiscard]] bool is_reading() const noexcept override { return true; }
    [[nodiscard]] bool strict_enum_validation() const noexcept override { return strict_enums_; }
    bool visit_bool(std::string_view key, bool& v) override;
    bool visit_i32(std::string_view key, int32_t& v) override;
    bool visit_u32(std::string_view key, uint32_t& v) override;
    bool visit_i64(std::string_view key, int64_t& v) override;
    bool visit_u64(std::string_view key, uint64_t& v) override;
    bool visit_f32(std::string_view key, float& v) override;
    bool visit_f64(std::string_view key, double& v) override;
    bool visit_string(std::string_view key, std::string& v) override;
    bool begin_object(std::string_view key) override;
    void end_object() override;

private:
    bool read_raw_unchecked(void* dst, size_t len) noexcept;
    bool read_raw(void* dst, size_t len) noexcept;

    std::span<const uint8_t> bytes_;
    size_t cursor_ = 0;
    uint32_t version_ = 0;
    bool valid_ = false;
    bool strict_enums_ = true;
};

} // namespace astral::core
