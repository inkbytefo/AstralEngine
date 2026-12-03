#include "astral/app/physics_bridge.hpp"
#include "astral/script/types.hpp"
#include "astral/world/components.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace astral::app {

namespace {

[[nodiscard]] math::Vec3 extract_world_pos(const world::World& w, world::Entity e,
                                           const math::Transform& fallback) noexcept {
    if (const auto* lt = w.get<world::LocalTransform>(e)) {
        return lt->value.position;
    }
    return fallback.position;
}

} // namespace

PhysicsBridge::PhysicsBridge(world::World& world, physics::PhysicsWorld& physics)
    : world_(world), physics_(physics) {
    (void)world_.register_component<RigidBodyBinding>();
    (void)world_.register_component<HingeBinding>();
    (void)world_.register_component<SliderBinding>();
    (void)world_.register_component<RenderObjectBinding>();
}

void PhysicsBridge::bind_entity_body(world::Entity entity, physics::BodyHandle body,
                                     physics::MotionType motion_type, bool sync_transform_to_ecs) {
    if (!world_.is_alive(entity) || !physics_.body_exists(body)) {
        return;
    }
    const uint64_t packed_e = entity.pack();
    if (const auto prev_it = entity_to_body_.find(packed_e); prev_it != entity_to_body_.end()) {
        if (prev_it->second != body) {
            body_to_entity_.erase(prev_it->second.pack());
            if (physics_.body_exists(prev_it->second)) {
                physics_.set_user_data(prev_it->second, 0U);
            }
        }
    }
    const uint64_t packed_b = body.pack();
    if (const auto prev_ent = body_to_entity_.find(packed_b); prev_ent != body_to_entity_.end()) {
        if (prev_ent->second != entity) {
            entity_to_body_.erase(prev_ent->second.pack());
            if (world_.is_alive(prev_ent->second)) {
                (void)world_.remove<RigidBodyBinding>(prev_ent->second);
            }
        }
    }

    physics_.set_user_data(body, packed_e);
    entity_to_body_.insert_or_assign(packed_e, body);
    body_to_entity_.insert_or_assign(packed_b, entity);

    const RigidBodyBinding binding{body, motion_type, sync_transform_to_ecs};
    if (auto* existing = world_.get_mut<RigidBodyBinding>(entity)) {
        *existing = binding;
    } else {
        (void)world_.add<RigidBodyBinding>(entity, binding);
    }
}

void PhysicsBridge::unbind_entity_body(world::Entity entity) {
    const uint64_t packed_e = entity.pack();
    if (const auto it = entity_to_body_.find(packed_e); it != entity_to_body_.end()) {
        body_to_entity_.erase(it->second.pack());
        if (physics_.body_exists(it->second)) {
            physics_.set_user_data(it->second, 0U);
        }
        entity_to_body_.erase(it);
    }
    if (world_.is_alive(entity)) {
        (void)world_.remove<RigidBodyBinding>(entity);
    }
}

void PhysicsBridge::bind_entity_hinge(world::Entity entity, physics::ConstraintHandle constraint) {
    if (!world_.is_alive(entity) || !constraint.is_valid()) {
        return;
    }
    entity_to_hinge_.insert_or_assign(entity.pack(), constraint);
    if (auto* existing = world_.get_mut<HingeBinding>(entity)) {
        existing->constraint = constraint;
    } else {
        (void)world_.add<HingeBinding>(entity, HingeBinding{constraint});
    }
}

void PhysicsBridge::unbind_entity_hinge(world::Entity entity) {
    entity_to_hinge_.erase(entity.pack());
    if (world_.is_alive(entity)) {
        (void)world_.remove<HingeBinding>(entity);
    }
}

void PhysicsBridge::bind_entity_slider(world::Entity entity, physics::ConstraintHandle constraint) {
    if (!world_.is_alive(entity) || !constraint.is_valid()) {
        return;
    }
    entity_to_slider_.insert_or_assign(entity.pack(), constraint);
    if (auto* existing = world_.get_mut<SliderBinding>(entity)) {
        existing->constraint = constraint;
    } else {
        (void)world_.add<SliderBinding>(entity, SliderBinding{constraint});
    }
}

void PhysicsBridge::unbind_entity_slider(world::Entity entity) {
    entity_to_slider_.erase(entity.pack());
    if (world_.is_alive(entity)) {
        (void)world_.remove<SliderBinding>(entity);
    }
}

physics::BodyHandle PhysicsBridge::find_body(world::Entity entity) const noexcept {
    if (!world_.is_alive(entity)) {
        return {};
    }
    const auto it = entity_to_body_.find(entity.pack());
    if (it == entity_to_body_.end() || !physics_.body_exists(it->second)) {
        return {};
    }
    return it->second;
}

physics::ConstraintHandle PhysicsBridge::find_hinge(world::Entity entity) const noexcept {
    if (!world_.is_alive(entity)) {
        return {};
    }
    const auto it = entity_to_hinge_.find(entity.pack());
    return it != entity_to_hinge_.end() ? it->second : physics::ConstraintHandle{};
}

physics::ConstraintHandle PhysicsBridge::find_slider(world::Entity entity) const noexcept {
    if (!world_.is_alive(entity)) {
        return {};
    }
    const auto it = entity_to_slider_.find(entity.pack());
    return it != entity_to_slider_.end() ? it->second : physics::ConstraintHandle{};
}

world::Entity PhysicsBridge::find_entity(physics::BodyHandle body) const noexcept {
    if (!body.is_valid()) {
        return {};
    }
    const auto it = body_to_entity_.find(body.pack());
    if (it == body_to_entity_.end() || !world_.is_alive(it->second)) {
        return {};
    }
    return it->second;
}

void PhysicsBridge::prune_stale_bindings() {
    for (auto it = entity_to_body_.begin(); it != entity_to_body_.end();) {
        const world::Entity e = world::Entity::unpack(it->first);
        const bool alive = world_.is_alive(e);
        const bool exists = physics_.body_exists(it->second);
        if (!alive || !exists) {
            body_to_entity_.erase(it->second.pack());
            entity_to_hinge_.erase(it->first);
            entity_to_slider_.erase(it->first);
            if (alive && !exists) {
                (void)world_.remove<RigidBodyBinding>(e);
                (void)world_.remove<HingeBinding>(e);
                (void)world_.remove<SliderBinding>(e);
            } else if (!alive && exists) {
                physics_.set_user_data(it->second, 0U);
            }
            it = entity_to_body_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = entity_to_hinge_.begin(); it != entity_to_hinge_.end();) {
        if (!world_.is_alive(world::Entity::unpack(it->first))) {
            it = entity_to_hinge_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = entity_to_slider_.begin(); it != entity_to_slider_.end();) {
        if (!world_.is_alive(world::Entity::unpack(it->first))) {
            it = entity_to_slider_.erase(it);
        } else {
            ++it;
        }
    }
}

void PhysicsBridge::sync_to_physics(float fixed_dt) {
    prune_stale_bindings();
    for (const auto& [packed_e, body] : entity_to_body_) {
        const world::Entity e = world::Entity::unpack(packed_e);
        const auto* rb = world_.get<RigidBodyBinding>(e);
        if (!rb || rb->motion_type != physics::MotionType::Kinematic) {
            continue;
        }
        const auto* lt = world_.get<world::LocalTransform>(e);
        if (lt && fixed_dt > 0.0f && std::isfinite(fixed_dt)) {
            (void)physics_.move_kinematic(body, lt->value.position, lt->value.rotation, fixed_dt);
        }
    }
    physics_.flush_pending_bodies();
}

void PhysicsBridge::sync_from_physics() {
    for (const auto& [packed_e, body] : entity_to_body_) {
        const world::Entity e = world::Entity::unpack(packed_e);
        if (!world_.is_alive(e) || !physics_.body_exists(body)) {
            continue;
        }
        const auto* rb = world_.get<RigidBodyBinding>(e);
        if (!rb || rb->motion_type != physics::MotionType::Dynamic || !rb->sync_transform_to_ecs) {
            continue;
        }
        auto tr = physics_.get_transform(body);
        if (!tr) {
            continue;
        }
        if (auto* lt = world_.get_mut<world::LocalTransform>(e)) {
            lt->value.position = tr.value().position;
            lt->value.rotation = tr.value().rotation;
        }
    }

    auto resolve_ent = [this](physics::BodyHandle b, uint64_t ud) noexcept -> world::Entity {
        if (const world::Entity found = find_entity(b); found.is_valid()) {
            return found;
        }
        if (ud != 0U) {
            const world::Entity unpacked = world::Entity::unpack(ud);
            if (world_.is_alive(unpacked)) {
                return unpacked;
            }
        }
        return {};
    };

    auto& phys_ch = world_.events().channel<physics::ContactEvent>();
    auto& scr_ch = world_.events().channel<script::ScriptEvent>();
    uint32_t emitted_script = 0U;
    for (const physics::ContactEvent& ev : physics_.contact_events()) {
        ++total_contacts_;
        phys_ch.push(ev);
        if ((ev.type == physics::ContactEventType::Added ||
             ev.type == physics::ContactEventType::SensorEnter) &&
            emitted_script < 256U) {
            const world::Entity ent_a = resolve_ent(ev.body_a, ev.user_data_a);
            const world::Entity ent_b = resolve_ent(ev.body_b, ev.user_data_b);
            const world::Entity primary = ent_a.is_valid() ? ent_a : ent_b;
            const world::Entity other = ent_a.is_valid() ? ent_b : world::Entity{};

            script::ScriptEvent sev{};
            sev.name = (ev.type == physics::ContactEventType::Added) ? "PhysicsContact"
                                                                     : "PhysicsSensorEnter";
            sev.entity = primary;
            sev.payload.emplace_back("other_index",
                                     other.is_valid() ? static_cast<double>(other.index) : -1.0);
            sev.payload.emplace_back("impulse", static_cast<double>(ev.impulse_magnitude));
            sev.payload.emplace_back("point", ev.contact_point);
            sev.payload.emplace_back("normal", ev.contact_normal);
            sev.payload.emplace_back("tick", static_cast<double>(world_.current_tick()));
            scr_ch.push(std::move(sev));
            ++emitted_script;
        }
    }
}

void PhysicsBridge::sync_fti_to_render_scene(render::RenderScene& scene, float alpha) const {
    const float clamped = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
    world_.query<const RenderObjectBinding>().each(
        [&](world::Entity e, const RenderObjectBinding& bind) {
            if (!bind.object.is_valid()) {
                return;
            }
            math::Mat4 mat = math::Mat4::identity();
            const auto* rb = world_.get<RigidBodyBinding>(e);
            if (rb && physics_.body_exists(rb->body)) {
                if (auto tr = physics_.get_interpolated_transform(rb->body, clamped); tr.ok()) {
                    mat = math::Mat4::trs(tr.value().position, tr.value().rotation, bind.scale);
                    scene.update_object_transform(bind.object, mat);
                    return;
                }
            }
            if (const auto* wt = world_.get<world::WorldTransform>(e)) {
                mat = wt->matrix;
            } else if (const auto* lt = world_.get<world::LocalTransform>(e)) {
                mat = lt->value.to_matrix();
            }
            scene.update_object_transform(bind.object, mat);
        });
}

math::Transform PhysicsBridge::get_entity_visual_transform(world::Entity entity,
                                                           float alpha) const {
    if (!world_.is_alive(entity)) {
        return math::Transform::identity();
    }
    const float clamped = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
    if (const auto* rb = world_.get<RigidBodyBinding>(entity);
        rb && physics_.body_exists(rb->body)) {
        if (auto tr = physics_.get_interpolated_transform(rb->body, clamped); tr.ok()) {
            math::Transform out = tr.value();
            if (const auto* rob = world_.get<RenderObjectBinding>(entity)) {
                out.scale = rob->scale;
            } else if (const auto* lt = world_.get<world::LocalTransform>(entity)) {
                out.scale = lt->value.scale;
            }
            return out;
        }
    }
    if (const auto* lt = world_.get<world::LocalTransform>(entity)) {
        return lt->value;
    }
    return math::Transform{extract_world_pos(world_, entity, math::Transform::identity()),
                           math::Quat::identity(), math::Vec3::one()};
}

} // namespace astral::app
