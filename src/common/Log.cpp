#include <atomic>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "core/Log.hpp"

namespace core {
namespace {

std::atomic<int> gMinLevel{static_cast<int>(LogLevel::Info)};

}  // namespace

void Logger::write(LogLevel level, std::string_view message) const {
    if (!detail::logLevelEnabled(level)) return;
    try {
        backend::logWrite(mName, level, message);
    } catch (...) {
    }
}

Logger& log() {
    static Logger instance("Core");
    return instance;
}

Logger& coreLog() {
    static Logger instance("Core");
    return instance;
}

namespace detail {

void configureLoggers(const std::string& modName, bool debug) {
    gMinLevel.store(static_cast<int>(debug ? LogLevel::Debug : LogLevel::Info), std::memory_order_relaxed);
    if (modName.empty()) return;
    log() = Logger(modName);
    coreLog() = Logger(modName + "/Core");
}

bool logLevelEnabled(LogLevel level) noexcept {
    return static_cast<int>(level) >= gMinLevel.load(std::memory_order_relaxed);
}

}  // namespace detail
}  // namespace core
