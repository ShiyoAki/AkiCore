#pragma once

// IDA-style byte patterns: "FD 7B ? A9 ?? 0? E8". Each token is one byte; "?"
// / "??" match anything, "0?" / "?F" match one nibble. Portable and unit-tested;
// the backend only supplies memory ranges.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core::detail {

struct Pattern {
    std::vector<std::uint8_t> value;
    std::vector<std::uint8_t> mask;  // 0xFF exact, 0x00 wildcard, 0x0F/0xF0 nibble
    std::size_t anchor = 0;          // index of the first exact byte

    [[nodiscard]] std::size_t size() const noexcept { return value.size(); }
    [[nodiscard]] bool matchesAt(const std::uint8_t* data) const noexcept;
};

// Returns nullopt (and sets *error) for malformed patterns or patterns
// without a single exact byte.
std::optional<Pattern> parsePattern(std::string_view text, std::string* error = nullptr);

struct ScanResult {
    std::uintptr_t first = 0;
    std::size_t matches = 0;  // capped at `maxMatches`
};

// Scans [begin, end) of readable memory. Stops after maxMatches hits.
ScanResult scan(const Pattern& pattern, std::uintptr_t begin, std::uintptr_t end, std::size_t maxMatches = 2);
// Same, counting only matches whose start address is a multiple of `alignment`.
ScanResult scanAligned(const Pattern& pattern, std::uintptr_t begin, std::uintptr_t end, std::size_t maxMatches,
                       std::size_t alignment);

// Batch scan: one pass per range for many patterns (used at startup so a
// 300 MB module is read once, not once per target). results[i] corresponds to
// patterns[i]. Matches must start at a multiple of `alignment` (4 for AArch64
// code, 1 for x64).
std::vector<ScanResult> scanMany(std::span<const Pattern* const> patterns,
                                 std::span<const std::pair<std::uintptr_t, std::uintptr_t>> ranges,
                                 std::size_t alignment, std::size_t maxMatches = 2);

}  // namespace core::detail
