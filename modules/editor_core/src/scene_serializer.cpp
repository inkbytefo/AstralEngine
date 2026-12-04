#include "astral/editor_core/scene_serializer.hpp"

#include "astral/world/components.hpp"

#include "reflect_property_ops.hpp"

#include <algorithm>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace astral::editor_core {

namespace {

constexpr uint32_t kSceneBinMagic = 0x4E435341U; // "ASCN"
constexpr uint32_t kSceneBinVersion = 1U;
constexpr uint32_t kMaxSceneEntities = 1000000U;
constexpr uint32_t kMaxSceneComps = 512U;
constexpr world::WorldId kStagingWorldId = 0xFFFFFFFEU;

void write_u32(std::vector<uint8_t>& out, uint32_t v) {
    const uint8_t b[4] = {static_cast<uint8_t>(v & 0xFFU), static_cast<uint8_t>((v >> 8U) & 0xFFU),
                          static_cast<uint8_t>((v >> 16U) & 0xFFU),
                          static_cast<uint8_t>((v >> 24U) & 0xFFU)};
    out.insert(out.end(), b, b + 4);
}

bool read_u32(std::span<const uint8_t> buf, size_t& cur, uint32_t& out) noexcept {
    if (cur + 4U > buf.size()) {
        return false;
    }
    out = static_cast<uint32_t>(buf[cur]) | (static_cast<uint32_t>(buf[cur + 1U]) << 8U) |
          (static_cast<uint32_t>(buf[cur + 2U]) << 16U) |
          (static_cast<uint32_t>(buf[cur + 3U]) << 24U);
    cur += 4U;
    return true;
}

bool read_bytes_slice(std::span<const uint8_t> buf, size_t& cur, uint32_t len,
                      std::span<const uint8_t>& out) noexcept {
    if (len > buf.size() - cur) {
        return false;
    }
    out = buf.subspan(cur, len);
    cur += len;
    return true;
}

[[nodiscard]] std::vector<world::Entity>
collect_entities_in_hierarchy_order(const world::World& world) {
    std::vector<world::Entity> all = world.all_entities();
    std::sort(all.begin(), all.end(), [](world::Entity a, world::Entity b) {
        return a.index != b.index ? a.index < b.index : a.generation < b.generation;
    });
    std::vector<world::Entity> roots;
    for (const world::Entity e : all) {
        const auto* co = world.get<world::ChildOf>(e);
        if (!co || !world.is_alive(co->parent)) {
            roots.push_back(e);
        }
    }
    std::vector<world::Entity> ordered;
    ordered.reserve(all.size());
    std::unordered_set<uint64_t> visited;
    visited.reserve(all.size());
    std::vector<world::Entity> stack;
    for (auto rit = roots.rbegin(); rit != roots.rend(); ++rit) {
        stack.push_back(*rit);
    }
    while (!stack.empty()) {
        const world::Entity cur = stack.back();
        stack.pop_back();
        if (!visited.insert(cur.pack()).second) {
            continue;
        }
        ordered.push_back(cur);
        if (const auto* ch = world.get<world::Children>(cur)) {
            for (auto cit = ch->list.rbegin(); cit != ch->list.rend(); ++cit) {
                if (world.is_alive(*cit)) {
                    stack.push_back(*cit);
                }
            }
        }
    }
    for (const world::Entity e : all) {
        if (visited.insert(e.pack()).second) {
            ordered.push_back(e);
        }
    }
    return ordered;
}

[[nodiscard]] core::Result<std::vector<const core::TypeDescriptor*>>
collect_entity_reflected_comps(const world::World& world, const core::TypeRegistry& reg,
                               world::Entity e) {
    std::vector<const core::TypeDescriptor*> comps;
    for (const world::ComponentMeta& meta : world.registered_components()) {
        if (detail::is_hierarchy_internal_component(world, meta.id) || !world.has_raw(e, meta.id)) {
            continue;
        }
        const core::TypeDescriptor* td = reg.find(meta.type_id);
        if (!td) {
            td = reg.find_by_name(meta.name);
        }
        if (!td) {
            return core::Error::make(core::ErrorCode::Unsupported,
                                     "Cannot serialize unregistered component: " + meta.name);
        }
        if (!detail::is_component_layout_compatible(meta, *td)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Component layout mismatch with TypeRegistry: " + meta.name);
        }
        comps.push_back(td);
    }
    std::sort(comps.begin(), comps.end(),
              [](const core::TypeDescriptor* a, const core::TypeDescriptor* b) {
                  return a->name < b->name;
              });
    return comps;
}

[[nodiscard]] core::Result<void>
deserialize_binary_entity(std::span<const uint8_t> bytes, size_t& cur, world::World& out_world,
                          const core::TypeRegistry& registry,
                          std::vector<std::pair<world::Entity, world::Entity>>& parent_links) {
    uint32_t idx = 0U;
    uint32_t gen = 0U;
    uint32_t p_idx = 0U;
    uint32_t p_gen = 0U;
    uint32_t comp_count = 0U;
    if (!read_u32(bytes, cur, idx) || !read_u32(bytes, cur, gen) || !read_u32(bytes, cur, p_idx) ||
        !read_u32(bytes, cur, p_gen) || !read_u32(bytes, cur, comp_count) ||
        comp_count > kMaxSceneComps) {
        return core::Error::make(core::ErrorCode::ParseError, "Truncated binary entity header");
    }
    const world::Entity e{idx, gen};
    if (!out_world.spawn_at_exact(e)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Failed spawning entity slot during binary load");
    }
    const bool has_p_idx = p_idx != world::Entity::kInvalidIndex;
    const bool has_p_gen = p_gen != world::Entity::kInvalidGeneration;
    if (has_p_idx != has_p_gen) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Malformed binary entity parent reference");
    }
    if (has_p_idx && has_p_gen) {
        parent_links.emplace_back(e, world::Entity{p_idx, p_gen});
    }
    bool has_local_tf = false;
    for (uint32_t c = 0U; c < comp_count; ++c) {
        uint32_t name_len = 0U;
        std::span<const uint8_t> name_bytes;
        uint32_t payload_len = 0U;
        std::span<const uint8_t> payload_bytes;
        if (!read_u32(bytes, cur, name_len) ||
            !read_bytes_slice(bytes, cur, name_len, name_bytes) ||
            !read_u32(bytes, cur, payload_len) ||
            !read_bytes_slice(bytes, cur, payload_len, payload_bytes)) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Truncated binary component record");
        }
        const std::string comp_name(reinterpret_cast<const char*>(name_bytes.data()),
                                    name_bytes.size());
        const core::TypeDescriptor* td = registry.find_by_name(comp_name);
        if (!td) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Unregistered component in binary scene: " + comp_name);
        }
        const world::ComponentId cid =
            detail::ensure_reflected_component_registered(out_world, *td);
        if (cid == world::kInvalidComponentId) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Component layout conflict: " + comp_name);
        }
        if (out_world.has_raw(e, cid)) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Duplicate component record in scene: " + comp_name);
        }
        void* raw = out_world.add_raw(e, cid, nullptr);
        if (!raw) {
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Failed attaching deserialized component");
        }
        if (auto r = detail::restore_component_binary(*td, raw, payload_bytes, registry); !r) {
            return r.error();
        }
        if (comp_name == "LocalTransform") {
            has_local_tf = true;
        }
    }
    if (has_local_tf) {
        (void)out_world.add<world::WorldTransform>(e, {});
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> deserialize_world_binary_impl(std::span<const uint8_t> bytes,
                                                               world::World& out_world,
                                                               const core::TypeRegistry& registry) {
    size_t cur = 0U;
    uint32_t magic = 0U;
    uint32_t ver = 0U;
    uint32_t entity_count = 0U;
    if (!read_u32(bytes, cur, magic) || !read_u32(bytes, cur, ver) ||
        !read_u32(bytes, cur, entity_count) || magic != kSceneBinMagic || ver != kSceneBinVersion ||
        entity_count > kMaxSceneEntities) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid binary scene header");
    }

    std::vector<std::pair<world::Entity, world::Entity>> parent_links;
    for (uint32_t i = 0U; i < entity_count; ++i) {
        if (auto r = deserialize_binary_entity(bytes, cur, out_world, registry, parent_links); !r) {
            return r.error();
        }
    }
    if (cur != bytes.size()) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Unexpected trailing bytes in binary scene");
    }
    for (const auto& [child, parent] : parent_links) {
        if (!out_world.is_alive(parent) || !out_world.set_parent(child, parent)) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Invalid parent reference or cycle in binary scene");
        }
    }
    out_world.propagate_transforms();
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void>
parse_json_parent_link(const core::JsonValue& ev, world::Entity child,
                       std::vector<std::pair<world::Entity, world::Entity>>& parent_links) {
    constexpr int64_t kMaxU32 = static_cast<int64_t>(std::numeric_limits<uint32_t>::max());
    const auto* p_idx = ev.find("parent_index");
    const auto* p_gen = ev.find("parent_generation");
    if (!p_idx && !p_gen) {
        return core::Result<void>::success();
    }
    if (p_idx) {
        if (!p_idx->is_int()) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Scene JSON 'parent_index' must be an integer");
        }
        const int64_t pi = p_idx->as_int();
        if (pi == -1) {
            if (p_gen && (!p_gen->is_int() || p_gen->as_int() != 0)) {
                return core::Error::make(
                    core::ErrorCode::ParseError,
                    "Root entity 'parent_generation' must be 0 when 'parent_index' is -1");
            }
            return core::Result<void>::success();
        }
        if (pi < 0 || pi > kMaxU32 || !p_gen || !p_gen->is_int() || p_gen->as_int() <= 0 ||
            p_gen->as_int() > kMaxU32) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Malformed parent reference in scene JSON");
        }
        parent_links.emplace_back(child, world::Entity{static_cast<uint32_t>(pi),
                                                       static_cast<uint32_t>(p_gen->as_int())});
        return core::Result<void>::success();
    }
    if (!p_gen->is_int() || p_gen->as_int() != 0) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Orphan 'parent_generation' without 'parent_index'");
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void>
deserialize_json_entity(const core::JsonValue& ev, world::World& out_world,
                        const core::TypeRegistry& registry,
                        std::vector<std::pair<world::Entity, world::Entity>>& parent_links) {
    if (!ev.is_object()) {
        return core::Error::make(core::ErrorCode::ParseError, "Entity entry must be a JSON object");
    }
    const auto* idx_v = ev.find("index");
    const auto* gen_v = ev.find("generation");
    constexpr int64_t kMaxU32 = static_cast<int64_t>(std::numeric_limits<uint32_t>::max());
    if (!idx_v || !gen_v || !idx_v->is_int() || !gen_v->is_int() || idx_v->as_int() < 0 ||
        idx_v->as_int() > kMaxU32 || gen_v->as_int() <= 0 || gen_v->as_int() > kMaxU32) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid entity header in JSON");
    }
    const world::Entity e{static_cast<uint32_t>(idx_v->as_int()),
                          static_cast<uint32_t>(gen_v->as_int())};
    if (!out_world.spawn_at_exact(e)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Duplicate or invalid entity ID in scene JSON");
    }
    if (auto pr = parse_json_parent_link(ev, e, parent_links); !pr) {
        return pr.error();
    }
    if (const auto* comps_v = ev.find("components")) {
        if (!comps_v->is_object()) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Entity 'components' must be a JSON object");
        }
        bool has_local_tf = false;
        for (const auto& [cname, cjson] : *comps_v->as_object()) {
            const core::TypeDescriptor* td = registry.find_by_name(cname);
            if (!td) {
                return core::Error::make(core::ErrorCode::NotFound,
                                         "Unregistered component in scene JSON: " + cname);
            }
            const world::ComponentId cid =
                detail::ensure_reflected_component_registered(out_world, *td);
            if (cid == world::kInvalidComponentId) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Component layout conflict: " + cname);
            }
            if (out_world.has_raw(e, cid)) {
                return core::Error::make(core::ErrorCode::ParseError,
                                         "Duplicate component record in scene: " + cname);
            }
            void* raw = out_world.add_raw(e, cid, nullptr);
            if (!raw) {
                return core::Error::make(core::ErrorCode::InternalError,
                                         "Failed allocating component from scene JSON");
            }
            if (auto r = detail::write_component_from_json(
                    *td, raw, cjson, registry, detail::PropertyWriteMode::SceneDeserialize);
                !r) {
                return r.error();
            }
            if (cname == "LocalTransform") {
                has_local_tf = true;
            }
        }
        if (has_local_tf) {
            (void)out_world.add<world::WorldTransform>(e, {});
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> deserialize_world_json_impl(const core::JsonValue& doc,
                                                             world::World& out_world,
                                                             const core::TypeRegistry& registry) {
    if (!doc.is_object()) {
        return core::Error::make(core::ErrorCode::ParseError, "Scene root must be a JSON object");
    }
    if (const auto* fmt = doc.find("format");
        fmt && (!fmt->is_string() || fmt->as_string() != "astral_scene")) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid scene JSON 'format'");
    }
    if (const auto* ver = doc.find("version"); ver && (!ver->is_int() || ver->as_int() != 1)) {
        return core::Error::make(core::ErrorCode::ParseError, "Unsupported scene JSON 'version'");
    }
    const auto* ent_arr_v = doc.find("entities");
    const auto* ent_arr = ent_arr_v ? ent_arr_v->as_array() : nullptr;
    if (!ent_arr) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Scene JSON missing 'entities' array");
    }
    if (ent_arr->size() > kMaxSceneEntities) {
        return core::Error::make(core::ErrorCode::OutOfRange, "Entity count exceeds scene limit");
    }
    std::vector<std::pair<world::Entity, world::Entity>> parent_links;
    for (const core::JsonValue& ev : *ent_arr) {
        if (auto r = deserialize_json_entity(ev, out_world, registry, parent_links); !r) {
            return r.error();
        }
    }
    for (const auto& [child, parent] : parent_links) {
        if (!out_world.is_alive(parent) || !out_world.set_parent(child, parent)) {
            return core::Error::make(core::ErrorCode::ParseError,
                                     "Invalid parent reference or cycle in scene JSON");
        }
    }
    out_world.propagate_transforms();
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> validate_staged_install(const world::World& staged,
                                                         world::World& out_world,
                                                         const core::TypeRegistry& registry,
                                                         std::span<const world::Entity> order) {
    for (const world::Entity e : order) {
        if (!out_world.can_spawn_at_exact(e)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Destination World slot is already occupied or retired: " +
                                         std::to_string(e.index));
        }
    }
    for (const world::ComponentMeta& meta : staged.registered_components()) {
        if (detail::is_hierarchy_internal_component(staged, meta.id)) {
            continue;
        }
        const core::TypeDescriptor* td = registry.find(meta.type_id);
        if (!td) {
            td = registry.find_by_name(meta.name);
        }
        if (!td || !detail::is_component_layout_compatible(meta, *td)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Staged component incompatible with TypeRegistry");
        }
        if (detail::ensure_reflected_component_registered(out_world, *td) ==
            world::kInvalidComponentId) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Destination World component layout conflict: " +
                                         std::string(td->name));
        }
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> install_from_staged_world(const world::World& staged,
                                                           world::World& out_world,
                                                           const core::TypeRegistry& registry) {
    const std::vector<world::Entity> order = collect_entities_in_hierarchy_order(staged);
    if (auto vr = validate_staged_install(staged, out_world, registry, order); !vr) {
        return vr.error();
    }

    std::vector<world::Entity> spawned;
    spawned.reserve(order.size());
    auto rollback = [&](core::Error err) -> core::Result<void> {
        for (auto it = spawned.rbegin(); it != spawned.rend(); ++it) {
            if (out_world.is_alive(*it)) {
                (void)out_world.despawn(*it, false);
            }
        }
        for (int pass = 0; pass < 8 && out_world.entity_count() > 0U; ++pass) {
            const std::vector<world::Entity> leftovers = out_world.all_entities();
            for (auto it = leftovers.rbegin(); it != leftovers.rend(); ++it) {
                if (out_world.is_alive(*it)) {
                    (void)out_world.despawn(*it, false);
                }
            }
        }
        return err;
    };

    for (const world::Entity e : order) {
        if (!out_world.spawn_at_exact(e)) {
            return rollback(core::Error::make(core::ErrorCode::InternalError,
                                              "Failed spawning destination entity"));
        }
        spawned.push_back(e);
        auto comps = collect_entity_reflected_comps(staged, registry, e);
        if (!comps) {
            return rollback(comps.error());
        }
        bool has_local_tf = false;
        for (const core::TypeDescriptor* td : comps.value()) {
            const world::ComponentId src_cid =
                detail::find_verified_reflected_component_id(staged, *td);
            const world::ComponentId dst_cid =
                detail::find_verified_reflected_component_id(out_world, *td);
            const void* src_raw =
                src_cid != world::kInvalidComponentId ? staged.get_raw(e, src_cid) : nullptr;
            if (!src_raw || dst_cid == world::kInvalidComponentId ||
                !out_world.add_raw(e, dst_cid, src_raw) || !out_world.is_alive(e) ||
                !out_world.has_raw(e, dst_cid)) {
                return rollback(
                    core::Error::make(core::ErrorCode::InternalError,
                                      "Destination World hook or storage rejected component: " +
                                          std::string(td->name)));
            }
            if (td->name == "LocalTransform") {
                has_local_tf = true;
            }
        }
        if (has_local_tf && !out_world.has<world::WorldTransform>(e)) {
            if (!out_world.add<world::WorldTransform>(e, {})) {
                return rollback(core::Error::make(core::ErrorCode::InternalError,
                                                  "Failed attaching WorldTransform"));
            }
        }
    }
    for (const world::Entity e : order) {
        if (const auto* co = staged.get<world::ChildOf>(e); co && co->parent.is_valid()) {
            if (!out_world.is_alive(co->parent) || !out_world.set_parent(e, co->parent)) {
                return rollback(core::Error::make(core::ErrorCode::InternalError,
                                                  "Destination World rejected parent hierarchy"));
            }
        }
    }
    out_world.propagate_transforms();
    return core::Result<void>::success();
}

} // namespace

core::Result<std::vector<uint8_t>> serialize_world_binary(const world::World& world,
                                                          const core::TypeRegistry& registry) {
    const std::vector<world::Entity> entities = collect_entities_in_hierarchy_order(world);
    if (entities.size() > kMaxSceneEntities) {
        return core::Error::make(core::ErrorCode::OutOfRange,
                                 "Entity count exceeds binary scene limit");
    }
    std::vector<uint8_t> out;
    write_u32(out, kSceneBinMagic);
    write_u32(out, kSceneBinVersion);
    write_u32(out, static_cast<uint32_t>(entities.size()));

    for (const world::Entity e : entities) {
        write_u32(out, e.index);
        write_u32(out, e.generation);
        const auto* co = world.get<world::ChildOf>(e);
        const world::Entity parent =
            (co && world.is_alive(co->parent)) ? co->parent : world::Entity{};
        write_u32(out, parent.index);
        write_u32(out, parent.generation);

        auto comps_res = collect_entity_reflected_comps(world, registry, e);
        if (!comps_res) {
            return comps_res.error();
        }
        const auto& comps = comps_res.value();
        if (comps.size() > kMaxSceneComps) {
            return core::Error::make(core::ErrorCode::OutOfRange,
                                     "Component count exceeds binary scene limit");
        }
        write_u32(out, static_cast<uint32_t>(comps.size()));
        for (const core::TypeDescriptor* td : comps) {
            const world::ComponentId cid = detail::find_verified_reflected_component_id(world, *td);
            const void* raw = world.get_raw(e, cid);
            auto bin = detail::capture_component_binary(*td, const_cast<void*>(raw), registry);
            if (!bin) {
                return bin.error();
            }
            write_u32(out, static_cast<uint32_t>(td->name.size()));
            out.insert(out.end(), td->name.begin(), td->name.end());
            write_u32(out, static_cast<uint32_t>(bin.value().size()));
            out.insert(out.end(), bin.value().begin(), bin.value().end());
        }
    }
    return out;
}

core::Result<void> deserialize_world_binary(std::span<const uint8_t> bytes, world::World& out_world,
                                            const core::TypeRegistry& registry) {
    if (out_world.entity_count() > 0U) {
        return core::Error::make(core::ErrorCode::AlreadyExists,
                                 "Target World must be empty before deserialization");
    }
    world::World staged_world(nullptr, kStagingWorldId);
    if (auto r = deserialize_world_binary_impl(bytes, staged_world, registry); !r) {
        return r.error();
    }
    return install_from_staged_world(staged_world, out_world, registry);
}

core::Result<core::JsonValue> serialize_world_json(const world::World& world,
                                                   const core::TypeRegistry& registry) {
    const std::vector<world::Entity> entities = collect_entities_in_hierarchy_order(world);
    if (entities.size() > kMaxSceneEntities) {
        return core::Error::make(core::ErrorCode::OutOfRange, "Entity count exceeds scene limit");
    }
    core::JsonValue::Array ent_arr;
    ent_arr.reserve(entities.size());
    for (const world::Entity e : entities) {
        core::JsonValue::Object eo;
        eo.emplace("index", core::JsonValue(e.index));
        eo.emplace("generation", core::JsonValue(e.generation));
        const auto* co = world.get<world::ChildOf>(e);
        if (co && world.is_alive(co->parent)) {
            eo.emplace("parent_index", core::JsonValue(static_cast<int64_t>(co->parent.index)));
            eo.emplace("parent_generation", core::JsonValue(co->parent.generation));
        } else {
            eo.emplace("parent_index", core::JsonValue(int64_t(-1)));
            eo.emplace("parent_generation", core::JsonValue(0U));
        }
        auto comps_res = collect_entity_reflected_comps(world, registry, e);
        if (!comps_res) {
            return comps_res.error();
        }
        if (comps_res.value().size() > kMaxSceneComps) {
            return core::Error::make(core::ErrorCode::OutOfRange,
                                     "Component count exceeds JSON scene limit");
        }
        core::JsonValue::Object comp_obj;
        for (const core::TypeDescriptor* td : comps_res.value()) {
            const world::ComponentId cid = detail::find_verified_reflected_component_id(world, *td);
            auto cj = detail::read_component_to_json(*td, world.get_raw(e, cid), registry);
            if (!cj) {
                return cj.error();
            }
            comp_obj.emplace(td->name, std::move(cj.value()));
        }
        eo.emplace("components", core::JsonValue(std::move(comp_obj)));
        ent_arr.emplace_back(std::move(eo));
    }
    core::JsonValue::Object root;
    root.emplace("format", core::JsonValue("astral_scene"));
    root.emplace("version", core::JsonValue(1));
    root.emplace("entities", core::JsonValue(std::move(ent_arr)));
    return core::JsonValue(std::move(root));
}

core::Result<void> deserialize_world_json(const core::JsonValue& doc, world::World& out_world,
                                          const core::TypeRegistry& registry) {
    if (out_world.entity_count() > 0U) {
        return core::Error::make(core::ErrorCode::AlreadyExists,
                                 "Target World must be empty before JSON deserialization");
    }
    world::World staged_world(nullptr, kStagingWorldId);
    if (auto r = deserialize_world_json_impl(doc, staged_world, registry); !r) {
        return r.error();
    }
    return install_from_staged_world(staged_world, out_world, registry);
}

} // namespace astral::editor_core
