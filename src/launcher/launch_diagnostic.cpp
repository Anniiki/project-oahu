#include "launch_diagnostic.hpp"

#include "tdur/launcher/updater.hpp"
#include <algorithm>
#include <format>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

namespace tdur::launcher {
namespace {
struct Finding {
    std::string_view code, problem, step, action;
};
constexpr Finding findings[] = {
    {"OK", "No failure reported", "Launcher", "No action required"},
    {"AVM", "Program missing, possible antivirus removal", "File check",
     "Check protection history before repairing once from the signed ZIP"},
    {"AV225", "Windows blocked the file (225)", "File access",
     "Check protection history and send this report"},
    {"AV226", "Windows removed the file (226)", "File access",
     "Check protection history and send this report"},
    {"AVR", "Program missing again after repair", "File check",
     "Stop repairing and send this report"},
    {"A1", "Archive not extracted", "Starter",
     "Extract the whole ZIP and start ProjetOahu.exe"},
    {"A2", "Incomplete or invalid package", "Extraction",
     "Extract the full signed package again"},
    {"A4", "Destination unavailable", "Installation",
     "Choose a local folder with enough free space"},
    {"A5", "Installation interrupted", "Copy", "Reopen the extracted ZIP"},
    {"A6", "Game files unavailable", "Preparation",
     "Check the installed game or use your own disc"},
    {"B2", "Installed files differ", "Integrity check",
     "Reopen the same or a newer signed ZIP to repair"},
    {"B2S", "Starter differs", "Starter",
     "Close the game and reopen the extracted ZIP"},
    {"B3", "File in use", "Verification", "Wait a few seconds and retry"},
    {"B5", "Program still running", "Repair",
     "Close the running program and retry"},
    {"B6", "Installation state unreadable", "Startup",
     "Reopen the extracted ZIP to recover the installation"},
    {"B7", "Registration incomplete", "Windows shortcuts",
     "Reopen the extracted ZIP"},
    {"B8", "Another installation found", "Installation",
     "Check the selected drive and folder"},
    {"C1", "Update service unavailable", "Update",
     "Play offline or try the update later"},
    {"C2", "Update refused", "Verification", "Keep the installed version"},
    {"C3", "New version did not start", "Trial", "Use the previous version"},
    {"D1", "No image. Possible original game licence issue", "Startup",
     "Try the 64-bit client"},
    {"D2", "Library initialization failed", "Startup",
     "Check the game files and system libraries"},
    {"D2B", "Invalid executable or library format", "Startup",
     "Repair the game and its dependencies"},
    {"D2R", "Library refused", "Startup",
     "Repair the installation from its signed ZIP"},
    {"D3", "Game stopped unexpectedly", "Game", "Try the standard renderer"},
    {"D3H", "Game stopped responding", "Game", "Try the standard renderer"},
    {"D4", "Missing dependency", "Startup", "Check the required libraries"},
    {"D5", "Direct rendering unavailable", "Graphics",
     "Use the standard renderer"},
    {"D6", "Display mode refused", "Graphics", "Try windowed mode"},
    {"E1", "Installation cannot be safely written", "Access check",
     "Choose a private local folder"},
    {"E2", "Window could not open", "Display",
     "Reconnect the display and restart the launcher"},
    {"E3", "Removal could not finish", "Uninstall",
     "Reopen the ZIP to repair before uninstalling"},
    {"ERR", "Unclassified refusal", "Launcher",
     "Read the error message before trying again"}};
static_assert([] {
    for (const auto& item : findings)
        if (std::ranges::count(findings, item.code, &Finding::code) != 1)
            return false;
    return true;
}());
const Finding& finding(std::string_view code) {
    if (code.starts_with("OAHU-"))
        code.remove_prefix(5);
    for (const auto& item : findings)
        if (item.code == code)
            return item;
    return findings[std::size(findings) - 1];
}
std::string_view classify(std::string_view why) {
    if (why.contains("OAHU-AVR"))
        return "AVR";
    if (why.contains("(error 225)"))
        return "AV225";
    if (why.contains("(error 226)"))
        return "AV226";
    if (why.starts_with("OAHU-"))
        return finding(why.substr(0, why.find(' '))).code;
    if (why.contains("error 32)") || why.contains("error 33)") ||
        why.contains("sharing violation"))
        return "B3";
    if (why.contains("busy:"))
        return "B5";
    if (!suspect_program(why).empty())
        return "AVM";
    if (why.contains("bootstrap:"))
        return "B2S";
    if (why.contains("state:"))
        return "B6";
    if (why.contains("package:") || why.contains("in the package"))
        return "A2";
    if (why.contains("folder:") || why.contains("version refused:") ||
        why.contains("self-check:"))
        return "B2";
    return "ERR";
}
constexpr std::string_view programs[] = {
    kLauncherFileName,      kBootstrapFileName,
    "tdur_player.exe",      "dinput8.dll",
    "tdur_drive_world.exe", "tdur_observe_launch.exe",
    "tdur_dump_helper.exe", "tdur_prepare_video_config.exe"};
bool names(std::string_view text, std::string_view file) {
    auto at = text.rfind(file);
    if (at == text.npos ||
        (at && std::string_view(" =/\\").find(text[at - 1]) == text.npos))
        return false;
    auto rest = text.substr(at + file.size());
    if (rest.starts_with(".part"))
        rest.remove_prefix(5);
    return rest.empty() || rest.front() == ' ';
}
std::string_view component(std::string_view detail) {
    for (auto file : programs)
        if (names(detail, file))
            return file;
    for (std::string_view file :
         {kEnvelopeFileName, kMarkerFileName, std::string_view("courant.json"),
          std::string_view("options.json")})
        if (names(detail, file))
            return file;
    return "unknown";
}
} // namespace
std::string_view suspect_program(std::string_view detail) {
    if (detail.contains("missing file: ") ||
        detail.contains("missing file in the package: ") ||
        detail.contains("(error 2)") || detail.contains("(error 225)") ||
        detail.contains("(error 226)"))
        for (auto file : programs)
            if (names(detail, file))
                return file;
    return {};
}

std::string antivirus_notice(Language language, std::string_view detail) {
    auto code = classify(detail);
    if (!code.starts_with("AV"))
        return {};
    auto file = component(detail);
    std::string text = file == "unknown" ? "" : std::string(file) + "\r\n";
    text += translated(
        language,
        code == "AVR" ? "The file disappeared again. Check your antivirus "
                        "history before retrying."
        : code == "AV225"
            ? "Windows blocked this file. Check your antivirus history."
            : "Your antivirus may have removed this file. Check its history.");
    return text + "\r\n\r\n";
}
void report_stage(const Logger* log, std::string_view step, bool ok,
                  std::uint64_t started) noexcept try {
    if (log)
        log->line(std::format("stage {} {} {}", step, ok ? "ok" : "failed",
                              GetTickCount64() - started));
} catch (...) {
}

std::string classified_failure(std::string_view detail) {
    std::string_view condition = "unknown";
    for (std::string_view word :
         {"missing", "unexpected", "differs", "occupied", "busy", "invalid",
          "modified", "corrupt", "denied"})
        if (detail.contains(word)) {
            condition = word;
            break;
        }
    return std::format("OAHU-{} file={} condition={}", classify(detail),
                       component(detail), condition);
}
std::string diagnostic_summary(std::string_view code,
                               std::string_view version) {
    const auto& row = finding(code);
    return std::format("Problem: {}\r\nStage: {}\r\nCode: OAHU-{}\r\nVersion: "
                       "{}\r\nAction: {}\r\n",
                       row.problem, row.step, row.code,
                       parse_version(version) ? version : "unknown",
                       row.action);
}
std::string installation_facts(const std::filesystem::path& root) {
    InstallState state;
    std::string error;
    if (root.empty() || !is_plain_directory(root) ||
        !is_plain_directory(root / L"etat") || !load_state(root, state, error))
        return "Installed version: unknown\r\n";
    std::string out = std::format(
        "Installed version: {} ({})\r\nPrevious: {}\r\nHighest: {}\r\nStarter "
        "present: {}\r\n",
        to_string(state.current),
        state.state == SlotState::trial ? "trial" : "confirmed",
        state.previous ? to_string(*state.previous) : "none",
        to_string(state.highest_version),
        is_plain_file(root / widen(kBootstrapFileName)) ? "yes" : "no");
    for (const auto& failed : state.refused)
        out += "Refused release: " + to_string(failed.version) + "\r\n";
    return out;
}
std::string failure_report(std::string_view detail,
                           const std::filesystem::path& root) {
    return diagnostic_summary(classify(detail), TDUR_PACKAGE_VERSION) +
           "Project O'ahu local report. Nothing sent.\r\n" +
           classified_failure(detail) + "\r\n" + installation_facts(root);
}

namespace {
struct DialogData {
    std::wstring message, label, retry_label, cancel;
    bool retry;
};
INT_PTR CALLBACK dialog_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        const auto& data = *reinterpret_cast<const DialogData*>(lp);
        SetWindowTextW(hwnd, L"Project Oʻahu");
        const auto control = [&](const wchar_t* type, const wchar_t* caption,
                                 DWORD style, RECT area, int id) {
            MapDialogRect(hwnd, &area);
            const auto child = CreateWindowExW(
                0, type, caption, WS_CHILD | WS_VISIBLE | style, area.left,
                area.top, area.right - area.left, area.bottom - area.top, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                GetModuleHandleW(nullptr), nullptr);
            SendMessageW(
                child, WM_SETFONT,
                reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),
                TRUE);
        };
        control(L"EDIT", data.message.c_str(),
                ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_TABSTOP,
                {8, 7, 326, 103}, 120);
        control(L"BUTTON", data.label.c_str(), WS_TABSTOP, {8, 109, 171, 128},
                121);
        if (data.retry) {
            control(L"BUTTON", data.retry_label.c_str(),
                    WS_TABSTOP | BS_DEFPUSHBUTTON, {177, 109, 249, 128},
                    IDRETRY);
        }
        control(L"BUTTON", data.retry ? data.cancel.c_str() : L"OK", WS_TABSTOP,
                {254, 109, 326, 128}, IDCANCEL);
        SetFocus(GetDlgItem(hwnd, data.retry ? IDRETRY : IDCANCEL));
        return FALSE;
    }
    if (msg == WM_CLOSE) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    if (msg != WM_COMMAND)
        return FALSE;
    const auto id = LOWORD(wp);
    if (id != 121 && id != IDCANCEL && id != IDRETRY)
        return FALSE;
    EndDialog(hwnd, id);
    return TRUE;
}

void export_text(std::string_view content) {
    // No suggested personal folder, history entry or replacement of a file.
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto save = [&] {
        Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr,
                                    CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(dialog.GetAddressOf()))))
            return false;
        if (FAILED(dialog->SetOptions(FOS_FORCEFILESYSTEM |
                                      FOS_DONTADDTORECENT |
                                      FOS_NOTESTFILECREATE | FOS_PATHMUSTEXIST |
                                      FOS_NODEREFERENCELINKS)))
            return false;
        dialog->SetFileName(L"ProjectOahu-report.txt");
        const auto shown = dialog->Show(nullptr);
        if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return true;
        Microsoft::WRL::ComPtr<IShellItem> item;
        PWSTR selected = nullptr;
        if (FAILED(shown) || FAILED(dialog->GetResult(item.GetAddressOf())) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected)))
            return false;
        const std::filesystem::path path(selected);
        CoTaskMemFree(selected);
        std::string error;
        return path.extension() == L".txt" &&
               write_new_file(path, content, error);
    };
    const bool saved = save();
    if (SUCCEEDED(init))
        CoUninitialize();
    if (!saved)
        MessageBoxW(nullptr, L"Choose a new .txt file.", L"Project Oʻahu",
                    MB_OK | MB_ICONWARNING);
}
} // namespace
int report_dialog(std::wstring text, Language language, std::string_view detail,
                  const std::filesystem::path& root, bool retry) {
    text = widen(antivirus_notice(language, detail)) + text;
    text += L"\r\n\r\n" + widen(classified_failure(detail));
    const DialogData data{std::move(text),
                          widen(translated(language, "Create a test report")),
                          widen(translated(language, "Retry")),
                          widen(translated(language, "Cancel")), retry};
    struct Layout {
        DLGTEMPLATE dialog;
        WORD menu = 0, window = 0, title = 0;
    };
    Layout layout{};
    layout.dialog.style =
        WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_CENTER | DS_MODALFRAME;
    layout.dialog.cx = 334;
    layout.dialog.cy = 135;
    for (;;) {
        const auto answer = DialogBoxIndirectParamW(
            GetModuleHandleW(nullptr), &layout.dialog, nullptr, dialog_proc,
            reinterpret_cast<LPARAM>(&data));
        if (answer == -1)
            return MessageBoxW(nullptr, data.message.c_str(), L"Project Oʻahu",
                               MB_ICONERROR | (retry ? MB_RETRYCANCEL : MB_OK));
        if (answer != 121)
            return answer == IDRETRY ? IDRETRY : IDCANCEL;
        export_text(failure_report(detail, root));
    }
}
} // namespace tdur::launcher
