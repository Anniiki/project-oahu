#include "tdur/launcher/disc_search.hpp"
#include "tdur/launcher/game_folder.hpp"
#include "tdur/launcher/install_root.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/update_patch.hpp"

#include <windows.h>

#include <shlobj.h>

#include <algorithm>
#include <deque>
#include <exception>
#include <set>
#include <utility>

namespace tdur::launcher::disc {
namespace {
constexpr unsigned maxFolders = 128, maxEntries = 8192, maxImages = 12,
                   maxPatches = 16;
bool blocked(const Path& part) {
    const auto name = ascii_lower(narrow(part.native()));
    return name == "windows" || name == "windows.old" || name == "winnt" ||
           name == "program files" || name == "program files (x86)" ||
           name == "windowsapps" || name == "programdata" ||
           name == "recovery" || name == "system volume information" ||
           name == "$recycle.bin" || name == "appdata" || name == "securom" ||
           name == "users";
}
Path known(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw)))
        return {};
    Path result(raw);
    CoTaskMemFree(raw);
    return result;
}
bool safe(const Path& path, const Path& system) {
    if (system.empty() || !path.is_absolute() ||
        path.root_name().native().size() != 2 || path.native()[1] != L':' ||
        path != path.lexically_normal() ||
        GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
        return false;
    auto current = path.root_path();
    for (const auto& part : path.relative_path()) {
        if (part == L".." || part.native().empty() ||
            part.native().back() == L'.' || part.native().back() == L' ' ||
            ascii_lower(narrow(part.native())).find("securom") !=
                std::string::npos)
            return false;
        current /= part;
        if (!is_plain_directory(current) ||
            _wcsicmp(current.c_str(), system.c_str()) == 0 ||
            _wcsicmp(current.c_str(), long_form(current).c_str()) != 0)
            return false;
    }
    return true;
}
void scan(Sources& out, const std::atomic<bool>& cancel) {
    const auto system = known(FOLDERID_Windows);
    std::deque<std::pair<Path, unsigned>> todo;
    std::set<std::string> seen;
    auto add = [&](const Path& path, unsigned depth) {
        if (!path.empty() && seen.size() < maxFolders &&
            seen.insert(ascii_lower(narrow(path.native()))).second)
            todo.emplace_back(path, depth);
    };
    for (const auto* id :
         {&FOLDERID_Downloads, &FOLDERID_Desktop, &FOLDERID_Documents})
        add(known(*id), 2);
    for (const auto letter : fixed_drives())
        add(Path(std::wstring(1, letter) + L":\\"), 1);
    unsigned entries = 0;
    while (!todo.empty() && !cancel && entries < maxEntries) {
        const auto [dir, depth] = todo.front();
        todo.pop_front();
        if (!safe(dir, system))
            continue;
        WIN32_FIND_DATAW data{};
        const HANDLE h =
            FindFirstFileExW((dir / L"*").c_str(), FindExInfoBasic, &data,
                             FindExSearchNameMatch, nullptr, 0);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        struct Search {
            HANDLE handle;
            ~Search() { FindClose(handle); }
        } search{h};
        unsigned local = 0;
        do {
            if (cancel || entries >= maxEntries || local >= 512)
                break;
            ++entries;
            ++local;
            if (data.dwFileAttributes &
                (FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT |
                 FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_HIDDEN))
                continue;
            const Path name(data.cFileName);
            if (name == L"." || name == L".." || blocked(name) ||
                name.native().empty() || name.native().back() == L'.' ||
                name.native().back() == L' ')
                continue;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (depth)
                    add(dir / name, depth - 1);
                continue;
            }
            const auto leaf = ascii_lower(narrow(name.native()));
            if (leaf.find("securom") != leaf.npos)
                continue;
            if (leaf.ends_with(".iso") && out.images.size() < maxImages)
                out.images.push_back(dir / name);
            else if (out.patches.size() < maxPatches &&
                     leaf.ends_with(".exe") && !data.nFileSizeHigh &&
                     data.nFileSizeLow == UpdatePatch::file_size)
                out.patches.push_back(dir / name);
        } while (FindNextFileW(h, &data));
    }
}
} // namespace

Discovery select_sources(const Sources& sources,
                         const std::atomic<bool>& cancel, const Probe& probe,
                         const CheckPatch& valid) {
    Discovery result;
    auto patches = [&] {
        for (const auto& file : sources.patches) {
            if (cancel)
                break;
            try {
                if (valid(file)) {
                    result.patch = file;
                    break;
                }
            } catch (const std::exception&) {
            }
        }
    };
    for (const auto* group :
         {&sources.optical, &sources.folders, &sources.images}) {
        if (group == &sources.folders)
            patches();
        for (const auto& path : *group) {
            if (cancel)
                break;
            try {
                Request request;
                request.source = path;
                auto media = probe(request, cancel);
                const bool needs = media.kind == Kind::repairable &&
                                   media.result.issue == Issue::patch;
                if ((media.kind != Kind::recognized &&
                     media.kind != Kind::repairable) ||
                    (media.result.issue != Issue::none && !needs) ||
                    !std::ranges::any_of(languages, [&](const auto& language) {
                        return std::ranges::find(media.languages,
                                                 language.id) !=
                               media.languages.end();
                    }))
                    continue;
                result.choices.push_back({path, media.kind,
                                          std::move(media.languages), needs,
                                          group == &sources.folders && !needs});
            } catch (const std::exception&) {
            }
        }
    }
    if (cancel)
        return {{}, {}, true};
    if (result.patch.empty())
        std::erase_if(result.choices,
                      [](const Candidate& c) { return c.needs_patch; });
    const auto rank = [](const Candidate& c) {
        if (c.kind == Kind::recognized)
            return 0;
        if (c.installed)
            return 1;
        return c.needs_patch ? 3 : 2;
    };
    std::stable_sort(
        result.choices.begin(), result.choices.end(),
        [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
    return result;
}

Discovery discover(const Path& launcher, const std::atomic<bool>& cancel) {
    Sources sources;
    const auto mask = GetLogicalDrives();
    for (unsigned i = 0; i < 26 && !cancel; ++i) {
        if (!(mask & (1u << i)))
            continue;
        const Path drive(std::wstring(1, static_cast<wchar_t>(L'A' + i)) +
                         L":\\");
        if (GetDriveTypeW(drive.c_str()) == DRIVE_CDROM)
            sources.optical.push_back(drive);
    }
    const auto probe = [](const Request& request,
                          const std::atomic<bool>& stop) {
        auto port = windows_port();
        return port->inspect(request, stop);
    };
    // Finish each optical inspection before looking for archives.
    std::vector<std::pair<Path, Media>> optical;
    for (const auto& source : sources.optical) {
        if (cancel)
            return {{}, {}, true};
        Request r;
        r.source = source;
        try {
            optical.emplace_back(source, probe(r, cancel));
        } catch (const std::exception&) {
        }
    }
    const auto system = known(FOLDERID_Windows);
    auto registered = registered_game_folder();
    if (registered && !safe(*registered, system))
        registered.reset();
    auto candidates = game_folder_candidates(registered, fixed_drives());
    if (registered)
        candidates.insert(candidates.begin(), *registered);
    for (const auto& path : candidates) {
        if (cancel)
            return {{}, {}, true};
        if (safe(path / L"Euro" / L"Bnk" / L"DataBase", system) &&
            !folders_overlap(path, launcher) && holds_game(path))
            sources.folders.push_back(path);
    }
    scan(sources, cancel);
    return select_sources(
        sources, cancel,
        [&](const Request& request, const std::atomic<bool>& stop) {
            if (request.source == request.source.root_path()) {
                for (const auto& [path, media] : optical)
                    if (path == request.source)
                        return media;
                return Media{};
            }
            if (!safe(request.source.parent_path(), system))
                return Media{};
            return probe(request, stop);
        },
        [&](const Path& file) {
            return safe(file.parent_path(), system) && UpdatePatch{}.open(file);
        });
}
} // namespace tdur::launcher::disc
