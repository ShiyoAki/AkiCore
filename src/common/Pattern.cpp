#include "common/Pattern.hpp"

#include <array>
#include <cctype>
#include <cstring>
#include <memory>
#include <utility>

namespace core::detail {
namespace {

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parseToken(std::string_view token, std::uint8_t& value, std::uint8_t& mask) {
    if (token == "?" || token == "??") {
        value = 0;
        mask = 0;
        return true;
    }
    if (token.size() != 2) return false;
    value = 0;
    mask = 0;
    for (int i = 0; i < 2; ++i) {
        const int shift = (1 - i) * 4;
        if (token[i] == '?') continue;
        const int digit = hexDigit(token[i]);
        if (digit < 0) return false;
        value |= static_cast<std::uint8_t>(digit << shift);
        mask |= static_cast<std::uint8_t>(0xF << shift);
    }
    return true;
}

std::uint32_t load32(const std::uint8_t* p) {
    std::uint32_t w;
    std::memcpy(&w, p, sizeof(w));
    return w;
}

std::uint16_t bucketOf(std::uint32_t w) {
    return static_cast<std::uint16_t>(w ^ (w >> 16));
}

}  // namespace

bool Pattern::matchesAt(const std::uint8_t* data) const noexcept {
    for (std::size_t i = 0; i < value.size(); ++i) {
        if ((data[i] & mask[i]) != value[i]) return false;
    }
    return true;
}

std::optional<Pattern> parsePattern(std::string_view text, std::string* error) {
    Pattern pattern;
    std::size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
        if (pos >= text.size()) break;
        const std::size_t start = pos;
        while (pos < text.size() && !std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
        const auto token = text.substr(start, pos - start);
        std::uint8_t value = 0;
        std::uint8_t mask = 0;
        if (!parseToken(token, value, mask)) {
            if (error) *error = "invalid token '" + std::string(token) + "'";
            return std::nullopt;
        }
        pattern.value.push_back(value);
        pattern.mask.push_back(mask);
    }
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern.mask[i] == 0xFF) {
            pattern.anchor = i;
            return pattern;
        }
    }
    if (error) *error = pattern.value.empty() ? "empty pattern" : "pattern has no exact byte";
    return std::nullopt;
}

ScanResult scan(const Pattern& pattern, std::uintptr_t begin, std::uintptr_t end, std::size_t maxMatches) {
    return scanAligned(pattern, begin, end, maxMatches, 1);
}

ScanResult scanAligned(const Pattern& pattern, std::uintptr_t begin, std::uintptr_t end, std::size_t maxMatches,
                       std::size_t alignment) {
    ScanResult result;
    const std::size_t n = pattern.size();
    if (n == 0 || end <= begin || end - begin < n || maxMatches == 0) return result;
    if (alignment == 0) alignment = 1;
    const auto* base = reinterpret_cast<const std::uint8_t*>(begin);
    const std::size_t length = end - begin;
    const std::size_t anchor = pattern.anchor;
    const std::uint8_t anchorValue = pattern.value[anchor];
    const std::size_t last = length - n + anchor;  // last index the anchor byte may occupy
    std::size_t pos = anchor;
    while (pos <= last) {
        const void* found = std::memchr(base + pos, anchorValue, last - pos + 1);
        if (!found) break;
        pos = static_cast<std::size_t>(static_cast<const std::uint8_t*>(found) - base);
        const std::uintptr_t start = begin + (pos - anchor);
        if (start % alignment == 0 && pattern.matchesAt(base + pos - anchor)) {
            if (result.matches == 0) result.first = start;
            if (++result.matches >= maxMatches) break;
        }
        ++pos;
    }
    return result;
}

std::vector<ScanResult> scanMany(std::span<const Pattern* const> patterns,
                                 std::span<const std::pair<std::uintptr_t, std::uintptr_t>> ranges,
                                 std::size_t alignment, std::size_t maxMatches) {
    std::vector<ScanResult> results(patterns.size());
    if (patterns.empty() || maxMatches == 0) return results;
    if (alignment == 0) alignment = 1;

    // Patterns that contain a fully exact 4-byte word at an offset that is a
    // multiple of `alignment` (every AArch64 instruction pattern does) are
    // indexed by that word and matched in a single pass over the range. The
    // rest fall back to scan().
    struct Entry {
        std::size_t index;
        std::size_t wordOffset;
        std::uint32_t word;
    };
    auto buckets = std::make_unique<std::array<std::vector<Entry>, 65536>>();
    std::vector<std::size_t> fallback;
    for (std::size_t i = 0; i < patterns.size(); ++i) {
        const Pattern* p = patterns[i];
        if (!p || p->size() == 0) continue;
        bool indexed = false;
        for (std::size_t off = 0; off + 4 <= p->size(); off += alignment) {
            if (p->mask[off] == 0xFF && p->mask[off + 1] == 0xFF && p->mask[off + 2] == 0xFF &&
                p->mask[off + 3] == 0xFF) {
                const std::uint32_t word = load32(p->value.data() + off);
                (*buckets)[bucketOf(word)].push_back({i, off, word});
                indexed = true;
                break;
            }
        }
        if (!indexed) fallback.push_back(i);
    }

    for (const auto& [rangeBegin, rangeEnd] : ranges) {
        if (rangeEnd <= rangeBegin) continue;
        const auto* base = reinterpret_cast<const std::uint8_t*>(rangeBegin);
        const std::size_t length = rangeEnd - rangeBegin;
        const std::size_t first = (alignment - rangeBegin % alignment) % alignment;
        for (std::size_t off = first; off + 4 <= length; off += alignment) {
            const std::uint32_t word = load32(base + off);
            const auto& bucket = (*buckets)[bucketOf(word)];
            if (bucket.empty()) continue;
            for (const Entry& e : bucket) {
                if (e.word != word || off < e.wordOffset) continue;
                ScanResult& r = results[e.index];
                if (r.matches >= maxMatches) continue;
                const std::size_t start = off - e.wordOffset;
                const Pattern& p = *patterns[e.index];
                if (start + p.size() > length || !p.matchesAt(base + start)) continue;
                if (r.matches == 0) r.first = rangeBegin + start;
                ++r.matches;
            }
        }
        for (const std::size_t i : fallback) {
            ScanResult& r = results[i];
            if (r.matches >= maxMatches) continue;
            const ScanResult part =
                scanAligned(*patterns[i], rangeBegin, rangeEnd, maxMatches - r.matches, alignment);
            if (part.matches && r.matches == 0) r.first = part.first;
            r.matches += part.matches;
        }
    }
    return results;
}

}  // namespace core::detail
