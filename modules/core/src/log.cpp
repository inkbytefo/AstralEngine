#include "astral/core/log.hpp"

#include <algorithm>
#include <iostream>

namespace astral::core {

void StderrLogSink::write(LogLevel level, std::string_view category, std::string_view message) {
    std::cerr << "[" << log_level_name(level) << "][" << category << "] " << message << "\n";
}

void Logger::add_sink(ILogSink* sink) {
    if (!sink) {
        return;
    }
    std::scoped_lock lock(mutex_);
    if (std::find(sinks_.begin(), sinks_.end(), sink) == sinks_.end()) {
        sinks_.push_back(sink);
    }
}

void Logger::remove_sink(ILogSink* sink) {
    std::scoped_lock lock(mutex_);
    sinks_.erase(std::remove(sinks_.begin(), sinks_.end(), sink), sinks_.end());
}

void Logger::log(LogLevel level, std::string_view category, std::string_view message) const {
    if (static_cast<uint8_t>(level) <
        static_cast<uint8_t>(min_level_.load(std::memory_order_relaxed))) {
        return;
    }
    std::scoped_lock lock(mutex_);
    for (ILogSink* sink : sinks_) {
        sink->write(level, category, message);
    }
}

} // namespace astral::core
