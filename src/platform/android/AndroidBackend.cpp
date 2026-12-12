// Android backend: environment, memory access and code modification.
// Preloader's pl::memory functions are bound at runtime with dlsym instead of
// linking libpreloader.so, so a launcher that lacks one of them produces a log
// line instead of a dlopen failure.

#include <dlfcn.h>
#include <link.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <pl/Logger.hpp>

#include "common/Backend.hpp"
#include "platform/android/AndroidInternal.hpp"

namespace core::android {
namespace {

std::atomic<JavaVM*> gJavaVm{nullptr};
std::string gModId;

// ---- Preloader API -----------------------------------------------------------

struct PreloaderApi {
    int (*hook)(void*, void*, void**, int) = nullptr;
    bool (*unhook)(void*, void*) = nullptr;
    std::uintptr_t (*resolveVtableFunction)(std::string_view, std::size_t, std::string_view) = nullptr;
    bool (*writeBytes)(std::uintptr_t, std::span<const std::uint8_t>, std::string_view) = nullptr;
    bool (*revertPatch)(std::string_view) = nullptr;
};

template <class Fn>
void bind(void* handle, Fn& out, const char* symbol, std::vector<std::string>& missing) {
    void* p = handle ? dlsym(handle, symbol) : nullptr;
    if (!p) p = dlsym(RTLD_DEFAULT, symbol);
    out = reinterpret_cast<Fn>(p);
    if (!p) missing.emplace_back(symbol);
}

const PreloaderApi& preloader() {
    static const PreloaderApi api = [] {
        PreloaderApi a;
        void* handle = dlopen("libpreloader.so", RTLD_NOW | RTLD_NOLOAD);
        std::vector<std::string> missing;
        bind(handle, a.hook, "_ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE", missing);
        bind(handle, a.unhook, "_ZN2pl6memory6unhookEPvS1_", missing);
        bind(handle, a.resolveVtableFunction,
             "_ZN2pl6memory21resolveVtableFunctionENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEEmS5_",
             missing);
        bind(handle, a.writeBytes,
             "_ZN2pl6memory10writeBytesEmNSt6__ndk14spanIKhLm18446744073709551615EEENS1_17basic_string_"
             "viewIcNS1_11char_traitsIcEEEE",
             missing);
        bind(handle, a.revertPatch, "_ZN2pl6memory11revertPatchENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEE",
             missing);
        if (handle) dlclose(handle);
        if (missing.empty()) {
            coreLog().debug("Preloader memory API bound");
        } else {
            coreLog().error("libpreloader.so {}; missing symbols:", handle ? "found" : "not found");
            for (const auto& s : missing) coreLog().error("  {}", s);
        }
        return a;
    }();
    return api;
}

// ---- module lookup -----------------------------------------------------------

struct ModuleInfo {
    std::string path;
    std::uintptr_t bias = 0;
    std::vector<backend::MemoryRange> executable;
    std::vector<backend::MemoryRange> segments;
};

bool nameMatches(const char* path, std::string_view module) {
    if (!path || module.empty()) return false;
    const std::string_view p(path);
    if (p == module) return true;
    return p.size() > module.size() && p.ends_with(module) && p[p.size() - module.size() - 1] == '/';
}

std::mutex gModuleMutex;
std::map<std::string, ModuleInfo, std::less<>> gModules;  // only loaded modules are cached

const ModuleInfo* findModule(std::string_view module) {
    std::lock_guard lock(gModuleMutex);
    if (const auto it = gModules.find(module); it != gModules.end()) return &it->second;
    struct Search {
        std::string_view module;
        ModuleInfo info;
        bool found = false;
    } search{module, {}, false};
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* data) {
            auto* s = static_cast<Search*>(data);
            if (!nameMatches(info->dlpi_name, s->module)) return 0;
            s->found = true;
            s->info.path = info->dlpi_name;
            s->info.bias = info->dlpi_addr;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const auto& ph = info->dlpi_phdr[i];
                if (ph.p_type != PT_LOAD) continue;
                const backend::MemoryRange r{info->dlpi_addr + ph.p_vaddr, info->dlpi_addr + ph.p_vaddr + ph.p_memsz};
                s->info.segments.push_back(r);
                if ((ph.p_flags & PF_X) && (ph.p_flags & PF_R)) s->info.executable.push_back(r);
            }
            return 1;
        },
        &search);
    if (!search.found) return nullptr;
    return &gModules.emplace(std::string(module), std::move(search.info)).first->second;
}

// ---- safe reads ----------------------------------------------------------------

std::atomic_bool gVmReadvBroken{false};

bool pipeRead(std::uintptr_t address, void* out, std::size_t size) {
    // write() reports EFAULT instead of faulting on unmapped memory.
    static std::mutex mutex;
    static int fds[2] = {-1, -1};
    std::lock_guard lock(mutex);
    if (fds[0] < 0 && pipe(fds) != 0) return false;
    auto* dst = static_cast<std::uint8_t*>(out);
    while (size > 0) {
        const std::size_t chunk = size < 4096 ? size : 4096;
        const ssize_t w = write(fds[1], reinterpret_cast<const void*>(address), chunk);
        if (w <= 0) return false;
        if (read(fds[0], dst, static_cast<std::size_t>(w)) != w) return false;
        address += static_cast<std::uintptr_t>(w);
        dst += w;
        size -= static_cast<std::size_t>(w);
    }
    return true;
}

}  // namespace

void setJavaVm(JavaVM* vm) noexcept { gJavaVm.store(vm); }
JavaVM* javaVm() noexcept { return gJavaVm.load(); }
void setModId(std::string id) { gModId = std::move(id); }
const std::string& modId() { return gModId; }

bool moduleContains(std::string_view module, std::uintptr_t address) {
    const auto* m = findModule(module);
    if (!m) return false;
    for (const auto& r : m->segments) {
        if (address >= r.begin && address < r.end) return true;
    }
    return false;
}

std::string modulePath(std::string_view module) {
    const auto* m = findModule(module);
    return m ? m->path : std::string{};
}

std::optional<std::uintptr_t> readPointer(std::uintptr_t address) {
    std::uintptr_t value = 0;
    if (!backend::safeRead(address, &value, sizeof(value))) return std::nullopt;
    return value;
}

std::optional<std::string> readStdString(std::uintptr_t address, std::size_t maxLength) {
    // libc++ ABI v1, little endian: byte 0 bit 0 = long flag.
    //   short: size = byte0 >> 1, chars at +1
    //   long:  {cap|1, size, data*}
    std::uint8_t raw[24];
    if (address == 0 || !backend::safeRead(address, raw, sizeof(raw))) return std::nullopt;
    if ((raw[0] & 1) == 0) {
        const std::size_t size = raw[0] >> 1;
        if (size > 22) return std::nullopt;
        return std::string(reinterpret_cast<const char*>(raw + 1), size);
    }
    std::uint64_t size = 0;
    std::uintptr_t data = 0;
    std::memcpy(&size, raw + 8, sizeof(size));
    std::memcpy(&data, raw + 16, sizeof(data));
    if (size > maxLength || data == 0) return std::nullopt;
    std::string out(size, '\0');
    if (size && !backend::safeRead(data, out.data(), size)) return std::nullopt;
    return out;
}

}  // namespace core::android

namespace core::backend {

using namespace core::android;

void logWrite(std::string_view logger, LogLevel level, std::string_view message) {
    auto& out = pl::log::Logger::getOrCreate(std::string(logger));
    switch (level) {
        case LogLevel::Debug: out.debug("{}", message); break;
        case LogLevel::Info: out.info("{}", message); break;
        case LogLevel::Warn: out.warn("{}", message); break;
        case LogLevel::Error: out.error("{}", message); break;
    }
}

std::string_view platformKey() noexcept { return "android-arm64"; }

std::string defaultGameModule() { return "libminecraftpe.so"; }

bool moduleLoaded(std::string_view module) { return findModule(module) != nullptr; }

std::vector<MemoryRange> executableRanges(std::string_view module) {
    const auto* m = findModule(module);
    return m ? m->executable : std::vector<MemoryRange>{};
}

std::uintptr_t moduleBase(std::string_view module) {
    const auto* m = findModule(module);
    return m ? m->bias : 0;
}

std::size_t codeAlignment() noexcept { return 4; }

std::uintptr_t resolveSymbol(std::string_view module, std::string_view symbol) {
    const std::string path = modulePath(module);
    if (path.empty()) return 0;
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return 0;
    void* p = dlsym(handle, std::string(symbol).c_str());
    dlclose(handle);
    return reinterpret_cast<std::uintptr_t>(p);
}

std::uintptr_t resolveVtableSlot(std::string_view module, std::string_view typeInfoName, std::size_t slot) {
    const auto& api = preloader();
    if (!api.resolveVtableFunction) return 0;
    return api.resolveVtableFunction(typeInfoName, slot, module);
}

bool installHook(std::uintptr_t target, void* detour, void** original, int priority) {
    const auto& api = preloader();
    if (!api.hook) return false;
    const int rc = api.hook(reinterpret_cast<void*>(target), detour, original, priority);
    if (rc != 0) coreLog().error("pl::memory::hook({:#x}) returned {}", target, rc);
    return rc == 0;
}

bool removeHook(std::uintptr_t target, void* detour) {
    const auto& api = preloader();
    return api.unhook && api.unhook(reinterpret_cast<void*>(target), detour);
}

namespace {
std::mutex gPatchMutex;
std::map<std::uint64_t, std::string> gPatchNames;
std::uint64_t gNextPatch = 1;
}  // namespace

std::uint64_t applyPatch(std::uintptr_t address, std::span<const std::uint8_t> bytes) {
    const auto& api = preloader();
    if (!api.writeBytes) return 0;
    std::lock_guard lock(gPatchMutex);
    const std::uint64_t handle = gNextPatch++;
    // Names are global inside Preloader, so they carry the owning mod.
    std::string name = fmt::format("core.{}.{}", modId(), handle);
    if (!api.writeBytes(address, bytes, name)) return 0;
    gPatchNames.emplace(handle, std::move(name));
    return handle;
}

bool revertPatch(std::uint64_t handle) {
    const auto& api = preloader();
    std::lock_guard lock(gPatchMutex);
    const auto it = gPatchNames.find(handle);
    if (it == gPatchNames.end() || !api.revertPatch) return false;
    const bool ok = api.revertPatch(it->second);
    gPatchNames.erase(it);
    return ok;
}

bool safeRead(std::uintptr_t address, void* out, std::size_t size) {
    if (address == 0 || !out) return false;
    if (size == 0) return true;
    if (!gVmReadvBroken.load(std::memory_order_relaxed)) {
        iovec local{out, size};
        iovec remote{reinterpret_cast<void*>(address), size};
        const ssize_t n = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
        if (n == static_cast<ssize_t>(size)) return true;
        if (n >= 0 || errno == EFAULT) return false;
        // ENOSYS / EPERM (seccomp): switch to the pipe method for good.
        gVmReadvBroken.store(true, std::memory_order_relaxed);
    }
    return pipeRead(address, out, size);
}

// ---- network (phase 1: not implemented) ---------------------------------------

bool networkSupported() noexcept { return false; }

Status sendPacket(const net::OutgoingPacket&) {
    return {StatusCode::NotSupported, "packet I/O is not implemented on Android yet"};
}

ListenerId addPacketListener(net::PacketId, net::PacketCallback, EventPriority) { return 0; }

bool removePacketListener(ListenerId) { return false; }

}  // namespace core::backend
