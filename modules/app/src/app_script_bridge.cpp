#include "astral/app/script_bridge.hpp"

#include <string>

namespace astral::app {

namespace {

class InputAdapter final : public script::IScriptInput {
public:
    InputAdapter(platform::InputState& in, const platform::InputMap& map) noexcept
        : input_(in), map_(map) {}

    bool is_action_down(std::string_view action) const override {
        return input_.is_action_down(action, map_);
    }
    bool is_action_pressed(std::string_view action) const override {
        return input_.is_action_just_pressed(action);
    }
    float action_axis(std::string_view action) const override {
        return input_.action_value(action, map_);
    }

private:
    platform::InputState& input_;
    const platform::InputMap& map_;
};

class PhysicsAdapter final : public script::IScriptPhysics {
public:
    PhysicsAdapter(PhysicsBridge* pb, physics::PhysicsWorld* pw) noexcept
        : bridge_(pb), world_(pw) {}

    bool apply_impulse(world::Entity entity, const math::Vec3& impulse) override {
        if (!bridge_ || !world_) {
            return false;
        }
        const physics::BodyHandle body = bridge_->find_body(entity);
        return body.is_valid() && world_->add_impulse(body, impulse).ok();
    }

    bool set_linear_velocity(world::Entity entity, const math::Vec3& velocity) override {
        if (!bridge_ || !world_) {
            return false;
        }
        const physics::BodyHandle body = bridge_->find_body(entity);
        return body.is_valid() && world_->set_linear_velocity(body, velocity).ok();
    }

    math::Vec3 get_linear_velocity(world::Entity entity) const override {
        if (!bridge_ || !world_) {
            return math::Vec3::zero();
        }
        const physics::BodyHandle body = bridge_->find_body(entity);
        if (!body.is_valid()) {
            return math::Vec3::zero();
        }
        auto vel = world_->get_linear_velocity(body);
        return vel ? vel.value() : math::Vec3::zero();
    }

    bool set_hinge_target_angle(world::Entity entity, float angle_rad) override {
        if (!bridge_ || !world_) {
            return false;
        }
        const physics::ConstraintHandle ch = bridge_->find_hinge(entity);
        if (!ch.is_valid()) {
            return false;
        }
        return world_->set_hinge_motor_mode(ch, physics::MotorMode::Position).ok() &&
               world_->set_hinge_motor_target_angle(ch, angle_rad).ok();
    }

private:
    PhysicsBridge* bridge_ = nullptr;
    physics::PhysicsWorld* world_ = nullptr;
};

class AudioAdapter final : public script::IScriptAudio {
public:
    explicit AudioAdapter(AudioBridge* ab) noexcept : bridge_(ab) {}

    bool play_clip(std::string_view clip_name, const math::Vec3& position, bool spatial,
                   float gain_db, float pitch) override {
        if (!bridge_) {
            return false;
        }
        return bridge_->play_named(clip_name, position, spatial, gain_db, pitch).ok();
    }

private:
    AudioBridge* bridge_ = nullptr;
};

class LogAdapter final : public script::IScriptLog {
public:
    explicit LogAdapter(core::Logger& logger) noexcept : logger_(logger) {}

    void log(core::LogLevel level, std::string_view message) override {
        logger_.log(level, "script", message);
    }

private:
    core::Logger& logger_;
};

} // namespace

struct ScriptBridge::Impl {
    InputAdapter input;
    PhysicsAdapter physics;
    AudioAdapter audio;
    LogAdapter log;

    Impl(platform::InputState& in, const platform::InputMap& map, PhysicsBridge* pb,
         physics::PhysicsWorld* pw, AudioBridge* ab, core::Logger& logger) noexcept
        : input(in, map), physics(pb, pw), audio(ab), log(logger) {}
};

ScriptBridge::ScriptBridge(platform::InputState& input, const platform::InputMap& input_map,
                           PhysicsBridge* physics_bridge, physics::PhysicsWorld* physics,
                           AudioBridge* audio_bridge, core::Logger& logger)
    : impl_(std::make_unique<Impl>(input, input_map, physics_bridge, physics, audio_bridge,
                                   logger)) {}

ScriptBridge::~ScriptBridge() = default;

script::ScriptServices ScriptBridge::services() noexcept {
    if (!impl_) {
        return {};
    }
    return script::ScriptServices{&impl_->input, &impl_->physics, &impl_->audio, &impl_->log};
}

} // namespace astral::app
