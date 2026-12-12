#pragma once

// Thin logging facade. Android forwards to pl::log::Logger (logcat, tag =
// logger name); Windows forwards to the LeviLamina mod logger. Messages use
// fmt syntax on both platforms: log.info("Item used: {}, player: {}", id, name).

#include <string>
#include <string_view>
#include <utility>

#include <fmt/format.h>

namespace core {

enum class LogLevel {
    Debug,
    Info,
    Warn,
    Error,
};

class Logger {
public:
    explicit Logger(std::string name) : mName(std::move(name)) {}

    [[nodiscard]] const std::string& name() const noexcept { return mName; }

    template <class... Args>
    void debug(fmt::format_string<Args...> format, Args&&... args) const {
        emit(LogLevel::Debug, format, std::forward<Args>(args)...);
    }
    template <class... Args>
    void info(fmt::format_string<Args...> format, Args&&... args) const {
        emit(LogLevel::Info, format, std::forward<Args>(args)...);
    }
    template <class... Args>
    void warn(fmt::format_string<Args...> format, Args&&... args) const {
        emit(LogLevel::Warn, format, std::forward<Args>(args)...);
    }
    template <class... Args>
    void error(fmt::format_string<Args...> format, Args&&... args) const {
        emit(LogLevel::Error, format, std::forward<Args>(args)...);
    }

    // Writes an already formatted line. Implemented by the platform backend.
    void write(LogLevel level, std::string_view message) const;

private:
    template <class... Args>
    void emit(LogLevel level, fmt::format_string<Args...> format, Args&&... args) const {
        try {
            write(level, fmt::format(format, std::forward<Args>(args)...));
        } catch (...) {
            write(LogLevel::Error, "<log formatting failed>");
        }
    }

    std::string mName;
};

// Logger named after the current mod (manifest name). Valid from load() on;
// before that it logs under "Core".
Logger& log();

// Core's own diagnostics (signature resolution, hook installation, ...).
Logger& coreLog();

}  // namespace core
