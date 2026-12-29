#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace tdur::launcher::disc {
using Path = std::filesystem::path;
// A repairable copy is another original disc or an installed game: each file is
// compared with the 1.66 A list, the update brings the rest.
enum class Kind {
    recognized,
    repairable,
    other_version,
    modified,
    not_game,
    unreadable
};
enum class Issue {
    none,
    mount,
    media,
    version,
    missing,
    layout,
    program_size,
    program_hash,
    program_read,
    program_changed,
    language,
    folder,
    system,
    overlap,
    occupied,
    space,
    launcher_space,
    write,
    cabinet,
    integrity,
    patch,      // this copy needs the official 1.66 A update
    patch_file, // another file was given for that update
    incomplete, // some files are still missing or changed
    cancelled
};
enum class Step { reading, planning, extracting, checking, ready };

struct Request {
    Path source;      // an optical drive, a local ISO or a game folder
    Path patch;       // the official 1.66 A update, or empty
    Path destination; // empty parent selected by the player
    Path launcher;
    Path known_game;
    unsigned language = 1033;
    bool resume = false;
    bool create_destination = false;
};
Path suggest_extraction(const Path& launcher);
struct Result {
    Issue issue = Issue::none;
    std::string detail;
    Path installed;
};
struct Media {
    Kind kind = Kind::unreadable;
    Result result;
    std::vector<unsigned> languages;
};
struct Destination {
    bool plain = false, system = false, overlap = false;
    bool empty = false, resumable = false;
    std::uint64_t available = 0, reusable = 0;
    std::uint64_t launcher_free = 0;
    bool same_volume = false;
};
struct Plan {
    Result result;
    std::uint64_t required = 0;
};
struct Progress {
    Step step;
    unsigned percent;
};
using Report = std::function<void(Progress)>;
inline constexpr std::uint64_t bytes = 7'668'242'914ULL;
inline constexpr unsigned count = 6697;
inline constexpr std::uint64_t margin = 512ULL << 20;
inline constexpr std::wstring_view folder = L"Test Drive Unlimited";
inline constexpr std::wstring_view staging = L"Oahu.installing";

struct Language {
    unsigned id;
    std::string_view code, name;
};
inline constexpr Language languages[] = {{1036, "fr", "Français"},
                                         {1033, "us", "English"},
                                         {1031, "ge", "Deutsch"},
                                         {1034, "sp", "Español"},
                                         {1040, "it", "Italiano"}};

struct Catalog {
    bool title = false, edition = false;
    std::string missing;
    std::uint64_t program_size = 0, total = 0;
    unsigned files = 0;
    std::string layout, program_sha256;
    std::vector<unsigned> available;
};
Media classify(const Catalog& catalog);
Plan plan(const Media& media, const Destination& target,
          const Request& request);

// A port owns one read-only mount. No installer process or custom actions.
// A successful extraction still needs verification before publication.
struct Port {
    virtual ~Port() = default;
    virtual Media inspect(const Request& request,
                          const std::atomic<bool>& cancel) = 0;
    virtual Destination destination(const Request& request) = 0;
    virtual Result extract(const Request& request,
                           const std::atomic<bool>& cancel,
                           const Report& report) = 0;
    virtual Result verify(const Request& request,
                          const std::atomic<bool>& cancel,
                          const Report& report) = 0;
    virtual Result publish(const Request& request) = 0;
};
std::unique_ptr<Port> windows_port();
// The embedded list of the 1.66 A files reads whole: count and total size.
bool original_list_ready();
struct CopyPreview {
    unsigned missing = 0, changed = 0, unreadable = 0;
    bool modified_program = false, valid = false;
    std::uint64_t program_bytes = 0;
};
CopyPreview preview_copy(const Path& source, const std::atomic<bool>& cancel);
Result install(Port& port, const Request& request,
               const std::atomic<bool>& cancel, const Report& report);
} // namespace tdur::launcher::disc
