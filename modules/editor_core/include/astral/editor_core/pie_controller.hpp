#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/editor_core/types.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace astral::editor_core {

// Play-in-Editor (PiE) state machine managing Edit -> Playing -> Paused -> Step -> Edit.
// Snapshots the authoring World into an isolated runtime World via binary Visitor so play runs
// never mutate authoring state (ADR-013).
class PieController {
public:
    using StepCallback = std::function<void(world::World&, double)>;

    PieController() = default;
    ~PieController();

    PieController(const PieController&) = delete;
    PieController& operator=(const PieController&) = delete;

    [[nodiscard]] core::Result<void> start(const world::World& authoring_world,
                                           const core::TypeRegistry& registry,
                                           world::WorldId runtime_world_id = 0U);
    [[nodiscard]] core::Result<void> pause();
    [[nodiscard]] core::Result<void> resume();
    [[nodiscard]] core::Result<void> step(double fixed_dt = 1.0 / 60.0, uint32_t frames = 1U);
    void stop() noexcept;

    [[nodiscard]] PieState state() const noexcept { return state_; }
    [[nodiscard]] bool is_active() const noexcept { return state_ != PieState::Edit; }
    [[nodiscard]] world::World* runtime_world() noexcept { return runtime_world_.get(); }
    [[nodiscard]] const world::World* runtime_world() const noexcept {
        return runtime_world_.get();
    }
    [[nodiscard]] uint64_t step_count() const noexcept { return step_count_; }
    [[nodiscard]] double elapsed_seconds() const noexcept { return elapsed_seconds_; }

    void set_step_callback(StepCallback cb) {
        step_callback_ = cb ? std::make_shared<StepCallback>(std::move(cb)) : nullptr;
    }

private:
    PieState state_ = PieState::Edit;
    std::unique_ptr<world::World> runtime_world_;
    uint64_t step_count_ = 0U;
    double elapsed_seconds_ = 0.0;
    std::shared_ptr<StepCallback> step_callback_;
    bool in_step_ = false;
    bool pending_stop_ = false;
};

} // namespace astral::editor_core
