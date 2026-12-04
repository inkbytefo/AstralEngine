#include "astral/world/components.hpp"

#include "reflect_property_ops.hpp"

#include <limits>
#include <unordered_set>

namespace astral::editor_core::detail {

bool is_hierarchy_internal_component(const world::World& world, world::ComponentId cid) noexcept {
    return cid != world::kInvalidComponentId &&
           (cid == world.find_component_id<world::ChildOf>() ||
            cid == world.find_component_id<world::Children>() ||
            cid == world.find_component_id<world::HierarchyDepth>() ||
            cid == world.find_component_id<world::WorldTransform>());
}

bool is_component_layout_compatible(const world::ComponentMeta& meta,
                                    const core::TypeDescriptor& td) noexcept {
    return meta.size == td.size && meta.alignment == td.alignment &&
           meta.is_trivially_relocatable == td.is_trivially_relocatable && meta.name == td.name &&
           (meta.type_id == 0U || td.id == 0U || meta.type_id == td.id);
}

world::ComponentId find_verified_reflected_component_id(const world::World& world,
                                                        const core::TypeDescriptor& td) noexcept {
    world::ComponentId cid = world.find_component_id_by_name(td.name);
    if (cid == world::kInvalidComponentId && td.id != 0U) {
        cid = world.find_component_id_by_type_id(td.id);
    }
    if (cid == world::kInvalidComponentId) {
        return world::kInvalidComponentId;
    }
    const world::ComponentMeta* meta = world.find_component_meta(cid);
    return (meta && is_component_layout_compatible(*meta, td)) ? cid : world::kInvalidComponentId;
}

world::ComponentId ensure_reflected_component_registered(world::World& world,
                                                         const core::TypeDescriptor& td) {
    world::ComponentId existing = world.find_component_id_by_name(td.name);
    if (existing == world::kInvalidComponentId && td.id != 0U) {
        existing = world.find_component_id_by_type_id(td.id);
    }
    if (existing != world::kInvalidComponentId) {
        const world::ComponentMeta* meta = world.find_component_meta(existing);
        return (meta && is_component_layout_compatible(*meta, td)) ? existing
                                                                   : world::kInvalidComponentId;
    }
    world::ComponentMeta meta{};
    meta.type_id = td.id;
    meta.name = std::string(td.name);
    meta.size = td.size;
    meta.alignment = td.alignment;
    meta.policy = world::StoragePolicy::Table;
    meta.is_trivially_relocatable = td.is_trivially_relocatable;
    meta.vtable = td.vtable;
    return world.register_dynamic_component(std::move(meta));
}

core::Result<core::JsonValue> read_component_to_json(const core::TypeDescriptor& td,
                                                     const void* instance,
                                                     const core::TypeRegistry& registry) {
    if (!instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Null component instance");
    }
    core::JsonWriteVisitor jw;
    if (!jw.visit_reflected(td, const_cast<void*>(instance), &registry)) {
        return core::Error::make(core::ErrorCode::InternalError,
                                 "Failed serializing component to JSON");
    }
    return jw.take_root();
}

core::Result<std::vector<uint8_t>> capture_component_binary(const core::TypeDescriptor& td,
                                                            void* instance,
                                                            const core::TypeRegistry& registry,
                                                            bool strict_enums) {
    if (!instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Null component instance");
    }
    core::BinaryWriteVisitor bw(core::BinaryWriteVisitor::kFormatVersion, strict_enums);
    if (!bw.visit_reflected(td, instance, &registry)) {
        return core::Error::make(core::ErrorCode::InternalError,
                                 "Failed capturing binary snapshot for " + std::string(td.name));
    }
    return bw.take_bytes();
}

core::Result<void> restore_component_binary(const core::TypeDescriptor& td, void* instance,
                                            std::span<const uint8_t> bytes,
                                            const core::TypeRegistry& registry, bool strict_enums) {
    if (!instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Null component instance");
    }
    core::BinaryReadVisitor br(bytes, strict_enums);
    if (!br.valid() || br.format_version() != core::BinaryWriteVisitor::kFormatVersion ||
        !br.visit_reflected(td, instance, &registry) || !br.at_end()) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Failed restoring binary snapshot for " + std::string(td.name));
    }
    return core::Result<void>::success();
}

core::Result<std::vector<EntitySnapshot>> capture_entity_subtree(const world::World& world,
                                                                 const core::TypeRegistry& registry,
                                                                 world::Entity root) {
    if (!world.is_alive(root)) {
        return core::Error::make(core::ErrorCode::NotFound, "Entity subtree root is not alive");
    }
    std::vector<EntitySnapshot> out;
    std::unordered_set<uint64_t> visited;
    std::vector<world::Entity> stack{root};
    while (!stack.empty()) {
        const world::Entity cur = stack.back();
        stack.pop_back();
        if (!world.is_alive(cur) || !visited.insert(cur.pack()).second) {
            continue;
        }
        EntitySnapshot snap{};
        snap.entity = cur;
        if (const auto* co = world.get<world::ChildOf>(cur)) {
            snap.parent = co->parent;
            if (const auto* pch = world.get<world::Children>(co->parent)) {
                for (size_t i = 0U; i < pch->list.size(); ++i) {
                    if (pch->list[i] == cur) {
                        snap.sibling_index = i;
                        break;
                    }
                }
            }
        }
        for (const world::ComponentMeta& meta : world.registered_components()) {
            if (is_hierarchy_internal_component(world, meta.id)) {
                continue;
            }
            const void* raw = world.get_raw(cur, meta.id);
            if (!raw) {
                continue;
            }
            const core::TypeDescriptor* td = registry.find(meta.type_id);
            if (!td) {
                td = registry.find_by_name(meta.name);
            }
            if (!td) {
                return core::Error::make(core::ErrorCode::Unsupported,
                                         "Cannot losslessly snapshot unregistered component: " +
                                             meta.name);
            }
            if (!is_component_layout_compatible(meta, *td)) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Component layout mismatch with TypeRegistry: " +
                                             meta.name);
            }
            auto bin = capture_component_binary(*td, const_cast<void*>(raw), registry, false);
            if (!bin) {
                return bin.error();
            }
            snap.components.push_back(
                ComponentSnapshot{std::string(td->name), std::move(bin.value())});
        }
        if (const auto* ch = world.get<world::Children>(cur)) {
            snap.child_order = ch->list;
            for (auto it = ch->list.rbegin(); it != ch->list.rend(); ++it) {
                stack.push_back(*it);
            }
        }
        out.push_back(std::move(snap));
    }
    return out;
}

std::string encode_hex(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4U) & 0x0FU]);
        out.push_back(kHex[b & 0x0FU]);
    }
    return out;
}

core::Result<std::vector<uint8_t>> decode_hex(std::string_view hex) {
    if ((hex.size() & 1U) != 0U) {
        return core::Error::make(core::ErrorCode::ParseError, "Hex string has odd length");
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return 10 + (c - 'a');
        }
        if (c >= 'A' && c <= 'F') {
            return 10 + (c - 'A');
        }
        return -1;
    };
    std::vector<uint8_t> out;
    out.reserve(hex.size() / 2U);
    for (size_t i = 0U; i < hex.size(); i += 2U) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1U]);
        if (hi < 0 || lo < 0) {
            return core::Error::make(core::ErrorCode::ParseError, "Invalid hex digit");
        }
        out.push_back(static_cast<uint8_t>((hi << 4U) | lo));
    }
    return out;
}

} // namespace astral::editor_core::detail
