#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace astral::core {

class Visitor;

using TypeId = uint64_t;

enum class FieldKind : uint8_t {
    Bool,
    Int32,
    UInt32,
    Int64,
    UInt64,
    Float,
    Double,
    String,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    Color,
    Transform,
    AssetId,
    Enum,
    Struct,
};

enum class FieldAttrFlags : uint32_t {
    None = 0,
    ReadOnly = 1U << 0U,
    Color = 1U << 1U,
    Degrees = 1U << 2U,
    AssetRef = 1U << 3U,
    HasRange = 1U << 4U,
};

[[nodiscard]] constexpr FieldAttrFlags operator|(FieldAttrFlags a, FieldAttrFlags b) noexcept {
    return static_cast<FieldAttrFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
[[nodiscard]] constexpr bool has_flag(FieldAttrFlags value, FieldAttrFlags flag) noexcept {
    return (static_cast<uint32_t>(value) & static_cast<uint32_t>(flag)) != 0U;
}

struct FieldAttr {
    FieldAttrFlags flags = FieldAttrFlags::None;
    double min_value = 0.0;
    double max_value = 0.0;

    [[nodiscard]] static constexpr FieldAttr none() noexcept { return {}; }
    [[nodiscard]] static constexpr FieldAttr read_only() noexcept {
        return {FieldAttrFlags::ReadOnly, 0.0, 0.0};
    }
    [[nodiscard]] static constexpr FieldAttr range(double lo, double hi) noexcept {
        return {FieldAttrFlags::HasRange, lo, hi};
    }
    [[nodiscard]] static constexpr FieldAttr color() noexcept {
        return {FieldAttrFlags::Color, 0.0, 0.0};
    }
    [[nodiscard]] static constexpr FieldAttr degrees() noexcept {
        return {FieldAttrFlags::Degrees, 0.0, 0.0};
    }
    [[nodiscard]] static constexpr FieldAttr asset_ref() noexcept {
        return {FieldAttrFlags::AssetRef, 0.0, 0.0};
    }
};

struct FieldDesc {
    std::string_view name;
    FieldKind kind = FieldKind::Struct;
    TypeId field_type_id = 0;
    size_t offset = 0;
    size_t size = 0;
    FieldAttr attr{};
    bool is_signed_enum = false;
};

struct EnumEntry {
    std::string_view name;
    int64_t value = 0;
};

struct TypeVTable {
    void (*construct)(void* dst) = nullptr;
    void (*destruct)(void* ptr) noexcept = nullptr;
    void (*copy_construct)(void* dst, const void* src) = nullptr;
    void (*move_construct)(void* dst, void* src) noexcept = nullptr;
    void (*visit_fn)(Visitor& v, void* ptr) = nullptr;
};

struct TypeDescriptor {
    TypeId id = 0;
    std::string_view name;
    size_t size = 0;
    size_t alignment = 1;
    bool is_trivially_relocatable = false;
    bool is_enum = false;
    TypeVTable vtable{};
    std::vector<FieldDesc> fields;
    std::vector<EnumEntry> enum_entries;

    [[nodiscard]] const FieldDesc* find_field(std::string_view field_name) const noexcept {
        for (const auto& f : fields) {
            if (f.name == field_name) {
                return &f;
            }
        }
        return nullptr;
    }
};

template <typename T>
struct TypeTraits;

template <typename T>
[[nodiscard]] constexpr FieldKind infer_field_kind() noexcept {
    using U = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<U, bool>) {
        return FieldKind::Bool;
    } else if constexpr (std::is_same_v<U, int32_t>) {
        return FieldKind::Int32;
    } else if constexpr (std::is_same_v<U, uint32_t>) {
        return FieldKind::UInt32;
    } else if constexpr (std::is_same_v<U, int64_t>) {
        return FieldKind::Int64;
    } else if constexpr (std::is_same_v<U, uint64_t>) {
        return FieldKind::UInt64;
    } else if constexpr (std::is_same_v<U, float>) {
        return FieldKind::Float;
    } else if constexpr (std::is_same_v<U, double>) {
        return FieldKind::Double;
    } else if constexpr (std::is_same_v<U, std::string>) {
        return FieldKind::String;
    } else if constexpr (std::is_same_v<U, math::Vec2>) {
        return FieldKind::Vec2;
    } else if constexpr (std::is_same_v<U, math::Vec3>) {
        return FieldKind::Vec3;
    } else if constexpr (std::is_same_v<U, math::Vec4>) {
        return FieldKind::Vec4;
    } else if constexpr (std::is_same_v<U, math::Quat>) {
        return FieldKind::Quat;
    } else if constexpr (std::is_same_v<U, math::Color>) {
        return FieldKind::Color;
    } else if constexpr (std::is_same_v<U, math::Transform>) {
        return FieldKind::Transform;
    } else if constexpr (std::is_same_v<U, AssetId>) {
        return FieldKind::AssetId;
    } else if constexpr (std::is_enum_v<U>) {
        return FieldKind::Enum;
    } else {
        return FieldKind::Struct;
    }
}

template <typename T>
[[nodiscard]] constexpr TypeVTable make_type_vtable() noexcept {
    return TypeVTable{
        [](void* dst) { ::new (dst) T(); },
        [](void* ptr) noexcept { static_cast<T*>(ptr)->~T(); },
        [](void* dst, const void* src) { ::new (dst) T(*static_cast<const T*>(src)); },
        [](void* dst, void* src) noexcept { ::new (dst) T(std::move(*static_cast<T*>(src))); },
        nullptr,
    };
}

class TypeRegistry {
public:
    const TypeDescriptor& register_type(TypeDescriptor desc);

    template <typename T>
    const TypeDescriptor& register_reflected() {
        return register_type(TypeTraits<T>::describe());
    }

    [[nodiscard]] const TypeDescriptor* find(TypeId id) const noexcept;
    [[nodiscard]] const TypeDescriptor* find_by_name(std::string_view name) const noexcept;
    [[nodiscard]] std::vector<const TypeDescriptor*> all_types() const;

private:
    std::unordered_map<TypeId, TypeDescriptor> by_id_;
    std::unordered_map<std::string_view, TypeId> by_name_;
};

template <typename Owner, typename Field>
[[nodiscard]] inline FieldDesc make_field_desc(std::string_view name, Field Owner::* member,
                                               FieldAttr attr = FieldAttr::none(),
                                               TypeId nested_id = 0) {
    // Construct a live prototype Owner to compute exact byte offset with zero lifetime UB.
    const Owner prototype{};
    const size_t byte_offset =
        static_cast<size_t>(reinterpret_cast<const unsigned char*>(&(prototype.*member)) -
                            reinterpret_cast<const unsigned char*>(&prototype));

    using U = std::remove_cvref_t<Field>;
    TypeId resolved_id = nested_id;
    if constexpr (requires { TypeTraits<U>::kId; }) {
        if (resolved_id == 0U) {
            resolved_id = TypeTraits<U>::kId;
        }
    }
    bool signed_enum = false;
    if constexpr (std::is_enum_v<U>) {
        signed_enum = std::is_signed_v<std::underlying_type_t<U>>;
    }
    return FieldDesc{
        name,       infer_field_kind<Field>(), resolved_id, byte_offset, sizeof(Field), attr,
        signed_enum};
}

} // namespace astral::core

#define ASTRAL_FIELD(Type, Member) ::astral::core::make_field_desc(#Member, &Type::Member)

#define ASTRAL_FIELD_ATTR(Type, Member, Attr)                                                      \
    ::astral::core::make_field_desc(#Member, &Type::Member, Attr)

#define ASTRAL_REFLECT_STRUCT(Type, TypeNameStr, ...)                                              \
    template <>                                                                                    \
    struct ::astral::core::TypeTraits<Type> {                                                      \
        static constexpr ::astral::core::TypeId kId = ::astral::core::fnv1a_64(TypeNameStr);       \
        static constexpr std::string_view kName = TypeNameStr;                                     \
        static ::astral::core::TypeDescriptor describe() {                                         \
            ::astral::core::TypeDescriptor d;                                                      \
            d.id = kId;                                                                            \
            d.name = kName;                                                                        \
            d.size = sizeof(Type);                                                                 \
            d.alignment = alignof(Type);                                                           \
            d.is_trivially_relocatable = std::is_trivially_copyable_v<Type>;                       \
            d.vtable = ::astral::core::make_type_vtable<Type>();                                   \
            d.fields = {__VA_ARGS__};                                                              \
            return d;                                                                              \
        }                                                                                          \
    }

#define ASTRAL_REFLECT_ENUM(EnumType, EnumNameStr, ...)                                            \
    template <>                                                                                    \
    struct ::astral::core::TypeTraits<EnumType> {                                                  \
        static constexpr ::astral::core::TypeId kId = ::astral::core::fnv1a_64(EnumNameStr);       \
        static constexpr std::string_view kName = EnumNameStr;                                     \
        static ::astral::core::TypeDescriptor describe() {                                         \
            ::astral::core::TypeDescriptor d;                                                      \
            d.id = kId;                                                                            \
            d.name = kName;                                                                        \
            d.size = sizeof(EnumType);                                                             \
            d.alignment = alignof(EnumType);                                                       \
            d.is_trivially_relocatable = true;                                                     \
            d.is_enum = true;                                                                      \
            d.vtable = ::astral::core::make_type_vtable<EnumType>();                               \
            d.enum_entries = {__VA_ARGS__};                                                        \
            return d;                                                                              \
        }                                                                                          \
    }
