#pragma once

// Android backend internals shared by the backend translation units.

#include <jni.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace core::android {

void setJavaVm(JavaVM* vm) noexcept;
JavaVM* javaVm() noexcept;

// Name of the mod that owns this copy of Core (used in patch names).
void setModId(std::string id);
const std::string& modId();

// True if `address` lies inside any PT_LOAD segment of `module`.
bool moduleContains(std::string_view module, std::uintptr_t address);

// Absolute path of a loaded module ("" if not loaded).
std::string modulePath(std::string_view module);

// Reads a libc++ (std::__ndk1) std::string object at `address` without
// trusting it: every byte goes through safeRead and the length is capped.
std::optional<std::string> readStdString(std::uintptr_t address, std::size_t maxLength = 256);

// Reads a pointer-sized value without faulting.
std::optional<std::uintptr_t> readPointer(std::uintptr_t address);

}  // namespace core::android
