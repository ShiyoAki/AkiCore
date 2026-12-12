#pragma once

#include <string>
#include <utility>

namespace core {

enum class StatusCode {
    Ok,
    NotSupported,     // the backend does not implement this (e.g. Windows stubs, network on Android)
    NotReady,         // the game module is not loaded yet
    NotFound,         // unknown target / missing signature
    InvalidArgument,
    Failed,
};

class Status {
public:
    Status() = default;
    Status(StatusCode code, std::string message) : mCode(code), mMessage(std::move(message)) {}

    static Status ok() { return {}; }

    [[nodiscard]] bool isOk() const noexcept { return mCode == StatusCode::Ok; }
    explicit operator bool() const noexcept { return isOk(); }
    [[nodiscard]] StatusCode code() const noexcept { return mCode; }
    [[nodiscard]] const std::string& message() const noexcept { return mMessage; }

private:
    StatusCode mCode = StatusCode::Ok;
    std::string mMessage;
};

const char* toString(StatusCode code) noexcept;

}  // namespace core
