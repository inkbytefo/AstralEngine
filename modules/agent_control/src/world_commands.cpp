#include "astral/agent_control/registry.hpp"
#include "astral/core/visitor.hpp"
#include "astral/world/components.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <limits>
#include <new>
#include <string>
#include <vector>

namespace astral::agent_control {

namespace {

[[nodiscard]] core::JsonValue make_entity_json(world::Entity e) {
    core::JsonValue::Object obj;
    const uint64_t packed = e.pack();
    if (packed <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        obj.emplace("entity", core::JsonValue(static_cast<int64_t>(packed)));
    } else {
        obj.emplace("entity", core::JsonValue(std::to_string(packed)));
    }
    obj.emplace("index", core::JsonValue(e.index));
    obj.emplace("generation", core::JsonValue(e.generation));
    return core::JsonValue(std::move(obj));
}

[[nodiscard]] core::Result<world::Entity, RpcError>
parse_entity_param(const core::JsonValue& params) {
    const auto* val = params.find("entity");
    if (!val) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing required 'entity' parameter");
    }
    if (val->is_int()) {
        const int64_t raw = val->as_int();
        if (raw < 0) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'entity' cannot be negative");
        }
        return world::Entity::unpack(static_cast<uint64_t>(raw));
    }
    if (val->is_string()) {
        const std::string_view sv = val->as_string();
        uint64_t packed = 0U;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), packed);
        if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid entity string ID");
        }
        return world::Entity::unpack(packed);
    }
    if (val->is_object()) {
        const auto* idx = val->find("index");
        const auto* gen = val->find("generation");
        constexpr int64_t kMaxU32 = static_cast<int64_t>(std::numeric_limits<uint32_t>::max());
        if (!idx || !gen || !idx->is_int() || !gen->is_int() || idx->as_int() < 0 ||
            idx->as_int() > kMaxU32 || gen->as_int() <= 0 || gen->as_int() > kMaxU32) {
            return RpcError::make(
                RpcErrorCode::kInvalidParams,
                "'entity' object requires uint32 'index' and positive uint32 'generation'");
        }
        return world::Entity{static_cast<uint32_t>(idx->as_int()),
                             static_cast<uint32_t>(gen->as_int())};
    }
    return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid 'entity' format");
}

[[nodiscard]] std::string_view field_kind_name(core::FieldKind kind) noexcept {
    switch (kind) {
    case core::FieldKind::Bool:
        return "bool";
    case core::FieldKind::Int32:
        return "i32";
    case core::FieldKind::UInt32:
        return "u32";
    case core::FieldKind::Int64:
        return "i64";
    case core::FieldKind::UInt64:
        return "u64";
    case core::FieldKind::Float:
        return "f32";
    case core::FieldKind::Double:
        return "f64";
    case core::FieldKind::String:
        return "string";
    case core::FieldKind::Vec2:
        return "vec2";
    case core::FieldKind::Vec3:
        return "vec3";
    case core::FieldKind::Vec4:
        return "vec4";
    case core::FieldKind::Quat:
        return "quat";
    case core::FieldKind::Color:
        return "color";
    case core::FieldKind::Transform:
        return "transform";
    case core::FieldKind::AssetId:
        return "asset_id";
    case core::FieldKind::Enum:
        return "enum";
    case core::FieldKind::Struct:
        return "struct";
    }
    return "unknown";
}

[[nodiscard]] bool json_matches_field_kind(core::FieldKind kind,
                                           const core::JsonValue& v) noexcept {
    switch (kind) {
    case core::FieldKind::Bool:
        return v.is_bool();
    case core::FieldKind::Int32:
    case core::FieldKind::UInt32:
    case core::FieldKind::Int64:
    case core::FieldKind::Enum:
        return v.is_int();
    case core::FieldKind::UInt64:
        return v.is_int() || v.is_string();
    case core::FieldKind::Float:
    case core::FieldKind::Double:
        return v.is_number();
    case core::FieldKind::String:
        return v.is_string();
    case core::FieldKind::Vec2:
    case core::FieldKind::Vec3:
    case core::FieldKind::Vec4:
    case core::FieldKind::Quat:
    case core::FieldKind::Color:
    case core::FieldKind::Transform:
    case core::FieldKind::AssetId:
    case core::FieldKind::Struct:
        return v.is_object();
    }
    return false;
}

[[nodiscard]] core::Result<void, RpcError>
validate_component_patch(const core::TypeDescriptor& desc, const core::JsonValue& patch) {
    const auto* obj = patch.as_object();
    if (!obj) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Component value must be a JSON object");
    }
    for (const auto& [key, val] : *obj) {
        const core::FieldDesc* f = desc.find_field(key);
        if (!f) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "Unknown field '" + key +
                                                                    "' on component " +
                                                                    std::string(desc.name));
        }
        if (core::has_flag(f->attr.flags, core::FieldAttrFlags::ReadOnly)) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "Field '" + key + "' is read-only");
        }
        if (!json_matches_field_kind(f->kind, val)) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "Type mismatch for field '" + key + "' (expected " +
                                      std::string(field_kind_name(f->kind)) + ")");
        }
    }
    return core::Result<void, RpcError>::success();
}

struct ScopedTypeBuffer {
    void* ptr = nullptr;
    size_t align = alignof(std::max_align_t);
    void (*destruct)(void*) noexcept = nullptr;
    bool constructed = false;

    ScopedTypeBuffer(size_t size, size_t alignment, void (*dtor)(void*) noexcept) : destruct(dtor) {
        const size_t min_align = std::max<size_t>(alignment, alignof(std::max_align_t));
        align = std::has_single_bit(min_align) ? min_align : std::bit_ceil(min_align);
        if (size > 0U) {
            ptr = ::operator new(size, std::align_val_t{align});
        }
    }

    ~ScopedTypeBuffer() {
        if (ptr) {
            if (constructed && destruct) {
                destruct(ptr);
            }
            ::operator delete(ptr, std::align_val_t{align});
        }
    }

    ScopedTypeBuffer(const ScopedTypeBuffer&) = delete;
    ScopedTypeBuffer& operator=(const ScopedTypeBuffer&) = delete;
};

[[nodiscard]] core::Result<core::JsonValue, RpcError>
serialize_component(const world::World& world, const core::TypeRegistry& types,
                    world::Entity entity, world::ComponentId cid) {
    const world::ComponentMeta* meta = world.find_component_meta(cid);
    if (!meta) {
        return RpcError::make(RpcErrorCode::kNotFound, "Component metadata not found");
    }
    if (!world.has_raw(entity, cid)) {
        return RpcError::make(RpcErrorCode::kNotFound,
                              "Entity does not have component: " + meta->name);
    }
    if (meta->size == 0U) {
        return core::JsonValue(core::JsonValue::Object{});
    }
    const void* raw = world.get_raw(entity, cid);
    if (!raw) {
        return RpcError::make(RpcErrorCode::kInternalError, "Component storage unavailable");
    }
    const core::TypeDescriptor* desc = types.find(meta->type_id);
    if (!desc) {
        desc = types.find_by_name(meta->name);
    }
    if (!desc) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Component is not reflected: " + meta->name);
    }
    if (desc->size != meta->size || desc->alignment != meta->alignment) {
        return RpcError::make(RpcErrorCode::kInternalError,
                              "Component layout mismatch with reflection: " + meta->name);
    }
    core::JsonWriteVisitor writer;
    writer.visit_reflected(*desc, const_cast<void*>(raw), &types);
    return writer.take_root();
}

[[nodiscard]] core::Result<void, RpcError>
apply_component_json(world::World& world, const core::TypeRegistry& types, world::Entity entity,
                     std::string_view comp_name, const core::JsonValue& val_json) {
    if (!val_json.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Component value must be a JSON object");
    }
    const core::TypeDescriptor* desc = types.find_by_name(comp_name);
    world::ComponentId cid = world.find_component_id_by_name(comp_name);
    if (cid == world::kInvalidComponentId && desc) {
        if (desc->is_enum) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "Enum type cannot be attached as a component: " +
                                      std::string(comp_name));
        }
        world::ComponentMeta meta;
        meta.type_id = desc->id;
        meta.name = std::string(desc->name);
        meta.size = desc->size;
        meta.alignment = desc->alignment;
        meta.is_trivially_relocatable = desc->is_trivially_relocatable;
        meta.vtable = desc->vtable;
        cid = world.register_dynamic_component(std::move(meta));
    }
    if (cid == world::kInvalidComponentId) {
        return RpcError::make(RpcErrorCode::kNotFound,
                              "Unknown component: " + std::string(comp_name));
    }
    const world::ComponentMeta* meta = world.find_component_meta(cid);
    if (!desc && meta) {
        desc = types.find(meta->type_id);
    }
    if (!meta || !desc || desc->is_enum) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Component is not reflected for write: " + std::string(comp_name));
    }
    if (meta->size != desc->size || meta->alignment != desc->alignment) {
        return RpcError::make(RpcErrorCode::kInternalError,
                              "Component layout mismatch with reflection: " +
                                  std::string(comp_name));
    }
    if (auto valid = validate_component_patch(*desc, val_json); !valid) {
        return std::move(valid.error());
    }
    if (desc->size == 0U) {
        (void)world.add_move_raw(entity, cid, nullptr);
        return world.has_raw(entity, cid)
                   ? core::Result<void, RpcError>::success()
                   : core::Result<void, RpcError>(RpcError::make(
                         RpcErrorCode::kInternalError,
                         "Failed to attach zero-sized component: " + std::string(comp_name)));
    }
    if (!desc->vtable.construct || !desc->vtable.destruct) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Component missing construct/destruct vtable");
    }

    ScopedTypeBuffer buf(desc->size, desc->alignment, desc->vtable.destruct);
    if (const void* existing = world.get_raw(entity, cid)) {
        if (!desc->vtable.copy_construct) {
            return RpcError::make(RpcErrorCode::kInternalError, "Component cannot be copied");
        }
        desc->vtable.copy_construct(buf.ptr, existing);
    } else {
        desc->vtable.construct(buf.ptr);
    }
    buf.constructed = true;

    core::JsonReadVisitor reader(val_json);
    (void)reader.visit_reflected(*desc, buf.ptr, &types);
    if (!world.add_move_raw(entity, cid, buf.ptr)) {
        return RpcError::make(RpcErrorCode::kInternalError,
                              "Failed to attach component: " + std::string(comp_name));
    }
    return core::Result<void, RpcError>::success();
}

[[nodiscard]] core::JsonValue::Array collect_entity_component_names(const world::World& world,
                                                                    world::Entity e) {
    core::JsonValue::Array names;
    for (const auto& meta : world.registered_components()) {
        if (world.has_raw(e, meta.id)) {
            names.emplace_back(meta.name);
        }
    }
    return names;
}

[[nodiscard]] core::Result<core::JsonValue, RpcError> handle_list_entities(const core::JsonValue&,
                                                                           const RpcContext& ctx) {
    if (!ctx.world) {
        return RpcError::make(RpcErrorCode::kNotReady, "World is not available");
    }
    core::JsonValue::Array list;
    for (const world::Entity e : ctx.world->all_entities()) {
        core::JsonValue::Object item = std::move(*make_entity_json(e).as_object());
        if (const auto* n = ctx.world->get<world::Name>(e)) {
            item.emplace("name", core::JsonValue(n->value));
        }
        item.emplace("components", core::JsonValue(collect_entity_component_names(*ctx.world, e)));
        list.emplace_back(std::move(item));
    }
    core::JsonValue::Object out;
    out.emplace("entities", core::JsonValue(std::move(list)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<void, RpcError>
parse_component_filter(const world::World& world, const core::JsonValue& params,
                       std::string_view key, std::vector<world::ComponentId>& out,
                       bool* out_impossible) {
    const auto* arr = params.find(key);
    if (!arr) {
        return core::Result<void, RpcError>::success();
    }
    if (!arr->is_array()) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "'" + std::string(key) + "' must be an array of strings");
    }
    for (const auto& item : *arr->as_array()) {
        if (!item.is_string()) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'" + std::string(key) + "' entries must be strings");
        }
        const world::ComponentId cid = world.find_component_id_by_name(item.as_string());
        if (cid == world::kInvalidComponentId) {
            if (out_impossible) {
                *out_impossible = true;
            }
        } else {
            out.push_back(cid);
        }
    }
    return core::Result<void, RpcError>::success();
}

[[nodiscard]] core::Result<core::JsonValue, RpcError> handle_query(const core::JsonValue& params,
                                                                   const RpcContext& ctx) {
    if (!ctx.world || !ctx.types) {
        return RpcError::make(RpcErrorCode::kNotReady, "World or TypeRegistry missing");
    }
    std::vector<world::ComponentId> with_cids;
    std::vector<world::ComponentId> without_cids;
    bool impossible = false;
    if (auto r = parse_component_filter(*ctx.world, params, "with", with_cids, &impossible); !r) {
        return std::move(r.error());
    }
    if (auto r = parse_component_filter(*ctx.world, params, "without", without_cids, nullptr); !r) {
        return std::move(r.error());
    }
    bool include_data = false;
    if (const auto* inc = params.find("include_data")) {
        if (!inc->is_bool()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'include_data' must be a boolean");
        }
        include_data = inc->as_bool();
    }

    core::JsonValue::Array matches;
    if (!impossible) {
        for (const world::Entity e : ctx.world->all_entities()) {
            bool ok = true;
            for (const world::ComponentId cid : with_cids) {
                ok = ok && ctx.world->has_raw(e, cid);
            }
            for (const world::ComponentId cid : without_cids) {
                ok = ok && !ctx.world->has_raw(e, cid);
            }
            if (!ok) {
                continue;
            }
            core::JsonValue::Object entry = std::move(*make_entity_json(e).as_object());
            if (const auto* n = ctx.world->get<world::Name>(e)) {
                entry.emplace("name", core::JsonValue(n->value));
            }
            if (include_data) {
                core::JsonValue::Object comp_data;
                for (const world::ComponentId cid : with_cids) {
                    if (auto serialized = serialize_component(*ctx.world, *ctx.types, e, cid)) {
                        comp_data.emplace(ctx.world->find_component_meta(cid)->name,
                                          std::move(serialized.value()));
                    }
                }
                entry.emplace("data", core::JsonValue(std::move(comp_data)));
            }
            matches.emplace_back(std::move(entry));
        }
    }
    core::JsonValue::Object out;
    out.emplace("entities", core::JsonValue(std::move(matches)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, RpcError>
handle_get_component(const core::JsonValue& params, const RpcContext& ctx) {
    if (!ctx.world || !ctx.types) {
        return RpcError::make(RpcErrorCode::kNotReady, "World or TypeRegistry missing");
    }
    auto entity = parse_entity_param(params);
    if (!entity) {
        return std::move(entity.error());
    }
    if (!ctx.world->is_alive(entity.value())) {
        return RpcError::make(RpcErrorCode::kNotFound, "Entity is not alive");
    }
    const auto* comp_val = params.find("component");
    if (!comp_val || !comp_val->is_string() || comp_val->as_string().empty()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing required 'component' name");
    }
    const world::ComponentId cid = ctx.world->find_component_id_by_name(comp_val->as_string());
    if (cid == world::kInvalidComponentId) {
        return RpcError::make(RpcErrorCode::kNotFound,
                              "Unknown component: " + std::string(comp_val->as_string()));
    }
    return serialize_component(*ctx.world, *ctx.types, entity.value(), cid);
}

[[nodiscard]] core::Result<core::JsonValue, RpcError>
handle_set_component(const core::JsonValue& params, const RpcContext& ctx) {
    if (!ctx.world || !ctx.types) {
        return RpcError::make(RpcErrorCode::kNotReady, "World or TypeRegistry missing");
    }
    auto entity = parse_entity_param(params);
    if (!entity) {
        return std::move(entity.error());
    }
    if (!ctx.world->is_alive(entity.value())) {
        return RpcError::make(RpcErrorCode::kNotFound, "Entity is not alive");
    }
    const auto* comp_val = params.find("component");
    const auto* data_val = params.find("value");
    if (!comp_val || !comp_val->is_string() || !data_val) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Requires 'component' string and 'value' object");
    }
    auto res = apply_component_json(*ctx.world, *ctx.types, entity.value(), comp_val->as_string(),
                                    *data_val);
    if (!res) {
        return std::move(res.error());
    }
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, RpcError> handle_spawn(const core::JsonValue& params,
                                                                   const RpcContext& ctx) {
    if (!ctx.world || !ctx.types) {
        return RpcError::make(RpcErrorCode::kNotReady, "World or TypeRegistry missing");
    }
    const auto* name_val = params.find("name");
    if (name_val && !name_val->is_string()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'name' must be a string");
    }
    const auto* comps_val = params.find("components");
    if (comps_val && !comps_val->is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'components' must be a JSON object");
    }
    const world::Entity e = ctx.world->spawn();
    if (name_val) {
        ctx.world->add<world::Name>(e, world::Name{std::string(name_val->as_string())});
    }
    if (comps_val) {
        for (const auto& [comp_name, comp_json] : *comps_val->as_object()) {
            auto res = apply_component_json(*ctx.world, *ctx.types, e, comp_name, comp_json);
            if (!res) {
                ctx.world->despawn(e);
                return std::move(res.error());
            }
        }
    }
    return make_entity_json(e);
}

[[nodiscard]] core::Result<core::JsonValue, RpcError> handle_despawn(const core::JsonValue& params,
                                                                     const RpcContext& ctx) {
    if (!ctx.world) {
        return RpcError::make(RpcErrorCode::kNotReady, "World is not available");
    }
    auto entity = parse_entity_param(params);
    if (!entity) {
        return std::move(entity.error());
    }
    if (!ctx.world->despawn(entity.value())) {
        return RpcError::make(RpcErrorCode::kNotFound, "Entity not found or not alive");
    }
    core::JsonValue::Object out;
    out.emplace("despawned", core::JsonValue(true));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, RpcError> handle_list_types(const core::JsonValue&,
                                                                        const RpcContext& ctx) {
    if (!ctx.types) {
        return RpcError::make(RpcErrorCode::kNotReady, "TypeRegistry is not available");
    }
    core::JsonValue::Array types_arr;
    auto all = ctx.types->all_types();
    std::sort(all.begin(), all.end(),
              [](const core::TypeDescriptor* a, const core::TypeDescriptor* b) {
                  return a->name < b->name;
              });
    for (const core::TypeDescriptor* desc : all) {
        core::JsonValue::Object t_obj;
        t_obj.emplace("name", core::JsonValue(desc->name));
        t_obj.emplace("size", core::JsonValue(static_cast<int64_t>(desc->size)));
        t_obj.emplace("is_enum", core::JsonValue(desc->is_enum));
        core::JsonValue::Array fields_arr;
        for (const auto& f : desc->fields) {
            core::JsonValue::Object f_obj;
            f_obj.emplace("name", core::JsonValue(f.name));
            f_obj.emplace("kind", core::JsonValue(field_kind_name(f.kind)));
            f_obj.emplace("read_only", core::JsonValue(core::has_flag(
                                           f.attr.flags, core::FieldAttrFlags::ReadOnly)));
            fields_arr.emplace_back(std::move(f_obj));
        }
        t_obj.emplace("fields", core::JsonValue(std::move(fields_arr)));
        types_arr.emplace_back(std::move(t_obj));
    }
    core::JsonValue::Object out;
    out.emplace("types", core::JsonValue(std::move(types_arr)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::JsonValue
make_schema(std::initializer_list<std::pair<const char*, const char*>> props,
            std::initializer_list<const char*> req = {}) {
    core::JsonValue::Object p_obj;
    for (const auto& [k, type_name] : props) {
        core::JsonValue::Object field;
        field.emplace("type", core::JsonValue(type_name));
        p_obj.emplace(k, core::JsonValue(std::move(field)));
    }
    core::JsonValue::Object schema;
    schema.emplace("type", core::JsonValue("object"));
    schema.emplace("properties", core::JsonValue(std::move(p_obj)));
    if (req.size() > 0U) {
        core::JsonValue::Array req_arr;
        for (const char* r : req) {
            req_arr.emplace_back(r);
        }
        schema.emplace("required", core::JsonValue(std::move(req_arr)));
    }
    return core::JsonValue(std::move(schema));
}

} // namespace

void register_builtin_world_methods(CommandRegistry& registry) {
    registry.register_method(
        MethodSpec{.name = "world.list_entities",
                   .description = "Lists all live entities with their names and component names.",
                   .main_thread = true},
        &handle_list_entities);

    registry.register_method(
        MethodSpec{.name = "world.query",
                   .description = "Queries entities matching with/without component name filters.",
                   .input_schema = make_schema(
                       {{"with", "array"}, {"without", "array"}, {"include_data", "boolean"}}),
                   .main_thread = true},
        &handle_query);

    registry.register_method(
        MethodSpec{.name = "world.get_component",
                   .description = "Reads a reflected component from an entity as JSON.",
                   .input_schema = make_schema({{"entity", "integer"}, {"component", "string"}},
                                               {"entity", "component"}),
                   .main_thread = true},
        &handle_get_component);

    registry.register_method(
        MethodSpec{.name = "world.set_component",
                   .description = "Attaches or updates a reflected component on an entity.",
                   .input_schema = make_schema(
                       {{"entity", "integer"}, {"component", "string"}, {"value", "object"}},
                       {"entity", "component", "value"}),
                   .main_thread = true},
        &handle_set_component);

    registry.register_method(
        MethodSpec{.name = "world.spawn",
                   .description = "Spawns an entity with optional name and reflected components.",
                   .input_schema = make_schema({{"name", "string"}, {"components", "object"}}),
                   .main_thread = true},
        &handle_spawn);

    registry.register_method(
        MethodSpec{.name = "world.despawn",
                   .description = "Despawns an entity and its child hierarchy.",
                   .input_schema = make_schema({{"entity", "integer"}}, {"entity"}),
                   .main_thread = true},
        &handle_despawn);

    registry.register_method(
        MethodSpec{.name = "world.list_types",
                   .description = "Lists all reflected C++ component types and their fields.",
                   .main_thread = true},
        &handle_list_types);
}

} // namespace astral::agent_control
