#include "astral/core/profiler.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <functional>
#include <thread>

namespace astral::core {

namespace {

[[nodiscard]] uint32_t current_thread_hash() noexcept {
    return static_cast<uint32_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

void append_json_escaped(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const char ch : text) {
        const unsigned char u = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (u < 0x20U) {
                std::array<char, 7> esc{};
                std::snprintf(esc.data(), esc.size(), "\\u%04x", static_cast<unsigned>(u));
                out += esc.data();
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    out.push_back('"');
}

void append_double_fixed3(std::string& out, double value) {
    std::array<char, 64> buf{};
    const auto res =
        std::to_chars(buf.data(), buf.data() + buf.size(), value, std::chars_format::fixed, 3);
    if (res.ec == std::errc{}) {
        out.append(buf.data(), static_cast<size_t>(res.ptr - buf.data()));
    } else {
        out += "0.000";
    }
}

} // namespace

Profiler::Profiler(const ITimeSource& clock, size_t max_events)
    : clock_(clock), max_events_(max_events) {
    events_.reserve(std::min<size_t>(max_events, 4096U));
}

void Profiler::record(std::string_view name, std::string_view category, uint64_t start_ns,
                      uint64_t duration_ns) {
    if (!enabled_.load(std::memory_order_relaxed)) {
        return;
    }
    std::scoped_lock lock(mutex_);
    if (events_.size() >= max_events_) {
        return;
    }
    events_.push_back(ProfileEvent{name, category, start_ns, duration_ns, current_thread_hash()});
}

std::vector<ProfileEvent> Profiler::snapshot() const {
    std::scoped_lock lock(mutex_);
    return events_;
}

void Profiler::clear() {
    std::scoped_lock lock(mutex_);
    events_.clear();
}

std::string Profiler::export_chrome_trace_json() const {
    const auto copy = snapshot();
    std::string out = "{\"traceEvents\":[";
    for (size_t i = 0; i < copy.size(); ++i) {
        if (i > 0U) {
            out.push_back(',');
        }
        const ProfileEvent& e = copy[i];
        out += "{\"name\":";
        append_json_escaped(out, e.name);
        out += ",\"cat\":";
        append_json_escaped(out, e.category);
        out += ",\"ph\":\"X\",\"ts\":";
        append_double_fixed3(out, static_cast<double>(e.start_ns) * 1.0e-3);
        out += ",\"dur\":";
        append_double_fixed3(out, static_cast<double>(e.duration_ns) * 1.0e-3);
        out += ",\"pid\":1,\"tid\":";
        out += std::to_string(e.thread_id);
        out.push_back('}');
    }
    out += "]}";
    return out;
}

ProfileScope::ProfileScope(Profiler* profiler, std::string_view name,
                           std::string_view category) noexcept
    : name_(name), category_(category) {
    if (profiler && profiler->is_enabled()) {
        profiler_ = profiler;
        start_ns_ = profiler_->clock().now_ns();
    }
}

ProfileScope::~ProfileScope() {
    if (profiler_ && profiler_->is_enabled()) {
        const uint64_t end_ns = profiler_->clock().now_ns();
        profiler_->record(name_, category_, start_ns_,
                          end_ns >= start_ns_ ? (end_ns - start_ns_) : 0ULL);
    }
}

} // namespace astral::core
