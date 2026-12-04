#include "astral/core/math_geom.hpp"
#include "astral/world/components.hpp"

#include "editor_internal.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace astral::editor::detail {

namespace {

void append_quad(std::vector<render::RenderVertex>& verts, std::vector<uint32_t>& indices,
                 const std::array<math::Vec3, 4>& p, math::Vec3 n, math::Vec3 t) {
    const auto base = static_cast<uint32_t>(verts.size());
    constexpr float kUv[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (size_t i = 0U; i < 4U; ++i) {
        render::RenderVertex v{};
        v.position[0] = p[i].x;
        v.position[1] = p[i].y;
        v.position[2] = p[i].z;
        v.normal[0] = n.x;
        v.normal[1] = n.y;
        v.normal[2] = n.z;
        v.tangent[0] = t.x;
        v.tangent[1] = t.y;
        v.tangent[2] = t.z;
        v.tangent[3] = 1.0f;
        v.uv[0] = kUv[i][0];
        v.uv[1] = kUv[i][1];
        verts.push_back(v);
    }
    indices.insert(indices.end(), {base, base + 1U, base + 2U, base, base + 2U, base + 3U});
}

[[nodiscard]] core::Result<render::MeshProxyHandle> upload_unit_cube(render::RenderScene& scene) {
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> indices;
    verts.reserve(24U);
    indices.reserve(36U);
    constexpr float h = 0.5f;
    append_quad(verts, indices, {{{-h, -h, h}, {h, -h, h}, {h, h, h}, {-h, h, h}}},
                {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f});
    append_quad(verts, indices, {{{h, -h, -h}, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}}},
                {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f});
    append_quad(verts, indices, {{{-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h}}},
                {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    append_quad(verts, indices, {{{-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h}}},
                {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    append_quad(verts, indices, {{{h, -h, h}, {h, -h, -h}, {h, h, -h}, {h, h, h}}},
                {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
    append_quad(verts, indices, {{{-h, -h, -h}, {-h, -h, h}, {-h, h, h}, {-h, h, -h}}},
                {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    render::MeshUploadDesc desc{};
    desc.vertices = verts;
    desc.indices = indices;
    desc.bounds = math::AABB{{-h, -h, -h}, {h, h, h}};
    desc.debug_name = "EditorUnitCube";
    return scene.create_mesh(desc);
}

[[nodiscard]] core::Result<render::MeshProxyHandle> upload_unit_plane(render::RenderScene& scene) {
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> indices;
    constexpr float h = 0.5f;
    append_quad(verts, indices, {{{-h, 0.0f, h}, {h, 0.0f, h}, {h, 0.0f, -h}, {-h, 0.0f, -h}}},
                {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    render::MeshUploadDesc desc{};
    desc.vertices = verts;
    desc.indices = indices;
    desc.bounds = math::AABB{{-h, -0.02f, -h}, {h, 0.02f, h}};
    desc.debug_name = "EditorUnitPlane";
    return scene.create_mesh(desc);
}

[[nodiscard]] math::Mat4 compute_entity_world_matrix(const world::World& world,
                                                     world::Entity entity) noexcept {
    std::array<world::Entity, 64U> chain{};
    size_t depth = 0U;
    world::Entity cur = entity;
    while (cur.is_valid() && world.is_alive(cur) && depth < chain.size()) {
        chain[depth++] = cur;
        const auto* parent = world.get<world::ChildOf>(cur);
        cur = parent ? parent->parent : world::Entity{};
    }
    math::Mat4 world_mat = math::Mat4::identity();
    for (size_t i = depth; i > 0U; --i) {
        if (const auto* lt = world.get<world::LocalTransform>(chain[i - 1U])) {
            world_mat = world_mat * lt->value.to_matrix();
        }
    }
    return world_mat;
}

[[nodiscard]] bool is_selected(std::span<const world::Entity> selection,
                               world::Entity entity) noexcept {
    return std::find(selection.begin(), selection.end(), entity) != selection.end();
}

} // namespace

core::Result<void> EditorSceneSync::init(rhi::IDevice& device) {
    shutdown();
    scene_ = std::make_unique<render::RenderScene>(device);

    auto cm = upload_unit_cube(*scene_);
    if (!cm) {
        shutdown();
        return cm.error();
    }
    cube_mesh_ = cm.value();

    auto pm = upload_unit_plane(*scene_);
    if (!pm) {
        shutdown();
        return pm.error();
    }
    plane_mesh_ = pm.value();

    render::MaterialDesc def{};
    def.base_color_factor = {0.72f, 0.76f, 0.84f, 1.0f};
    def.metallic_factor = 0.25f;
    def.roughness_factor = 0.35f;
    def.clearcoat_factor = 0.25f;
    def.debug_name = "EditorDefaultMat";
    default_mat_ = scene_->create_material(def);

    render::MaterialDesc sel{};
    sel.base_color_factor = {0.98f, 0.62f, 0.18f, 1.0f};
    sel.emissive_factor = {0.95f, 0.45f, 0.08f};
    sel.emissive_strength = 0.45f;
    sel.metallic_factor = 0.35f;
    sel.roughness_factor = 0.25f;
    sel.clearcoat_factor = 0.5f;
    sel.debug_name = "EditorSelectedMat";
    selected_mat_ = scene_->create_material(sel);

    render::MaterialDesc flr{};
    flr.base_color_factor = {0.26f, 0.29f, 0.33f, 1.0f};
    flr.metallic_factor = 0.05f;
    flr.roughness_factor = 0.62f;
    flr.double_sided = true;
    flr.debug_name = "EditorFloorMat";
    floor_mat_ = scene_->create_material(flr);

    render::LightDesc key{};
    key.type = render::LightType::Directional;
    key.direction = math::normalize(math::Vec3{-0.55f, -0.82f, -0.45f});
    key.color = {1.0f, 0.96f, 0.90f};
    key.intensity = 3.2f;
    key.cast_shadows = true;
    (void)scene_->create_light(key);

    render::LightDesc fill{};
    fill.type = render::LightType::Point;
    fill.position = {-3.5f, 2.8f, 3.0f};
    fill.color = {0.55f, 0.75f, 1.0f};
    fill.intensity = 18.0f;
    fill.range = 18.0f;
    (void)scene_->create_light(fill);

    render::EnvironmentDesc env{};
    env.sky_zenith = {0.14f, 0.26f, 0.52f};
    env.sky_horizon = {0.52f, 0.60f, 0.72f};
    env.ground_color = {0.09f, 0.09f, 0.11f};
    env.intensity = 1.0f;
    scene_->set_environment(env);
    lights_initialized_ = true;
    return core::Result<void>::success();
}

void EditorSceneSync::shutdown() noexcept {
    active_objects_.clear();
    if (scene_) {
        scene_->clear();
        scene_.reset();
    }
    cube_mesh_ = {};
    plane_mesh_ = {};
    default_mat_ = {};
    selected_mat_ = {};
    floor_mat_ = {};
    lights_initialized_ = false;
}

void EditorSceneSync::sync_world(world::World& world, std::span<const world::Entity> selection) {
    if (!scene_ || !lights_initialized_) {
        return;
    }
    for (const auto obj : active_objects_) {
        scene_->destroy_object(obj);
    }
    active_objects_.clear();

    const std::vector<world::Entity> entities = world.all_entities();
    active_objects_.reserve(entities.size());
    for (const world::Entity e : entities) {
        if (!world.has<world::LocalTransform>(e)) {
            continue;
        }
        bool is_ground = false;
        if (const auto* nm = world.get<world::Name>(e)) {
            const std::string_view sv = nm->value;
            is_ground = (sv == "Ground" || sv == "Floor" || sv == "Playfield");
        }
        render::RenderObjectDesc od{};
        od.mesh = is_ground ? plane_mesh_ : cube_mesh_;
        od.material =
            is_selected(selection, e) ? selected_mat_ : (is_ground ? floor_mat_ : default_mat_);
        od.world_matrix = compute_entity_world_matrix(world, e);
        od.cast_shadows = !is_ground;
        od.visible = true;
        active_objects_.push_back(scene_->create_object(od));
    }
}

void populate_default_editor_scene(editor_core::EditorDocument& doc) {
    auto add_entity = [&](std::string name, math::Vec3 pos, math::Vec3 scale) -> world::Entity {
        auto spawned = doc.spawn_entity(std::move(name));
        if (!spawned) {
            return {};
        }
        core::JsonValue::Object tf;
        tf.emplace("position", core::JsonValue(core::JsonValue::Array{
                                   core::JsonValue(static_cast<double>(pos.x)),
                                   core::JsonValue(static_cast<double>(pos.y)),
                                   core::JsonValue(static_cast<double>(pos.z))}));
        tf.emplace("rotation", core::JsonValue(core::JsonValue::Array{
                                   core::JsonValue(0.0), core::JsonValue(0.0), core::JsonValue(0.0),
                                   core::JsonValue(1.0)}));
        tf.emplace("scale", core::JsonValue(core::JsonValue::Array{
                                core::JsonValue(static_cast<double>(scale.x)),
                                core::JsonValue(static_cast<double>(scale.y)),
                                core::JsonValue(static_cast<double>(scale.z))}));
        core::JsonValue::Object comp;
        comp.emplace("value", core::JsonValue(std::move(tf)));
        (void)doc.add_component(spawned.value(), "LocalTransform",
                                core::JsonValue(std::move(comp)));
        return spawned.value();
    };

    doc.begin_transaction("Create Default Scene");
    (void)add_entity("Ground", {0.0f, 0.0f, 0.0f}, {8.0f, 1.0f, 8.0f});
    const world::Entity hero = add_entity("HeroCube", {0.0f, 0.6f, 0.0f}, {1.2f, 1.2f, 1.2f});
    (void)add_entity("AccentCube", {2.1f, 0.45f, -0.8f}, {0.9f, 0.9f, 0.9f});
    (void)doc.commit_transaction();
    doc.commands().clear(doc.world());
    (void)doc.mark_saved();
    if (hero.is_valid()) {
        doc.select(std::span(&hero, 1U));
    }
}

} // namespace astral::editor::detail
