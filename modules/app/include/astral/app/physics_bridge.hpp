#pragma once

#include "astral/core/math.hpp"
#include "astral/physics/physics_world.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <unordered_map>

namespace astral::app {

struct RigidBodyBinding {
    physics::BodyHandle body{};
    physics::MotionType motion_type = physics::MotionType::Dynamic;
    bool sync_transform_to_ecs = true;
};

struct HingeBinding {
    physics::ConstraintHandle constraint{};
};

struct SliderBinding {
    physics::ConstraintHandle constraint{};
};

// Binds an entity to a RenderScene object and provides the visual scale when computing world
// transforms from physics poses (when no RigidBodyBinding exists, WorldTransform / LocalTransform
// provides scale directly).
struct RenderObjectBinding {
    render::RenderObjectHandle object{};
    math::Vec3 scale = math::Vec3::one();
};

// Layer 3 bridge synchronizing ECS entities/transforms with Layer 1 PhysicsWorld and FTI
// interpolation into Layer 2 RenderScene (ADR-015). Zero Jolt headers in public headers.
class PhysicsBridge {
public:
    explicit PhysicsBridge(world::World& world, physics::PhysicsWorld& physics);

    void bind_entity_body(world::Entity entity, physics::BodyHandle body,
                          physics::MotionType motion_type = physics::MotionType::Dynamic,
                          bool sync_transform_to_ecs = true);
    void unbind_entity_body(world::Entity entity);

    void bind_entity_hinge(world::Entity entity, physics::ConstraintHandle constraint);
    void unbind_entity_hinge(world::Entity entity);

    void bind_entity_slider(world::Entity entity, physics::ConstraintHandle constraint);
    void unbind_entity_slider(world::Entity entity);

    [[nodiscard]] physics::BodyHandle find_body(world::Entity entity) const noexcept;
    [[nodiscard]] physics::ConstraintHandle find_hinge(world::Entity entity) const noexcept;
    [[nodiscard]] physics::ConstraintHandle find_slider(world::Entity entity) const noexcept;
    [[nodiscard]] world::Entity find_entity(physics::BodyHandle body) const noexcept;

    void sync_to_physics(float fixed_dt);
    void sync_from_physics();
    void sync_fti_to_render_scene(render::RenderScene& scene, float alpha) const;

    [[nodiscard]] math::Transform get_entity_visual_transform(world::Entity entity,
                                                              float alpha) const;
    [[nodiscard]] uint64_t total_contact_events() const noexcept { return total_contacts_; }

private:
    void prune_stale_bindings();

    world::World& world_;
    physics::PhysicsWorld& physics_;
    std::unordered_map<uint64_t, physics::BodyHandle> entity_to_body_;
    std::unordered_map<uint64_t, world::Entity> body_to_entity_;
    std::unordered_map<uint64_t, physics::ConstraintHandle> entity_to_hinge_;
    std::unordered_map<uint64_t, physics::ConstraintHandle> entity_to_slider_;
    uint64_t total_contacts_ = 0U;
};

} // namespace astral::app
