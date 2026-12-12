// core_sigcheck <libminecraftpe.so> [game-version]
//
// Offline check of the embedded signature table against a game library file
// (e.g. /data/app/.../lib/arm64/libminecraftpe.so on the device). Uses the
// same Pattern/SignatureTable code as the runtime. Vtable and symbol
// strategies need the loaded module and are only listed.
// Exit code: 0 when every target of the selected rules has a unique pattern.

#include <elf.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Internal.hpp"
#include "common/Pattern.hpp"
#include "common/SignatureTable.hpp"

using namespace core::detail;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <libminecraftpe.so> [game-version]\n", argv[0]);
        return 2;
    }
    const std::string version = argc > 2 ? argv[2] : "";
    const int fd = open(argv[1], O_RDONLY);
    struct stat st {};
    if (fd < 0 || fstat(fd, &st) != 0) {
        std::perror(argv[1]);
        return 2;
    }
    auto* file = static_cast<const std::uint8_t*>(mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0));
    if (file == MAP_FAILED) {
        std::perror("mmap");
        return 2;
    }
    const auto* eh = reinterpret_cast<const Elf64_Ehdr*>(file);
    if (st.st_size < static_cast<off_t>(sizeof(Elf64_Ehdr)) || eh->e_ident[EI_CLASS] != ELFCLASS64) {
        std::fprintf(stderr, "not an ELF64 file\n");
        return 2;
    }
    // Executable PT_LOAD segments as file ranges, remembered with their vaddr.
    struct Segment {
        std::uintptr_t begin, end;
        std::uint64_t vaddr;
    };
    std::vector<Segment> segments;
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> ranges;
    const auto* ph = reinterpret_cast<const Elf64_Phdr*>(file + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD || !(ph[i].p_flags & PF_X)) continue;
        const auto b = reinterpret_cast<std::uintptr_t>(file + ph[i].p_offset);
        segments.push_back({b, b + ph[i].p_filesz, ph[i].p_vaddr});
        ranges.emplace_back(b, b + ph[i].p_filesz);
    }
    const auto toVaddr = [&](std::uintptr_t p) -> std::uint64_t {
        for (const auto& s : segments) {
            if (p >= s.begin && p < s.end) return s.vaddr + (p - s.begin);
        }
        return 0;
    };

    SignatureTable table;
    std::string error;
    if (!table.addDocument(embeddedSignatures(), "embedded", false, &error)) {
        std::fprintf(stderr, "embedded table invalid: %s\n", error.c_str());
        return 2;
    }
    const auto rules = table.rulesFor(version);
    std::printf("game version '%s': %zu rule(s)\n", version.c_str(), rules.size());

    std::vector<std::string> texts;
    std::vector<Pattern> patterns;
    for (const auto* rule : rules) {
        for (const auto& [name, def] : rule->targets) {
            for (const auto& s : def.strategies) {
                if (s.kind != Strategy::Kind::Pattern) continue;
                auto p = parsePattern(s.text, &error);
                if (!p) {
                    std::printf("invalid pattern in %s/%s: %s\n", rule->name.c_str(), name.c_str(), error.c_str());
                    continue;
                }
                texts.push_back(s.text);
                patterns.push_back(std::move(*p));
            }
        }
    }
    std::vector<const Pattern*> pointers;
    for (const auto& p : patterns) pointers.push_back(&p);
    const auto t0 = std::chrono::steady_clock::now();
    const auto results = scanMany(pointers, ranges, 4);
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("scanned %zu patterns in %lld ms\n", patterns.size(), static_cast<long long>(ms));

    int unresolved = 0;
    for (const auto* rule : rules) {
        std::printf("rule '%s' [%s .. %s]\n", rule->name.c_str(), rule->min.c_str(), rule->max.c_str());
        for (const auto& [name, def] : rule->targets) {
            bool unique = false;
            std::printf("  %s\n", name.c_str());
            for (const auto& s : def.strategies) {
                if (s.kind != Strategy::Kind::Pattern) {
                    std::printf("    %-8s %s  (checked at runtime)\n",
                                s.kind == Strategy::Kind::Vtable ? "vtable" : "symbol", s.describe().c_str());
                    continue;
                }
                std::size_t index = 0;
                while (index < texts.size() && texts[index] != s.text) ++index;
                if (index == texts.size()) continue;
                const auto& r = results[index];
                if (r.matches == 1) {
                    unique = true;
                    std::printf("    pattern  UNIQUE    0x%llx\n",
                                static_cast<unsigned long long>(toVaddr(r.first) + s.offset));
                } else {
                    std::printf("    pattern  %s\n", r.matches == 0 ? "MISSING" : "AMBIGUOUS");
                }
            }
            if (!unique) ++unresolved;
        }
    }
    std::printf("%d target(s) without a unique pattern\n", unresolved);
    return unresolved == 0 ? 0 : 1;
}
