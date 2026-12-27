#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <string>

namespace tdur::render::d3d9dev {

// Producer only. Never read the consumer's state or retain a COM reference.
struct ProducerCensus {
    struct Counts {
        std::uint64_t calls{}, registers{}, same{}, repeated{}, adjacent{};
        std::array<std::uint64_t, 4> sizes{};
    };

    template <std::size_t N> struct Stage {
        using Row = std::array<std::byte, 16>;
        std::array<std::optional<Row>, N> known{};
        std::optional<std::size_t> end;
        Counts counts;

        void invalidate() {
            for (auto& row : known)
                row.reset();
            end.reset();
        }

        // Only nonempty, in-range writes to live state are candidates.
        bool observe(std::size_t start, const float* data, std::size_t n) {
            if (!data || !n || start >= N || n > N - start) {
                end.reset();
                return false;
            }
            ++counts.calls;
            counts.registers += n;
            ++counts.sizes[n == 1 ? 0 : n <= 4 ? 1 : n <= 16 ? 2 : 3];
            if (end == start)
                ++counts.adjacent;
            end = start + n;
            std::size_t same = 0;
            for (std::size_t i = 0; i < n; ++i) {
                Row value;
                std::memcpy(value.data(), data + 4 * i, value.size());
                auto& row = known[start + i];
                if (row && *row == value)
                    ++same;
                row = value;
            }
            counts.same += same;
            if (same == n)
                ++counts.repeated;
            return true;
        }
    };

    struct Binding {
        std::uintptr_t buffer;
        unsigned offset, stride;
        bool operator==(const Binding&) const = default;
    };
    struct Changes {
        std::uint64_t calls{}, repeated{};
        void observe(auto& slot, auto value) {
            ++calls;
            if (slot && *slot == value)
                ++repeated;
            slot = value;
        }
    };

    Stage<256> vs;
    Stage<224> ps;
    std::array<std::optional<Binding>, 16> streams{};
    std::array<std::array<std::optional<unsigned long>, 14>, 16> samplers{};
    Changes stream, sampler;
    std::uint64_t skipped{};

    void boundary() {
        vs.end.reset();
        ps.end.reset();
    }

    void invalidate() {
        vs.invalidate();
        ps.invalidate();
        streams = {};
        samplers = {};
    }

    void draw(bool up = false) {
        boundary();
        if (up)
            streams[0].reset();
    }

    void source(unsigned index, const void* buffer, unsigned offset,
                unsigned stride, bool recording) {
        if (recording || index >= streams.size()) {
            ++skipped;
            return;
        }
        stream.observe(
            streams[index],
            Binding{reinterpret_cast<std::uintptr_t>(buffer), offset, stride});
    }

    void sample(unsigned long index, std::size_t type, unsigned long value,
                bool recording) {
        if (recording || index >= samplers.size() ||
            type >= samplers.front().size()) {
            ++skipped;
            return;
        }
        sampler.observe(samplers[index][type], value);
    }

    // One window of totals, normalized by its actual Present count.
    // Keep comparisons across windows but never join writes across Present.
    std::string report(unsigned frames) const {
        const auto mean = [frames](std::uint64_t total) {
            return static_cast<double>(total) / frames;
        };
        const auto stage = [&mean](const Counts& c) {
            return std::format("{:.3f}/{:.3f}/{:.3f}/{:.3f}/{:.3f}:{:.3f}/"
                               "{:.3f}/{:.3f}/{:.3f}",
                               mean(c.calls), mean(c.registers), mean(c.same),
                               mean(c.repeated), mean(c.adjacent),
                               mean(c.sizes[0]), mean(c.sizes[1]),
                               mean(c.sizes[2]), mean(c.sizes[3]));
        };
        return std::format(
            " vsf={} psf={} stream={:.3f}/{:.3f} sampler={:.3f}/{:.3f} skip={}",
            stage(vs.counts), stage(ps.counts), mean(stream.calls),
            mean(stream.repeated), mean(sampler.calls), mean(sampler.repeated),
            skipped);
    }

    void clear_counts() {
        vs.counts = {};
        ps.counts = {};
        stream = {};
        sampler = {};
        skipped = 0;
        boundary();
    }
};

} // namespace tdur::render::d3d9dev
