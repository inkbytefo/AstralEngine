#include "astral/editor_core/pie_controller.hpp"

#include "astral/editor_core/scene_serializer.hpp"

#include <cmath>

namespace astral::editor_core {

namespace {

struct PieStepGuard {
    bool& in_step;
    bool& pending_stop;
    PieController& controller;

    PieStepGuard(bool& in_flag, bool& stop_flag, PieController& ctrl) noexcept
        : in_step(in_flag), pending_stop(stop_flag), controller(ctrl) {
        in_step = true;
        pending_stop = false;
    }

    ~PieStepGuard() noexcept {
        in_step = false;
        if (pending_stop) {
            controller.stop();
        }
    }
};

} // namespace

PieController::~PieController() {
    in_step_ = false;
    pending_stop_ = false;
    stop();
}

core::Result<void> PieController::start(const world::World& authoring_world,
                                        const core::TypeRegistry& registry,
                                        world::WorldId runtime_world_id) {
    if (state_ != PieState::Edit) {
        return core::Error::make(core::ErrorCode::AlreadyExists,
                                 "Play-in-Editor is already active");
    }
    if (runtime_world_id != 0U && runtime_world_id == authoring_world.id()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "PiE runtime world ID must differ from authoring world ID");
    }
    auto bin = serialize_world_binary(authoring_world, registry);
    if (!bin) {
        return bin.error();
    }
    auto fresh_world = std::make_unique<world::World>(nullptr, runtime_world_id);
    if (fresh_world->id() == authoring_world.id()) {
        const world::WorldId alt_id =
            (authoring_world.id() == 0xFFFFFFFFU) ? 1U : (authoring_world.id() + 1U);
        fresh_world = std::make_unique<world::World>(nullptr, alt_id);
    }
    if (auto r = deserialize_world_binary(bin.value(), *fresh_world, registry); !r) {
        return r.error();
    }
    runtime_world_ = std::move(fresh_world);
    step_count_ = 0U;
    elapsed_seconds_ = 0.0;
    pending_stop_ = false;
    state_ = PieState::Playing;
    return core::Result<void>::success();
}

core::Result<void> PieController::pause() {
    if (state_ != PieState::Playing) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "PiE must be Playing in order to pause");
    }
    state_ = PieState::Paused;
    return core::Result<void>::success();
}

core::Result<void> PieController::resume() {
    if (state_ != PieState::Paused) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "PiE must be Paused in order to resume");
    }
    state_ = PieState::Playing;
    return core::Result<void>::success();
}

core::Result<void> PieController::step(double fixed_dt, uint32_t frames) {
    if (in_step_) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Re-entrant PiE step is not allowed");
    }
    if (state_ == PieState::Edit || !runtime_world_) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "PiE must be active before stepping");
    }
    if (!std::isfinite(fixed_dt) || fixed_dt <= 0.0 || fixed_dt > 1.0 || frames == 0U ||
        frames > 10000U) {
        return core::Error::make(
            core::ErrorCode::InvalidArgument,
            "PiE step requires finite fixed_dt in (0, 1] and frames in [1, 10000]");
    }
    const PieStepGuard guard(in_step_, pending_stop_, *this);
    for (uint32_t i = 0U; i < frames; ++i) {
        if (pending_stop_ || !runtime_world_) {
            break;
        }
        const auto cb = step_callback_;
        if (cb && *cb) {
            (*cb)(*runtime_world_, fixed_dt);
        }
        if (pending_stop_ || !runtime_world_) {
            break;
        }
        runtime_world_->propagate_transforms();
        runtime_world_->advance_tick();
        ++step_count_;
        elapsed_seconds_ += fixed_dt;
    }
    return core::Result<void>::success();
}

void PieController::stop() noexcept {
    if (in_step_) {
        pending_stop_ = true;
        return;
    }
    pending_stop_ = false;
    runtime_world_.reset();
    step_count_ = 0U;
    elapsed_seconds_ = 0.0;
    state_ = PieState::Edit;
}

} // namespace astral::editor_core
