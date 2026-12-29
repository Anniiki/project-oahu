#include "tdur/launcher/test_report.hpp"
#include "launch_diagnostic.hpp"

#include "tdur/input/wheel_map.hpp"
#include "tdur/launcher/json.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/player.hpp"
#include "tdur/launcher/renderer_status.hpp"
#include "tdur/launcher/updater.hpp"

#include <windows.h>

#include <shellscalingapi.h>

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace tdur::launcher {
namespace fs = std::filesystem;
namespace {

constexpr std::string_view kMeasureTitle = "Project O'ahu performance report";
// The same report, written up to version 0.1.3.
constexpr std::string_view kFormerMeasureTitle =
    "Projet O'ahu performance report";

// A word of a report: letters, digits and a few signs, never a path.
bool plain(std::string_view text) {
    return !text.empty() && text.size() <= 64 &&
           std::all_of(text.begin(), text.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                      c == '.';
           });
}

std::string word(const json::Value& object, std::string_view key) {
    const auto* value = json::find(object, key);
    const auto text = value != nullptr ? json::as_string(*value) : std::nullopt;
    return text && plain(*text) ? std::string(*text) : std::string();
}

// Text given by Windows or a driver: one line, printable, bounded.
std::string one_line(std::wstring_view text) {
    std::string out;
    for (const wchar_t c : text) {
        if (c == L'\0' || out.size() >= 96)
            break;
        out += c >= 32 && c < 127 ? static_cast<char>(c) : ' ';
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::string registry_text(const std::wstring& key, const wchar_t* name) {
    std::array<wchar_t, 256> text{};
    DWORD size = sizeof(text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), name, RRF_RT_REG_SZ,
                     nullptr, text.data(), &size) != ERROR_SUCCESS)
        return {};
    return one_line(text.data());
}

std::string windows_version() {
    const std::wstring key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    const auto build = registry_text(key, L"CurrentBuildNumber");
    if (build.empty())
        return "unknown";
    DWORD revision = 0;
    DWORD size = sizeof(revision);
    RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"UBR", RRF_RT_REG_DWORD,
                 nullptr, &revision, &size);
    // The registry still names Windows 11 "Windows 10": the build decides.
    const bool eleven = build.size() >= 5 && build >= "22000";
    return std::format("Windows {} {} (build {}.{})", eleven ? 11 : 10,
                       registry_text(key, L"DisplayVersion"), build, revision);
}

// The scale Windows applies to a screen, the reason for a window the game
// places wrongly; and where the main screen is not at its left or its top.
std::string screen_scale(const DEVMODEW& mode) {
    const POINT inside{mode.dmPosition.x + 1, mode.dmPosition.y + 1};
    const HMONITOR monitor = MonitorFromPoint(inside, MONITOR_DEFAULTTONULL);
    UINT x = 0;
    UINT y = 0;
    if (monitor == nullptr ||
        FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) || x == 0)
        return ", scale unknown";
    auto out = std::format(", scale {}%", MulDiv(static_cast<int>(x), 100, 96));
    if (mode.dmPosition.x != 0 || mode.dmPosition.y != 0)
        out += std::format(", at {},{}", mode.dmPosition.x, mode.dmPosition.y);
    if (mode.dmDisplayOrientation == DMDO_90 ||
        mode.dmDisplayOrientation == DMDO_270)
        out += ", upright";
    return out;
}

void add_screens_and_cards(std::vector<TestReport::Fact>& facts) {
    std::set<std::string> cards;
    for (DWORD index = 0; index < 64; ++index) {
        DISPLAY_DEVICEW device{};
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(nullptr, index, &device, 0))
            break;
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) == 0)
            continue;
        std::wstring key(device.DeviceKey);
        constexpr std::wstring_view kMachine = L"\\Registry\\Machine\\";
        std::string driver;
        if (key.size() > kMachine.size() &&
            CompareStringOrdinal(
                key.data(), static_cast<int>(kMachine.size()), kMachine.data(),
                static_cast<int>(kMachine.size()), TRUE) == CSTR_EQUAL)
            driver =
                registry_text(key.substr(kMachine.size()), L"DriverVersion");
        auto card = one_line(device.DeviceString);
        if (!driver.empty())
            card += ", driver " + driver;
        if (cards.insert(card).second)
            facts.push_back({"Graphics card", card});
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (EnumDisplaySettingsW(device.DeviceName, ENUM_CURRENT_SETTINGS,
                                 &mode))
            facts.push_back(
                {(device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0
                     ? "Main screen"
                     : "Other screen",
                 std::format("{}x{}, {} Hz{}", mode.dmPelsWidth,
                             mode.dmPelsHeight, mode.dmDisplayFrequency,
                             screen_scale(mode))});
    }
}

// Joysticks and gamepads known to Windows. Their names hold serial numbers
// and Bluetooth addresses: only the maker and model numbers are read.
void add_controllers(std::vector<TestReport::Fact>& facts) {
    UINT count = 0;
    if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) !=
            0 ||
        count == 0 || count > 1024)
        return;
    std::vector<RAWINPUTDEVICELIST> devices(count);
    const UINT read = GetRawInputDeviceList(devices.data(), &count,
                                            sizeof(RAWINPUTDEVICELIST));
    if (read == static_cast<UINT>(-1))
        return;
    devices.resize(std::min<std::size_t>(read, devices.size()));
    std::set<std::string> found;
    for (const auto& device : devices) {
        if (device.dwType != RIM_TYPEHID)
            continue;
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        UINT size = sizeof(info);
        const UINT written = GetRawInputDeviceInfoW(
            device.hDevice, RIDI_DEVICEINFO, &info, &size);
        if (written == static_cast<UINT>(-1) || written == 0 ||
            info.hid.usUsagePage != 1 ||
            (info.hid.usUsage != 4 && info.hid.usUsage != 5))
            continue;
        const std::string_view maker = info.hid.dwVendorId == 0x045E ? "Xbox"
                                       : info.hid.dwVendorId == 0x054C
                                           ? "PlayStation"
                                           : "other maker";
        found.insert(std::format("{} ({:04X}:{:04X})", maker,
                                 info.hid.dwVendorId, info.hid.dwProductId));
    }
    for (const auto& controller : found)
        facts.push_back({"Controller", controller});
}

struct Dated {
    fs::path path;
    fs::file_time_type written;
};

// Plain files of a folder with this beginning and extension, last one first.
std::vector<Dated> files_of(const fs::path& folder, std::wstring_view prefix,
                            std::wstring_view extension) {
    std::vector<Dated> files;
    std::error_code code;
    if (!is_plain_directory(folder))
        return files;
    for (fs::directory_iterator it(folder, code), end; !code && it != end;
         it.increment(code)) {
        const auto name = it->path().filename().wstring();
        if (!name.starts_with(prefix) || !name.ends_with(extension) ||
            !is_plain_file(it->path()))
            continue;
        std::error_code entry_code;
        const auto written = fs::last_write_time(it->path(), entry_code);
        if (!entry_code)
            files.push_back({it->path(), written});
    }
    std::sort(files.begin(), files.end(), [](const Dated& a, const Dated& b) {
        return a.written != b.written ? a.written > b.written
                                      : a.path.filename() > b.path.filename();
    });
    return files;
}

// The setup of launcher/wheel_page, as this program understands it: a text put
// in the file by hand is never copied.
std::string wheel_setup(const fs::path& root) {
    const auto file = root / L"etat" / L"volant.txt";
    std::error_code code;
    if (fs::symlink_status(file, code).type() == fs::file_type::not_found)
        return {};
    std::string text;
    std::string error;
    if (!read_small_file(file, input::wheel::kSetupBytes, text, error))
        return "cannot be read\r\n";
    const auto setup = input::wheel::read_setup(text);
    if (!setup)
        return "refused by the launcher\r\n";
    std::string out;
    for (const char c : input::wheel::write_setup(*setup)) {
        if (c == '\n')
            out += '\r';
        out += c;
    }
    return out;
}

void section(std::string& out, std::string_view title) {
    out += "\r\n== " + std::string(title) + " ==\r\n";
}

} // namespace

std::string session_summary(std::string_view report_json) {
    const auto parsed = json::parse(report_json, {64 * 1024, 8});
    if (!parsed.value || parsed.value->kind != json::Value::Kind::object ||
        word(*parsed.value, "command") != "play")
        return {};
    const auto result = word(*parsed.value, "result");
    const auto code = word(*parsed.value, "code");
    if (result.empty() || code.empty())
        return {};
    std::string out = result + ", " + code;
    const auto* details = json::find(*parsed.value, "details");
    if (details == nullptr || details->kind != json::Value::Kind::object)
        return out;
    if (const auto session = word(*details, "session"); !session.empty())
        out = session + ": " + out;
    if (const auto renderer =
            renderer_status(word(*details, "renderer"), false);
        !renderer.empty())
        out += ", " + renderer;
    if (const auto end = word(*details, "end_reason"); !end.empty())
        out += ", end " + end;
    if (const auto* exit = json::find(*details, "exit_code"))
        if (const auto number = json::as_unsigned(*exit); number && *number)
            out += std::format(", exit code 0x{:08X}", *number);
    if (const auto* anomalies = json::find(*details, "anomalies");
        anomalies != nullptr && anomalies->kind == json::Value::Kind::array)
        for (const auto& item : anomalies->items)
            if (const auto text = json::as_string(item); text && plain(*text))
                out += ", " + std::string(*text);
    std::string why;
    if (const auto play = read_player_report(report_json, why)) {
        if (play->play_ms)
            out += std::format(", {} ms", *play->play_ms);
        if (play->presented.has_value())
            out += *play->presented ? ", frame confirmed" : ", no frame";
        if (play->presented == true) {
            const auto* tick = json::find(*details, "first_frame_ms");
            const auto number = tick ? json::as_unsigned(*tick) : std::nullopt;
            if (number && play->play_ms && *number <= *play->play_ms)
                out += std::format(", first frame {} ms", *number);
        }
        if (play->dump.has_value())
            out += *play->dump ? ", dump recorded" : ", no dump";
        if (!play->diagnostic.empty())
            out += ", OAHU-" + play->diagnostic + " " + play->explanation;
    }
    return out;
}

std::string shareable_measure(std::string_view text) {
    if (!text.starts_with(kMeasureTitle) &&
        !text.starts_with(kFormerMeasureTitle))
        return {};
    text = text.substr(0, kMeasureBytes);
    std::string out;
    bool first = true;
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view()
                                             : text.substr(end + 1);
        while (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        const bool printable =
            std::all_of(line.begin(), line.end(),
                        [](char c) { return c >= 32 && c < 127; });
        const bool folder = line.find('\\') != std::string_view::npos ||
                            line.find(":/") != std::string_view::npos;
        if (!first && !line.empty() && printable && !folder)
            out += std::string(line) + "\r\n";
        first = false;
    }
    return out;
}

namespace {

std::string game_line(const PlayedSession& game) {
    std::string out = game.name + ": " + game_end_text(game.end, false);
    if (!game.reason.empty())
        out += ", " + game.reason;
    if (game.exit_code != 0)
        out += std::format(", exit code 0x{:08X}", game.exit_code);
    if (game.crash_file)
        out += ", crash file kept on the player's computer";
    return out;
}

// The trouble of a game, its wheel and one line per minute played: the latest
// ones, each kind up to its own limit.
GameLog game_trouble(const fs::path& root, const PlayedSession& game,
                     std::size_t limit) {
    GameLog trouble;
    std::string error;
    const auto log = read_game_log(root, game, error);
    if (!log) {
        trouble.lines.push_back({0, "[" + game_log_missing(error) + "]"});
        return trouble;
    }
    std::size_t problems = 0;
    std::size_t minutes = 0;
    std::size_t pauses = 0;
    std::size_t hitches = 0;
    std::size_t wheel = 0;
    std::size_t display = static_cast<std::size_t>(
        std::ranges::count_if(log->lines, said_of_display));
    for (auto line = log->lines.rbegin(); line != log->lines.rend(); ++line)
        if (said_of_display(*line)
                ? display-- <= kReportedDisplay || line->problem
            : line->problem        ? problems++ < limit
            : long_frame(*line)    ? pauses++ < 16
            : short_hitches(*line) ? hitches++ < 16
            : played_minute(*line) ? minutes++ < limit
                                   : said_of_wheel(*line) && wheel++ < limit)
            trouble.lines.push_back(*line);
    std::reverse(trouble.lines.begin(), trouble.lines.end());
    return trouble;
}

} // namespace

void add_game(TestReport& report, const PlayedSession& game,
              const GameLog& log) {
    report.game = game_line(game);
    report.log.clear();
    std::size_t size = 0;
    for (const auto& line : log.lines) {
        report.log.push_back(game_log_text(line));
        size += report.log.back().size() + 2;
    }
    if (size <= kReportedLogBytes)
        return;
    // A quarter from the start, the rest from the end.
    std::size_t start = 0;
    std::size_t kept = 0;
    while (kept < kReportedLogBytes / 4)
        kept += report.log[start++].size() + 2;
    std::size_t end = report.log.size();
    while (end > start &&
           kept + report.log[end - 1].size() + 2 <= kReportedLogBytes)
        kept += report.log[--end].size() + 2;
    const auto first = report.log.begin();
    const auto gap = std::format("[{} lines left out]", end - start);
    report.log.erase(first + static_cast<std::ptrdiff_t>(start),
                     first + static_cast<std::ptrdiff_t>(end));
    report.log.insert(report.log.begin() + static_cast<std::ptrdiff_t>(start),
                      gap);
}

std::string write_test_report(const TestReport& report) {
    std::string_view code = "OK";
    for (auto it = report.launcher.rbegin(); it != report.launcher.rend();
         ++it) {
        if (it->starts_with("stage start ok ") ||
            it->starts_with("stage verify ok ") ||
            it->starts_with("stage update ok ") ||
            it->starts_with("stage install ok ") ||
            it->starts_with("stage prepare ok ") ||
            it->starts_with("stage open ok "))
            break;
        if (it->starts_with("OAHU-")) {
            code = std::string_view(*it).substr(0, it->find(' '));
            break;
        }
    }
    if (!code.starts_with("OAHU-AV") && !report.sessions.empty()) {
        const std::string_view latest = report.sessions.front();
        if (const auto i = latest.find(", OAHU-D");
            i != std::string_view::npos) {
            const auto tail = latest.substr(i + 2);
            code = tail.substr(0, tail.find(' '));
        }
    }
    std::string out = diagnostic_summary(code, report.version) +
                      "Project O'ahu test report\r\n"
                      "Made on this computer at your request. Nothing was "
                      "sent: read it, then post it yourself.\r\n";
    out += "\r\nVersion: " + report.version + "\r\nMade at: " + report.made_at +
           "\r\n";
    const auto facts = [&out](std::string_view title,
                              const std::vector<TestReport::Fact>& list) {
        section(out, title);
        for (const auto& fact : list)
            out += fact.name + ": " + fact.value + "\r\n";
    };
    out += report.installation;
    std::string last = "unknown";
    for (const auto& item : report.launcher) {
        if (item.starts_with("stage ") && item.contains(" ok "))
            last = item;
    }
    out += "Last successful step (ms): " + last + "\r\n";
    facts("Computer", report.computer);
    facts("Options", report.options);
    if (!report.wheel.empty()) {
        section(out, "Steering wheel");
        out += report.wheel;
    }
    section(out, "Last sessions");
    for (const auto& line : report.sessions)
        out += line + "\r\n";
    if (report.sessions.empty())
        out += "none\r\n";
    if (!report.game.empty()) {
        section(out, "Game");
        out += report.game + "\r\n";
    }
    if (report.measures.empty()) {
        section(out, "Performance (Shift+F9 in the game)");
        out += "none\r\n";
    }
    for (std::size_t i = 0; i < report.measures.size(); ++i) {
        section(out, std::format("Performance {} of {}", i + 1,
                                 report.measures.size()));
        out += report.measures[i];
    }
    if (!report.log.empty()) {
        section(out, "Log");
        for (const auto& line : report.log)
            out += line + "\r\n";
    }
    if (!report.launcher.empty()) {
        section(out, "Launcher");
        for (const auto& line : report.launcher)
            out += line + "\r\n";
    }
    for (const auto& one : report.earlier) {
        section(out, "Earlier game");
        out += one.game + "\r\n";
        for (const auto& line : one.log)
            out += line + "\r\n";
    }
    return out;
}

std::vector<TestReport::Fact> read_computer() {
    std::vector<TestReport::Fact> facts;
    facts.push_back({"Windows", windows_version()});
    facts.push_back(
        {"Processor",
         std::format("{}, {} threads",
                     registry_text(L"HARDWARE\\DESCRIPTION\\System\\"
                                   L"CentralProcessor\\0",
                                   L"ProcessorNameString"),
                     GetActiveProcessorCount(ALL_PROCESSOR_GROUPS))});
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory))
        facts.push_back(
            {"Memory",
             std::format("{:.0f} GB", static_cast<double>(memory.ullTotalPhys) /
                                          (1024.0 * 1024.0 * 1024.0))});
    add_screens_and_cards(facts);
    std::string hdr = "unknown";
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) ==
            ERROR_SUCCESS &&
        paths && paths <= 64 && modes <= 256) {
        std::vector<DISPLAYCONFIG_PATH_INFO> active(paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> details(modes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, active.data(),
                               &modes, details.data(),
                               nullptr) == ERROR_SUCCESS) {
            for (UINT32 index = 0; index < paths; ++index) {
                DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color{};
                color.header.type =
                    DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
                color.header.size = sizeof(color);
                color.header.adapterId = active[index].targetInfo.adapterId;
                color.header.id = active[index].targetInfo.id;
                if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS)
                    facts.push_back(
                        {"Advanced color",
                         color.advancedColorEnabled ? "enabled" : "disabled"});
            }
        }
    }
    facts.push_back({"HDR", hdr});
    const auto before = facts.size();
    add_controllers(facts);
    if (facts.size() == before)
        facts.push_back({"Controller", "none connected now"});
    return facts;
}

namespace {

// Discord's answer holds quotes escaped with "\\", which look like a folder,
// and may repeat the texts it was sent: only its error number is kept.
std::string discord_refusal(std::string_view line, std::string_view said,
                            std::size_t at) {
    std::string out(line.substr(0, at + said.size()));
    const auto answer = line.substr(at + said.size());
    const auto key = answer.find("code");
    if (key == std::string_view::npos)
        return out;
    const auto first = answer.find_first_not_of("\\\": ", key + 4);
    if (first == std::string_view::npos)
        return out;
    auto last = first;
    while (last < answer.size() && last - first < 10 && answer[last] >= '0' &&
           answer[last] <= '9')
        ++last;
    if (last > first)
        out += " code " + std::string(answer.substr(first, last - first));
    return out;
}

// What a line says, without the time it starts with.
std::string_view without_time(std::string_view line) {
    const auto space = line.find(' ');
    return space == 20 && line[19] == 'Z' ? line.substr(21) : line;
}

} // namespace

std::string shareable_launcher_line(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.remove_suffix(1);
    const auto body = without_time(line);
    if (body.starts_with("stage ")) {
        const auto key = body.substr(6);
        for (std::string_view step : {"open", "verify", "update", "prepare",
                                      "start", "window", "install"}) {
            if (!key.starts_with(step) || key.size() <= step.size())
                continue;
            const auto status = key.substr(step.size());
            if (!status.starts_with(" ok ") && !status.starts_with(" failed "))
                return {};
            const auto ms = status.substr(status.starts_with(" ok ") ? 4 : 8);
            if (ms.empty() || ms.size() > 11 ||
                ms.find_first_not_of("0123456789") != ms.npos)
                return {};
            return std::string(body);
        }
        return {};
    }
    if (body.starts_with("OAHU-C1 ") || body.starts_with("OAHU-C2 ") ||
        body.starts_with("OAHU-C3 "))
        return classified_failure(body);
    if (body.starts_with("sharing error 32 ") ||
        body.starts_with("sharing error 33 "))
        return classified_failure("OAHU-B3 occupied " + std::string(body));
    if (body.starts_with("update not applied:") ||
        body.starts_with("offline update skipped:") ||
        body.starts_with("restart failed:") ||
        body.starts_with("session not started:") ||
        body.starts_with("player check rejected:") ||
        body.starts_with("reopen refused:") ||
        body.starts_with("version refused:") ||
        body.starts_with("self-check:") ||
        body.starts_with("first installation refused:"))
        return classified_failure(body);
    if (body.starts_with("trial started, output "))
        return "trial started, output [folder]";
    for (const std::string_view verb :
         {"started ", "installed ", "rolled back invalid trial to ",
          "restoring verified version: "}) {
        if (body.starts_with(verb) && parse_version(body.substr(verb.size())))
            return std::string(body);
    }
    std::string prefix;
    if (body.size() != line.size()) {
        constexpr std::string_view pattern = "0000-00-00T00:00:00Z ";
        for (std::size_t n = 0; n < pattern.size(); ++n)
            if (pattern[n] == '0' ? (line[n] < '0' || line[n] > '9')
                                  : line[n] != pattern[n])
                return {};
        prefix = line.substr(0, pattern.size());
    }
    auto payload = body;
    if (payload.starts_with("presence: ")) {
        prefix += "presence: ";
        payload.remove_prefix(10);
    }
    if (payload.starts_with("activity sent:"))
        return prefix + "activity sent:";
    for (std::string_view verb :
         {"Discord refused:", "Discord closed the connection:"})
        if (payload.starts_with(verb))
            return prefix + discord_refusal(payload, verb, 0);
    if (payload == "Discord not found; trying again later" ||
        (payload.starts_with("line ") && payload.size() <= 10 &&
         payload.substr(5).find_first_not_of("0123456789") ==
             std::string_view::npos))
        return prefix + std::string(payload);
    return {};
}

std::string game_log_missing(std::string_view error) {
    return error == kGameLogTooLarge ? "log too large to be joined"
                                     : "this game left no log";
}

TestReport gather_test_report(const fs::path& root, std::string version,
                              const OptionValues& values, bool game_running) {
    TestReport report;
    report.version = std::move(version);
    report.installation = installation_facts(root);
    report.made_at = utc_timestamp();
    report.computer = read_computer();
    ULARGE_INTEGER available{};
    const auto type = GetDriveTypeW(root.root_path().c_str());
    const auto free = type == DRIVE_FIXED || type == DRIVE_REMOVABLE;
    report.computer.push_back(
        {"Disk",
         free && GetDiskFreeSpaceExW(root.c_str(), &available, nullptr, nullptr)
             ? std::format("{} ({} MiB free)",
                           type == DRIVE_FIXED ? "fixed" : "removable",
                           available.QuadPart >> 20)
             : "unknown"});
    HANDLE token = nullptr;
    std::string account = "unknown";
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elevation{};
        DWORD size = 0;
        if (GetTokenInformation(token, TokenElevation, &elevation,
                                sizeof(elevation), &size))
            account = elevation.TokenIsElevated ? "elevated" : "not elevated";
        CloseHandle(token);
    }
    report.computer.push_back({"Account", account});
    for (const auto* name : {"Antivirus", "Overlays"})
        report.computer.push_back({name, "unknown"});
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    for (const auto* dll : {"d3d9.dll", "d3d12.dll", "d3dcompiler_47.dll",
                            "xinput1_4.dll", "vcruntime140.dll"}) {
        std::string result = "unknown";
        if (length && length < MAX_PATH)
            result = is_plain_file(fs::path(system) / widen(dll)) ? "present"
                                                                  : "not found";
        report.computer.push_back({std::string("System32 ") + dll, result});
    }
    for (const auto& option : option_table()) {
        const auto value = values.stored(option);
        report.options.push_back(
            {std::string(option.id),
             value ? std::string(*value) : std::string("default")});
    }
    report.wheel = wheel_setup(root);
    std::string text;
    std::string error;
    for (const auto& file : files_of(report_folder(root), L"play-", L".json")) {
        if (report.sessions.size() == kReportedSessions)
            break;
        if (!read_small_file(file.path, 64 * 1024, text, error))
            continue;
        if (auto line = session_summary(text); !line.empty())
            report.sessions.push_back(std::move(line));
    }
    const auto games = played_sessions(root, game_running);
    if (!games.empty())
        add_game(report, games.front(),
                 game_trouble(root, games.front(), kReportedTrouble));
    for (std::size_t i = 1; i < games.size() && i <= kReportedEarlier; ++i) {
        TestReport::Earlier one{game_line(games[i]), {}};
        for (const auto& line :
             game_trouble(root, games[i], kReportedEarlierLines).lines)
            one.log.push_back(game_log_text(line));
        report.earlier.push_back(std::move(one));
    }
    // The launcher writes one log a day.
    for (const auto& file : files_of(log_folder(root), L"lanceur-", L".log")) {
        if (!read_small_file(file.path, 4 * 1024 * 1024, text, error))
            continue;
        std::string_view rest = text;
        // Discord closed says the same every 30 seconds: one line, first time.
        std::vector<std::pair<std::string, std::size_t>> said;
        while (!rest.empty()) {
            const auto end = rest.find('\n');
            if (auto line = shareable_launcher_line(rest.substr(0, end));
                !line.empty()) {
                if (!said.empty() &&
                    without_time(said.back().first) == without_time(line))
                    ++said.back().second;
                else
                    said.emplace_back(std::move(line), 1);
            }
            rest = end == std::string_view::npos ? std::string_view()
                                                 : rest.substr(end + 1);
        }
        std::vector<std::string> lines;
        for (auto& [line, times] : said)
            lines.push_back(times > 1 ? std::format("{} (x{})", line, times)
                                      : std::move(line));
        const auto kept = std::min(lines.size(), kReportedLauncher);
        report.launcher.assign(lines.end() - static_cast<std::ptrdiff_t>(kept),
                               lines.end());
        break;
    }
    // Written by the mod's performance panel (perf_panel_host).
    for (const auto& file :
         files_of(root / L"joueur" / L"rapports", L"performance-", L".txt")) {
        if (report.measures.size() == kReportedMeasures)
            break;
        if (!read_small_file(file.path, kMeasureBytes, text, error))
            continue;
        if (auto measure = shareable_measure(text); !measure.empty()) {
            const auto stem = narrow(file.path.stem().wstring());
            report.measures.push_back(
                (plain(stem) ? "Taken: " + stem + "\r\n" : std::string()) +
                measure);
        }
    }
    return report;
}

fs::path save_test_report(const fs::path& root, const TestReport& report,
                          std::string& error) {
    const auto folder = report_folder(root);
    if (!ensure_plain_directory(root / L"etat", error) ||
        !ensure_plain_directory(folder, error))
        return {};
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const auto file =
        folder /
        widen(std::format("playtest-{:04}{:02}{:02}-{:02}{:02}{:02}"
                          "-{:03}.txt",
                          now.wYear, now.wMonth, now.wDay, now.wHour,
                          now.wMinute, now.wSecond, now.wMilliseconds));
    if (!write_new_file(file, write_test_report(report), error))
        return {};
    return file;
}

} // namespace tdur::launcher
