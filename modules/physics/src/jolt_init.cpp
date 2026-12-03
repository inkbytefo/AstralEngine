#include "jolt_init.hpp"

// clang-format off
#include <Jolt/Jolt.h>
// clang-format on

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/IssueReporting.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/RegisterTypes.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace astral::physics::detail {

namespace {

void jolt_trace_impl(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

#ifdef JPH_ENABLE_ASSERTS
bool jolt_assert_failed_impl(const char* expr, const char* msg, const char* file, JPH::uint line) {
    std::fprintf(stderr, "[JOLT ASSERT] %s:%u: (%s) %s\n", file, line, expr, msg ? msg : "");
    std::fflush(stderr);
    return true;
}
#endif

std::mutex& jolt_lifecycle_mutex() {
    static std::mutex m;
    return m;
}

uint32_t& jolt_ref_count() {
    static uint32_t count = 0U;
    return count;
}

} // namespace

JoltGlobalGuard::JoltGlobalGuard() {
    std::scoped_lock lock(jolt_lifecycle_mutex());
    if (jolt_ref_count() == 0U) {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = jolt_trace_impl;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = jolt_assert_failed_impl;
#endif
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }
    ++jolt_ref_count();
    active_ = true;
}

JoltGlobalGuard::~JoltGlobalGuard() {
    release();
}

JoltGlobalGuard::JoltGlobalGuard(JoltGlobalGuard&& other) noexcept : active_(other.active_) {
    other.active_ = false;
}

JoltGlobalGuard& JoltGlobalGuard::operator=(JoltGlobalGuard&& other) noexcept {
    if (this != &other) {
        release();
        active_ = other.active_;
        other.active_ = false;
    }
    return *this;
}

void JoltGlobalGuard::release() noexcept {
    if (!active_) {
        return;
    }
    std::scoped_lock lock(jolt_lifecycle_mutex());
    active_ = false;
    if (jolt_ref_count() > 0U) {
        --jolt_ref_count();
        if (jolt_ref_count() == 0U) {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    }
}

} // namespace astral::physics::detail
