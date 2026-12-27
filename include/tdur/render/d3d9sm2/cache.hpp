#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>

namespace tdur::render::d3d9sm2 {
enum class CacheError {
    none,
    input,
    folder,
    space,
    compiler,
    write,
    incomplete,
    cancelled,
    busy
};
// Reserve the capacity of the two widest cores. No affinity changes.
constexpr unsigned cache_workers(unsigned logical, unsigned reserved) {
    return logical <= reserved        ? 1u
           : logical - reserved > 16u ? 16u
                                      : logical - reserved;
}
struct CacheJob {
    std::filesystem::path game, cache;
    std::optional<std::filesystem::path> dxc_dir;
    unsigned jobs = 4; // zero selects the player policy
    bool shadows = true;
    bool compile = true;
    bool retail = false;
    bool indexed = false;
    bool fxc = false;
    bool refresh = false; // force verification even on an unchanged index
    std::stop_token stop;
    // Serialized notifications, possibly from worker threads.
    std::function<void(size_t, size_t)> progress;
    std::optional<uintmax_t> space_limit;
};
// Elapsed phases and cumulative worker times, never serialized in the cache.
struct CacheTiming {
    uint64_t scan_us{}, translate_us{}, build_us{}, report_us{}, publish_us{};
    uint64_t compiler_us{}, save_us{};
    size_t calls{}, sources{}, groups{}, prioritized{};
    unsigned workers{};
};
struct CacheResult {
    CacheError error{};
    std::string message;
    size_t done{}, total{}, reused{}, generated{};
    bool fast = false;
    CacheTiming timing{};
    explicit operator bool() const { return error == CacheError::none; }
};
std::filesystem::path player_cache_root();
CacheResult prepare_cache(const CacheJob& job);
} // namespace tdur::render::d3d9sm2
