#pragma once

namespace astral::physics::detail {

// Process-wide ref-counted RAII lifecycle guard for Jolt's required global Factory/Types
// registration (ADR-009 Section 5). Thread-safe; allows multiple PhysicsWorld instances and
// sequential tests with zero leaks.
class JoltGlobalGuard {
public:
    JoltGlobalGuard();
    ~JoltGlobalGuard();

    JoltGlobalGuard(const JoltGlobalGuard&) = delete;
    JoltGlobalGuard& operator=(const JoltGlobalGuard&) = delete;
    JoltGlobalGuard(JoltGlobalGuard&& other) noexcept;
    JoltGlobalGuard& operator=(JoltGlobalGuard&& other) noexcept;

private:
    void release() noexcept;
    bool active_ = false;
};

} // namespace astral::physics::detail
