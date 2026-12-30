#pragma once

#include <cwctype>
#include <string>
#include <string_view>

namespace tdur::mod {

// Kind of place a write request aims at, for the test report: never a name,
// a drive or a folder of the player. `path` is a canonical DOS path or the
// name as requested. Null when it names no file: a probe of a driver, a pipe,
// an empty or a relative name.
[[nodiscard]] inline const char* DataWriteArea(std::wstring_view path,
                                               std::wstring_view game) {
    std::wstring low(path.substr(0, 1024));
    for (auto& c : low)
        c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    std::wstring own(game);
    for (auto& c : own)
        c = static_cast<wchar_t>(std::towlower(c));
    const auto holds = [&](std::wstring_view part) {
        return low.find(part) != low.npos;
    };
    if (!own.empty() && low.starts_with(own))
        return "game-folder";
    if (holds(L"\\virtualstore\\"))
        return "virtual-store";
    if (holds(L"\\programdata"))
        return "program-data";
    if (holds(L"\\all users") || holds(L"\\documents and settings"))
        return "old-shared-name";
    if (holds(L"\\appdata\\roaming"))
        return "roaming-data";
    if (holds(L"\\temp\\"))
        return "temporary";
    if (holds(L"\\appdata\\"))
        return "local-data";
    if (holds(L"\\program files"))
        return "program-files";
    if (holds(L"\\windows\\"))
        return "windows";
    if (holds(L"\\users\\"))
        return "player-folder";
    if (low.size() > 2 && low[1] == L':')
        return "other-folder";
    if (holds(L"volume{") || holds(L"globalroot") || holds(L"harddisk"))
        return "volume-name";
    return nullptr;
}

} // namespace tdur::mod
