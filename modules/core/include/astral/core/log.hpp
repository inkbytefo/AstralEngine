#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace astral::core {

enum class LogLevel : uint8_t {
    Trace = 0,
    Debug,
    Info,
    Warn,
    Error,
    Fatal,
};

[[nodiscard]] constexpr std::string_view log_level_name(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    case LogLevel::Fatal:
        return "FATAL";
    }
    return "UNKNOWN";
}

class ILogSink {
public:
    virtual ~ILogSink() = default;
    virtual void write(LogLevel level, std::string_view category, std::string_view message) = 0;
};

class StderrLogSink final : public ILogSink {
public:
    void write(LogLevel level, std::string_view category, std::string_view message) override;
};

class Logger {
public:
    explicit Logger(LogLevel min_level = LogLevel::Info) noexcept : min_level_(min_level) {}

    void add_sink(ILogSink* sink);
    void remove_sink(ILogSink* sink);
    void set_min_level(LogLevel level) noexcept {
        min_level_.store(level, std::memory_order_relaxed);
    }
    [[nodiscard]] LogLevel min_level() const noexcept {
        return min_level_.load(std::memory_order_relaxed);
    }

    void log(LogLevel level, std::string_view category, std::string_view message) const;

    void trace(std::string_view cat, std::string_view msg) const { log(LogLevel::Trace, cat, msg); }
    void debug(std::string_view cat, std::string_view msg) const { log(LogLevel::Debug, cat, msg); }
    void info(std::string_view cat, std::string_view msg) const { log(LogLevel::Info, cat, msg); }
    void warn(std::string_view cat, std::string_view msg) const { log(LogLevel::Warn, cat, msg); }
    void error(std::string_view cat, std::string_view msg) const { log(LogLevel::Error, cat, msg); }
    void fatal(std::string_view cat, std::string_view msg) const { log(LogLevel::Fatal, cat, msg); }

private:
    mutable std::mutex mutex_;
    std::vector<ILogSink*> sinks_;
    std::atomic<LogLevel> min_level_{LogLevel::Info};
};

} // namespace astral::core
