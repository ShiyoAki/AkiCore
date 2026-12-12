#include <mutex>

#include "common/Backend.hpp"
#include "common/Internal.hpp"
#include "core/Platform.hpp"
#include "core/Status.hpp"

namespace core {
namespace {

std::mutex gVersionMutex;
std::string gVersionOverride;
std::string gDetectedVersion;
bool gDetected = false;

}  // namespace

std::string_view platformKey() noexcept { return backend::platformKey(); }

std::string gameVersion() {
    std::lock_guard lock(gVersionMutex);
    if (!gVersionOverride.empty()) return gVersionOverride;
    if (!gDetected) {
        try {
            gDetectedVersion = backend::detectGameVersion();
        } catch (...) {
            gDetectedVersion.clear();
        }
        // Detected once: the Android backend uses JNI, which is only safe on
        // the thread that runs load(). An empty result means "unknown".
        gDetected = true;
    }
    return gDetectedVersion;
}

const char* toString(StatusCode code) noexcept {
    switch (code) {
        case StatusCode::Ok: return "ok";
        case StatusCode::NotSupported: return "not supported";
        case StatusCode::NotReady: return "not ready";
        case StatusCode::NotFound: return "not found";
        case StatusCode::InvalidArgument: return "invalid argument";
        case StatusCode::Failed: return "failed";
    }
    return "unknown";
}

namespace detail {

void setGameVersionOverride(std::string version) {
    std::lock_guard lock(gVersionMutex);
    gVersionOverride = std::move(version);
}

}  // namespace detail
}  // namespace core
