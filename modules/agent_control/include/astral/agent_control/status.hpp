#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace astral::agent_control {

// Read-only engine status published once per frame so I/O threads answer engine.status without
// blocking the main thread (ADR-014).
struct EngineStatusSnapshot {
    uint64_t frame_index = 0U;
    double fps = 0.0;
    double frame_ms = 0.0;
    uint32_t entity_count = 0U;
    uint32_t validation_errors = 0U;
    float loading_progress = 1.0f;
    bool is_paused = false;
    bool is_headless = false;
    std::string active_scene;
    std::string engine_version = "4.0.0";
};

class StatusBuffer {
public:
    void publish(EngineStatusSnapshot snapshot) {
        std::scoped_lock lock(mutex_);
        snapshot_ = std::move(snapshot);
    }

    [[nodiscard]] EngineStatusSnapshot read() const {
        std::scoped_lock lock(mutex_);
        return snapshot_;
    }

private:
    mutable std::mutex mutex_;
    EngineStatusSnapshot snapshot_{};
};

} // namespace astral::agent_control
