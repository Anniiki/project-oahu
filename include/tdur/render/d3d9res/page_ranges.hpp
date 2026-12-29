#pragma once

// Ranges of one large buffer shared by many small ones. No D3D12 here: what
// is free, and what was ever used, nothing else.

#include <cstdint>
#include <iterator>
#include <map>
#include <new>
#include <optional>
#include <tuple>

namespace tdur::render::d3d9res {

class PageRanges {
  public:
    static constexpr std::uint32_t kBytes = 16U << 20;
    static constexpr std::uint32_t kAlign = 256;

    struct Range {
        std::uint32_t offset = 0;
        std::uint32_t bytes = 0; // rounded up to kAlign; 0: none
        bool stale = false;      // bytes another buffer may have written
    };

    PageRanges() { free_.emplace(0U, kBytes); }

    // First fit. Nothing for zero bytes, or without that many in a row. May
    // throw bad_alloc, nothing taken then.
    [[nodiscard]] std::optional<Range> take(std::uint64_t bytes) {
        if (bytes == 0 || bytes > kBytes) {
            return std::nullopt;
        }
        const auto size =
            static_cast<std::uint32_t>((bytes + kAlign - 1) / kAlign * kAlign);
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            const auto [offset, room] = *it;
            if (room < size) {
                continue;
            }
            if (room > size) {
                free_.emplace_hint(std::next(it), offset + size, room - size);
            }
            free_.erase(it);
            used_ += size;
            const Range range{offset, size, offset < reached_};
            reached_ = reached_ > offset + size ? reached_ : offset + size;
            return range;
        }
        return std::nullopt;
    }
    // Without memory to note it, the range stays taken.
    void give_back(const Range& range) noexcept {
        if (range.bytes == 0) {
            return;
        }
        auto it = free_.end();
        try {
            bool added = false;
            std::tie(it, added) = free_.emplace(range.offset, range.bytes);
            if (!added) {
                return;
            }
        } catch (const std::bad_alloc&) {
            return;
        }
        used_ -= range.bytes;
        if (const auto next = std::next(it);
            next != free_.end() && it->first + it->second == next->first) {
            it->second += next->second;
            free_.erase(next);
        }
        if (it != free_.begin()) {
            const auto before = std::prev(it);
            if (before->first + before->second == it->first) {
                before->second += it->second;
                free_.erase(it);
            }
        }
    }
    [[nodiscard]] std::uint32_t used() const { return used_; }
    [[nodiscard]] std::size_t holes() const { return free_.size(); }

  private:
    std::map<std::uint32_t, std::uint32_t> free_; // offset, bytes
    std::uint32_t used_ = 0;
    std::uint32_t reached_ = 0;
};

} // namespace tdur::render::d3d9res
