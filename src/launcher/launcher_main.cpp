// tdur_launcher.exe, the launcher of Project Oahu.
// Commands without a window: check for an update, apply it, verify an
// envelope. Without a command, or when the bootstrap starts it, the launcher
// checks the version folder it runs from, then opens its window (release
// build); the test variant writes its health file at once instead and never
// opens a window.
//
// The test variant (TDUR_LAUNCHER_FIXTURE) takes its root, channel, base
// address and public key on the command line and refuses to run without all
// of them; the release build derives its root from its own location and only
// knows the compiled channel and keys.

#include "launch_diagnostic.hpp"
#include "tdur/launcher/command_line.hpp"
#include "tdur/launcher/disc_install.hpp"
#include "tdur/launcher/game_folder.hpp"
#include "tdur/launcher/player.hpp"
#include "tdur/launcher/trusted_keys.hpp"
#include "tdur/launcher/uninstall.hpp"
#include "tdur/launcher/updater.hpp"

#include "tdur/launcher/install_root.hpp"
#if !defined(TDUR_LAUNCHER_FIXTURE)
#include "tdur/render/d3d9sm2/cache.hpp"
#include "ui_window.hpp"
#include <xinput.h>
#endif

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <exception>
#include <format>
#include <memory>
#include <stop_token>
#include <thread>

#if !defined(TDUR_LAUNCHER_VERSION)
#error TDUR_LAUNCHER_VERSION must be defined by the build
#endif

namespace {

using namespace tdur::launcher;
namespace fs = std::filesystem;

#if defined(TDUR_LAUNCHER_FIXTURE)
constexpr std::string_view kBuild = "TDUR-LAUNCHER-FIXTURE-BUILD";
constexpr bool kFixture = true;
#else
constexpr std::string_view kBuild = "release";
constexpr bool kFixture = false;
#endif

// Read back by the release script, which refuses a launcher built for
// another version than the manifest it writes.
constexpr char kVersionMarker[] =
    "TDUR-LAUNCHER-VERSION=" TDUR_LAUNCHER_VERSION;
constexpr std::size_t kVersionMarkerPrefix = 22;

constexpr int kExitOk = 0;
constexpr int kExitRefused = 1;
constexpr int kExitUsage = 2;
constexpr int kExitLocal = 3;
constexpr int kExitSelfCheck = 4;

struct Session {
    fs::path root;
    ChannelPolicy channel;
    std::vector<std::uint8_t> key_blob;
    std::string key_id;
    std::vector<TrustedKey> fixture_keys;
    std::span<const TrustedKey> keys;
    CngVerifier verifier;
    std::unique_ptr<WinHttpTransport> transport;
    RetryPolicy retry;
    Logger log;
#if defined(TDUR_LAUNCHER_FIXTURE)
    // Test hooks: the progress of an update is kept for the check, and a
    // stop is requested once a given number of bytes is reached.
    mutable std::atomic<bool> cancel{false};
    std::uint64_t cancel_at = 0;
    std::uint64_t cancel_after_ms = 0;
    mutable std::string progress_lines;
#endif

    void bind_registration(RegistrationPlaces& places) const {
        places.keep_versions = [this](const fs::path& folder) {
            auto check = config();
            check.root = folder;
            const auto parent = programme_folder(folder);
            std::error_code ec;
            for (fs::directory_iterator it(parent, ec), end; !ec && it != end;
                 it.increment(ec)) {
                const auto version =
                    parse_version(narrow(it->path().filename().wstring()));
                if (!version ||
                    it->path() != version_folder(folder, *version) ||
                    !is_plain_directory(it->path()))
                    continue;
                const auto result = verify_version_folder(check, *version, 0);
                if (result.ok || result.detail.contains("(error 32)") ||
                    result.detail.contains("(error 33)") ||
                    result.detail.contains("(error 5)"))
                    return true;
            }
            return bool(ec);
        };
    }

    UpdaterConfig config() const {
        UpdaterConfig result;
        result.root = root;
        result.channel = channel;
        result.keys = keys;
        result.verifier = &verifier;
        result.transport = transport.get();
        result.retry = retry;
        result.log = &log;
#if defined(TDUR_LAUNCHER_FIXTURE)
        result.cancel = &cancel;
        result.progress = [this](std::uint64_t done, std::uint64_t total) {
            progress_lines += std::format("{} {}\n", done, total);
            if (cancel_at != 0 && done >= cancel_at)
                cancel = true;
        };
#endif
        return result;
    }
};

int finish(const Arguments& arguments, JsonObject& result, int code) {
    result.text("build", kBuild);
    result.text("launcher_version",
                std::string_view(kVersionMarker).substr(kVersionMarkerPrefix));
    const std::string text = result.str();
    write_standard_output(text);
    if (const auto* out = arguments.value(L"--out")) {
        std::string error;
        if (!write_file_atomically(fs::path(*out), text, error)) {
            write_standard_error("tdur_launcher: " + error + "\n");
            return kExitLocal;
        }
    }
    return code;
}

int usage(const std::string& message) {
    write_standard_error("tdur_launcher: " + message + "\n");
    return kExitUsage;
}

// <root>\programme\<version>\tdur_launcher.exe: the root and the version of
// the folder this launcher runs from.
struct OwnPlace {
    fs::path root;
    Version version;
};

std::optional<OwnPlace> own_place(std::string& error) {
    const auto exe = executable_path();
    if (!exe) {
        error = "cannot locate the launcher";
        return std::nullopt;
    }
    const fs::path folder = exe->parent_path();
    const fs::path programme = folder.parent_path();
    const auto version = parse_version(narrow(folder.filename().wstring()));
    if (!version || !same_name_ignoring_case(programme.filename().wstring(),
                                             L"programme")) {
        error = "the launcher is not inside an installation";
        return std::nullopt;
    }
    return OwnPlace{programme.parent_path(), *version};
}

enum class RootSource { none, configured, own_place };

// Fills the session; returns an empty string or the reason of a refusal.
std::string prepare(const Arguments& arguments, Session& session,
                    RootSource root_source) {
#if defined(TDUR_LAUNCHER_FIXTURE)
    // Test settings come from the command line, or from the environment when
    // the bootstrap starts the test variant inside a version folder.
    const auto setting =
        [&](std::wstring_view option,
            const wchar_t* variable) -> std::optional<std::wstring> {
        if (const auto* value = arguments.value(option))
            return *value;
        wchar_t buffer[1024]{};
        const DWORD length = GetEnvironmentVariableW(variable, buffer, 1024);
        if (length > 0 && length < 1024)
            return std::wstring(buffer, length);
        return std::nullopt;
    };
    const auto base =
        setting(L"--fixture-base-url", L"TDUR_LAUNCHER_FIXTURE_BASE_URL");
    const auto channel =
        setting(L"--fixture-channel", L"TDUR_LAUNCHER_FIXTURE_CHANNEL");
    const auto key =
        setting(L"--fixture-public-key", L"TDUR_LAUNCHER_FIXTURE_PUBLIC_KEY");
    if (!base || !channel || !key)
        return "the test variant needs --fixture-base-url, "
               "--fixture-channel and --fixture-public-key";
    if (root_source == RootSource::configured) {
        const auto* root = arguments.value(L"--fixture-root");
        if (root == nullptr)
            return "the test variant needs --fixture-root";
        session.root = fs::path(*root);
    }
    const std::string base_text = narrow(*base);
    if (!base_text.ends_with("/") ||
        !parse_url(base_text, UrlMode::https_or_loopback_http))
        return "invalid --fixture-base-url";
    const std::string name = narrow(*channel);
    if (name != "public")
        return "invalid --fixture-channel";
    const auto blob = decode_hex(narrow(*key));
    if (!blob || blob->size() != kPublicBlobBytes)
        return "invalid --fixture-public-key";
    session.channel.name = name;
    session.channel.envelope_url =
        base_text + "releases/download/player-updates/oahu-" + name + ".json";
    session.channel.download_prefix = base_text + "releases/download/";
    session.channel.notes_prefix = base_text + "releases/tag/";
    session.channel.source_commit_field = "public_source_commit";
    session.channel.url_mode = UrlMode::https_or_loopback_http;
    session.key_blob = *blob;
    session.key_id = key_id_of(session.key_blob);
    session.fixture_keys.push_back(
        {session.key_id, session.channel.name, session.key_blob});
    session.keys = session.fixture_keys;
    const bool fast = arguments.has(L"--fixture-fast");
    HttpTimeouts timeouts;
    if (fast) {
        timeouts = {3000, 3000, 3000, 3000};
        session.retry = {2, 50, 1};
    }
    const auto count = [&](std::wstring_view option, std::uint64_t& out) {
        const auto* text = arguments.value(option);
        if (text == nullptr)
            return true;
        wchar_t* end = nullptr;
        out = std::wcstoull(text->c_str(), &end, 10);
        return !text->empty() && end != nullptr && *end == L'\0' && out != 0;
    };
    if (!count(L"--fixture-cancel-at", session.cancel_at))
        return "invalid --fixture-cancel-at";
    if (!count(L"--fixture-cancel-after-ms", session.cancel_after_ms) ||
        session.cancel_after_ms > 60000)
        return "invalid --fixture-cancel-after-ms";
    session.transport = std::make_unique<WinHttpTransport>(
        L"ProjetOahu-Launcher-Test", timeouts, true);
#else
    (void)arguments;
    session.channel = compiled_channel();
    session.keys = compiled_keys();
    session.transport = std::make_unique<WinHttpTransport>(
        widen(std::string("ProjetOahu-Launcher/") + TDUR_LAUNCHER_VERSION),
        HttpTimeouts{}, false);
#endif
    if (root_source == RootSource::own_place) {
        std::string error;
        const auto place = own_place(error);
        if (!place)
            return error;
        session.root = place->root;
    }
    if (!session.root.empty())
        session.log = Logger(log_folder(session.root), "lanceur", kFixture);
    if (!session.transport->ok())
        session.log.line("OAHU-C1 network session unavailable");
    return {};
}

int command_verify(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "verify-envelope");
    std::string text;
    std::string error;
    if (!read_small_file(fs::path(*arguments.value(L"--verify-envelope")),
                         kMaxEnvelopeBytes, text, error)) {
        result.text("status", "local-error");
        result.text("detail", error);
        return finish(arguments, result, kExitLocal);
    }
    const auto opened = open_envelope(session.config(), text);
    if (!opened.manifest) {
        result.text("status", "refused");
        result.text("detail", opened.detail);
        return finish(arguments, result, kExitRefused);
    }
    result.text("status", "ok");
    result.text("version", to_string(opened.manifest->version));
    result.number("sequence", opened.manifest->sequence);
    return finish(arguments, result, kExitOk);
}

void describe_check(JsonObject& result, const CheckOutcome& check) {
    result.text("check", describe(check.status));
    result.text("installed", to_string(check.state.current));
    if (check.manifest) {
        result.text("available", to_string(check.manifest->version));
        result.number("sequence", check.manifest->sequence);
        result.text("notes_en", check.manifest->notes_en);
        result.text("notes_fr", check.manifest->notes_fr);
    }
}

int check_exit(CheckStatus status) {
    switch (status) {
    case CheckStatus::network_error:
    case CheckStatus::refused:
        return kExitRefused;
    case CheckStatus::local_error:
        return kExitLocal;
    default:
        return kExitOk;
    }
}

int command_check(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "check-update");
    const auto check = check_for_update(session.config());
    result.text("status", describe(check.status));
    result.text("detail", check.detail);
    describe_check(result, check);
    return finish(arguments, result, check_exit(check.status));
}

int command_apply(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "apply-update");
    const auto config = session.config();
    const auto check = check_for_update(config);
    describe_check(result, check);
    if (check.status == CheckStatus::network_error ||
        check.status == CheckStatus::refused ||
        check.status == CheckStatus::local_error) {
        result.text("status", describe(check.status));
        result.text("detail", check.detail);
        return finish(arguments, result, check_exit(check.status));
    }
#if defined(TDUR_LAUNCHER_FIXTURE)
    // Test hook: a stop requested after a delay, as when the window closes
    // during a download.
    std::jthread stopper;
    if (session.cancel_after_ms != 0)
        stopper = std::jthread([&session](std::stop_token token) {
            const ULONGLONG until = GetTickCount64() + session.cancel_after_ms;
            while (!token.stop_requested() && GetTickCount64() < until)
                Sleep(10);
            if (!token.stop_requested())
                session.cancel = true;
        });
#endif
    const auto applied = apply_update(config, check);
    result.text("status", describe(applied.status));
    result.text("detail", applied.detail);
    result.number("downloaded_bytes", applied.downloaded_bytes);
    result.number("local_copies", applied.local_copies);
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (const auto* out = arguments.value(L"--fixture-progress-out")) {
        std::string error;
        if (!write_file_atomically(fs::path(*out), session.progress_lines,
                                   error))
            return usage("progress not written: " + error);
    }
#endif
    switch (applied.status) {
    case ApplyStatus::applied:
    case ApplyStatus::nothing_to_apply:
        return finish(arguments, result, kExitOk);
    case ApplyStatus::local_error:
        return finish(arguments, result, kExitLocal);
    default:
        return finish(arguments, result, kExitRefused);
    }
}

// Self-check before the launcher runs, identical in the test variant and in
// the release build: the version of the folder it runs from must be the
// current or the previous one of the pointer, and the folder must verify
// entirely before any health file is written.
struct SelfCheck {
    Version version;
    std::uint64_t sequence = 0;
    std::optional<Manifest> manifest;
};

bool self_check(const Session& session, SelfCheck& out, std::string& error) {
    const auto config = session.config();
    const auto place = own_place(error);
    InstallState state;
    if (!place || !load_state(config.root, state, error))
        return false;
    const Version version = place->version;
    std::uint64_t sequence = 0;
    if (version == state.current)
        sequence = state.current_sequence;
    else if (state.previous && version == *state.previous)
        sequence = state.previous_sequence;
    if (sequence == 0) {
        error = to_string(version) +
                " is neither the current nor the previous version";
        return false;
    }
    auto folder = verify_version_folder(config, version, sequence);
    if (!folder.ok) {
        error = "folder does not verify: " + folder.detail;
        return false;
    }
    out.version = version;
    out.sequence = sequence;
    out.manifest = std::move(folder.manifest);
    return true;
}

#if !defined(TDUR_LAUNCHER_FIXTURE)
// Shown under Play when this release carries no player mode.
constexpr Text kPlayComing{
    "Jouer arrive avec une prochaine version du lanceur.",
    "Play comes with a coming version of the launcher."};
constexpr Text kDamaged{
    "Ouvrez ProjetOahu.exe dans le ZIP téléchargé et décompressé pour réparer "
    "Project Oʻahu. Le détail figure dans etat\\journaux.",
    "Run ProjetOahu.exe from the extracted download to repair Project Oʻahu. "
    "See etat\\journaux for details."};
constexpr Text kNotInstalled{
    "Project Oʻahu n'est pas installé dans ce dossier : démarrez-le par "
    "ProjetOahu.exe.",
    "Project Oʻahu is not installed in this folder: start it with "
    "ProjetOahu.exe."};

int open_window(const Arguments& arguments, Session& session,
                const SelfCheck& checked) {
    WindowContext context;
    context.root = session.root;
    context.updater = session.config();
    context.installed = checked.version;
    context.installed_sequence = checked.sequence;
    if (checked.manifest) {
        context.installed_notes_en = checked.manifest->notes_en;
        context.installed_notes_fr = checked.manifest->notes_fr;
    }
    if (const auto* health = arguments.value(L"--health-file"))
        context.health_file = fs::path(*health);
    context.bootstrap = session.root / L"ProjetOahu.exe";
    if (const auto* failed = arguments.value(L"--rolled-back-from"))
        context.rolled_back_from = parse_version(narrow(*failed));
    context.play_available = false;
    context.play_reason = kPlayComing;
    if (!context.health_file) {
        std::error_code temp_error;
        const auto temp = fs::temp_directory_path(temp_error);
        clean_installation(session.config(), temp_error ? fs::path{} : temp);
    }
    // The Windows entry follows the version that runs; written again when
    // it is missing, so that an installation always uninstalls.
    std::string error;
    if (auto places = user_registration_places(error)) {
        session.bind_registration(*places);
        context.places = *places;
        if (!refresh_uninstall_entry(*places, session.root,
                                     to_string(checked.version), false, error))
            session.log.line("uninstall entry not written: " + error);
        // Only for a confirmed version: a version on its trial start may be
        // rolled back to one that knows the former name alone.
        if (!context.health_file &&
            !rename_former_shortcuts(*places, session.root, error))
            session.log.line("former shortcut kept: " + error);
    } else {
        session.log.line("registration places unknown: " + error);
    }
    return run_window(std::move(context));
}

void show_local_message(const std::string& message) {
    show_message(message, message);
}

constexpr Text kInstallFailed{
    "Project Oʻahu n'a pas pu s'installer : ce dossier ne contient pas un "
    "paquet complet et signé. Décompressez de nouveau l'archive téléchargée.",
    "Project Oʻahu could not install: this folder does not hold a complete, "
    "signed package. Extract the downloaded archive again."};

int start_installed(Session& session, const fs::path& package) {
    std::string error;
    const auto activate = [&] {
        const auto lock = root_mutex_name(session.root);
        const auto name =
            L"ProjetOahuLauncher-" + lock.substr(lock.rfind(L'-') + 1);
        const auto window = FindWindowW(name.c_str(), nullptr);
        if (!window)
            return false;
        ShowWindowAsync(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(window);
        return true;
    };
    const auto launch = [&](const fs::path& bootstrap) {
        if (activate())
            return true;
        auto child = start_child(bootstrap, {}, false, error);
        if (!child)
            return false;
        close_child(*child);
        return true;
    };
    const auto lang = system_language();
    const auto where = "\n" + narrow(session.root.wstring()) + "\n\n";
    const auto damaged = translated(
        lang, "The installed version folder is incomplete or modified.");
    const auto consent = [&] {
        InstallState current;
        std::string why;
        if (!load_state(session.root, current, why) &&
            verified_recovery(session.config())) {
            const auto restore =
                std::string(translated(lang, "Restore the verified signed "
                                             "version of this installation?")) +
                where;
            return MessageBoxW(
                       nullptr, widen(restore).c_str(), L"Project Oʻahu",
                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
        }
        const auto question =
            antivirus_notice(lang, error) + std::string(damaged) + where +
            std::string(translated(
                lang, "Repair with this signed package of the same version? "
                      "Old files will be kept in the etat folder."));
        return MessageBoxW(nullptr, widen(question).c_str(), L"Project Oʻahu",
                           MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    };
    const auto offer = [&](const Version& version) {
        const auto text =
            local_format(lang, "Install version {} from this signed archive?",
                         to_string(version)) +
            where;
        return MessageBoxW(nullptr, widen(text).c_str(), L"Project Oʻahu",
                           MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    };
    bool retry_repair = false;
    for (;;) {
        if (reopen_installation(session.config(), launch, error, package,
                                consent, root_use, offer, retry_repair))
            return kExitOk;
        std::string message;
        if (error.starts_with("busy-update: ")) {
            message =
                local_format(lang,
                             "Close {} and select Retry. No program will "
                             "be closed automatically.",
                             error.ends_with("game") ? "Test Drive Unlimited"
                                                     : "Project Oʻahu") +
                where;
            // An ordinary situation: no error code and no report.
            if (MessageBoxW(nullptr, widen(message).c_str(), L"Project Oʻahu",
                            MB_RETRYCANCEL | MB_ICONINFORMATION) != IDRETRY)
                return kExitRefused;
            continue;
        } else if (error.starts_with("busy: ")) {
            if (installed_release(session.config()) && activate())
                return kExitOk;
            message = local_format(lang,
                                   "Close {} and select Retry. No program will "
                                   "be closed automatically.",
                                   error.substr(6)) +
                      where;
        } else {
            const auto reason =
                error.starts_with("folder:")
                    ? damaged
                    : translated(
                          lang, error.starts_with("bootstrap:")
                                    ? "The starter differs from the installed "
                                      "version."
                                    : "This installation could not be opened.");
            message =
                std::string(reason) + where +
                std::string(translated(
                    lang,
                    "Retry with a complete ZIP of this or a newer version. "
                    "Otherwise uninstall Project Oʻahu in Windows Settings and "
                    "run ProjetOahu.exe from the extracted ZIP."));
        }
        const bool repeat = error.contains("OAHU-AVR");
        if (repeat)
            message = where;
        if (report_dialog(widen(message), lang, error, session.root, true) !=
            IDRETRY)
            return kExitRefused;
        retry_repair = true;
    }
}

// No progress toggle here. The other root is always kept by default.
struct OtherCopy {
    std::wstring question, keep, clean;
    WORD held = 0;
    bool released = false;

    static INT_PTR CALLBACK procedure(HWND window, UINT msg, WPARAM w,
                                      LPARAM l) {
        auto* page =
            reinterpret_cast<OtherCopy*>(GetWindowLongPtrW(window, DWLP_USER));
        if (msg == WM_INITDIALOG) {
            page = reinterpret_cast<OtherCopy*>(l);
            SetWindowLongPtrW(window, DWLP_USER, l);
            SetWindowTextW(window, L"Project Oʻahu");
            const auto control = [&](const wchar_t* type,
                                     const std::wstring& label, int id,
                                     DWORD style, RECT rect) {
                MapDialogRect(window, &rect);
                const auto child = CreateWindowExW(
                    0, type, label.c_str(), WS_CHILD | WS_VISIBLE | style,
                    rect.left, rect.top, rect.right - rect.left,
                    rect.bottom - rect.top, window,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                    GetModuleHandleW(nullptr), nullptr);
                if (child)
                    SendMessageW(child, WM_SETFONT,
                                 SendMessageW(window, WM_GETFONT, 0, 0), TRUE);
                return child;
            };
            const auto text = control(L"STATIC", page->question, 101,
                                      SS_NOPREFIX, {10, 9, 306, 95});
            const auto keep_button =
                control(L"BUTTON", page->keep, IDCANCEL,
                        WS_TABSTOP | BS_DEFPUSHBUTTON, {12, 103, 148, 125});
            const auto clean_button =
                control(L"BUTTON", page->clean, IDYES,
                        WS_TABSTOP | BS_PUSHBUTTON, {166, 103, 302, 125});
            if (!text || !keep_button || !clean_button) {
                EndDialog(window, IDCANCEL);
                return TRUE;
            }
            SetTimer(window, 1, 50, nullptr);
            SetFocus(keep_button);
            return FALSE;
        }
        if (msg == WM_COMMAND && (LOWORD(w) == IDCANCEL || LOWORD(w) == IDYES ||
                                  LOWORD(w) == IDOK)) {
            EndDialog(window, LOWORD(w) == IDYES ? IDYES : IDCANCEL);
            return TRUE;
        }
        if (msg == WM_TIMER && page) {
            if (GetForegroundWindow() != window) {
                page->released = false;
                return TRUE;
            }
            WORD buttons = 0;
            for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
                XINPUT_STATE pad{};
                if (XInputGetState(slot, &pad) == ERROR_SUCCESS)
                    buttons |= pad.Gamepad.wButtons;
            }
            if (!buttons)
                page->released = true;
            const auto edges = buttons & ~page->held;
            page->held = buttons;
            if (!page->released)
                return TRUE;
            if (edges & XINPUT_GAMEPAD_B)
                EndDialog(window, IDCANCEL);
            else if (edges & XINPUT_GAMEPAD_A)
                EndDialog(window, GetFocus() == GetDlgItem(window, IDYES)
                                      ? IDYES
                                      : IDCANCEL);
            else if (edges &
                     (XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT))
                SendMessageW(window, WM_NEXTDLGCTL, 0, 0);
            return TRUE;
        }
        return FALSE;
    }

    bool ask() {
        struct Template {
            DLGTEMPLATE header;
            WORD menu, cls, title;
        };
        alignas(DWORD) const Template dialog{
            {WS_CAPTION | WS_SYSMENU | WS_POPUP | DS_MODALFRAME | DS_CENTER, 0,
             0, 0, 0, 316, 135},
            0,
            0,
            0};
        return DialogBoxIndirectParamW(GetModuleHandleW(nullptr),
                                       &dialog.header, nullptr, procedure,
                                       reinterpret_cast<LPARAM>(this)) == IDYES;
    }
};

#else
int start_installed(Session& session, const fs::path& package) {
    std::string error;
    const auto run = [&](const fs::path& file) {
        auto child = start_child(file,
                                 {L"--fixture-root", session.root.native(),
                                  L"--fixture-trial-seconds", L"10"},
                                 true, error);
        if (!child)
            return false;
        close_child(*child);
        return true;
    };
    return reopen_installation(session.config(), run, error, package,
                               [] { return true; })
               ? kExitOk
               : kExitRefused;
}
#endif

void other_installation(Session& session, const fs::path& package,
                        const fs::path& path,
                        const RegistrationPlaces& places) {
    auto other = session.config();
    other.root = path;
    if (!duplicate_cleanup_safe(other, session.root, package))
        return;
#if !defined(TDUR_LAUNCHER_FIXTURE)
    const auto lang = system_language();
    OtherCopy page;
    page.question =
        widen(translated(lang, "Another Project Oʻahu installation")) + L"\n" +
        path.wstring() + L"\n" + std::to_wstring(tree_bytes(path) / 1048576) +
        L" MiB\n\n" +
        widen(translated(lang, "Remove this installation and its game copy? "
                               "Progress stays in joueur."));
    page.keep = widen(translated(lang, "Keep"));
    page.clean = widen(translated(lang, "Clean up"));
    if (!page.ask())
        return;
#else
    if (GetEnvironmentVariableW(L"TDUR_LAUNCHER_FIXTURE_CLEAN", nullptr, 0) ==
        0)
        return;
#endif
    std::string error;
    const auto lock = RootMutex::acquire(path, 3000, error);
    if (!lock || !duplicate_cleanup_safe(other, session.root, package)) {
        session.log.line("duplicate retained: changed or busy " +
                         narrow(path.wstring()) + " " + error);
        return;
    }
    UninstallRequest request;
    request.root = path;
    request.places = places;
    request.log = &session.log;
    request.hidden_console = true;
    const auto result = uninstall_installation(request);
#if !defined(TDUR_LAUNCHER_FIXTURE)
    if (!result.ok) {
        const auto text =
            uninstall_result_text(result, narrow(path.wstring()), lang);
        show_local_message(lang == Language::french ? text.fr : text.en);
    }
#else
    if (!result.ok)
        write_standard_error(result.detail);
#endif
}

// First installation from the unpacked package this launcher runs from. The
// root is chosen under the player mode's rules and created private; the
// release is installed there with its bootstrap, which then starts the
// installed launcher. An installation already there is simply started: it
// updates itself.
int command_first_install(Session& session, const Arguments& args) {
    std::string error;
    LaunchReads sharing(&session.log);
    std::optional<fs::path> priority_root;
#if defined(TDUR_LAUNCHER_FIXTURE)
    const auto exe = executable_path();
    const auto* key = args.value(L"--fixture-registry-key");
    const auto* shell = args.value(L"--fixture-shortcut-dir");
    if (!exe || !key || !shell || !session.root.is_absolute())
        return kExitUsage;
    const auto package = exe->parent_path();
    auto places = test_registration_places(*key, fs::path(*shell), error);
    if (!places)
        return kExitUsage;
    std::string places_error;
    fs::path documents;
    std::optional<fs::path> game;
    std::vector<RootCandidate> candidates{root_facts(session.root)};
#else
    (void)args;
    const auto exe = executable_path();
    if (!exe) {
        show_message(kDamaged);
        return kExitLocal;
    }
    const fs::path package = exe->parent_path();
    const auto documents = documents_folder();
    std::string places_error;
    auto places = user_registration_places(places_error);
    auto game = registered_game_folder();
    if (game &&
        (!game->is_absolute() || game->root_name().native().size() != 2 ||
         GetDriveTypeW(game->root_path().c_str()) != DRIVE_FIXED))
        game.reset();
    auto candidates = install_root_candidates(game);
#endif
    if (places) {
        session.bind_registration(*places);
        if (const auto entry = read_uninstall_entry(*places)) {
            const auto prior = root_facts(entry->install_location);
            // A folder that still holds the player's games stays proposed,
            // however damaged its program is.
            if ((!stale_registration(*places,
                                     prior.path / widen(kBootstrapFileName)) ||
                 is_plain_directory(prior.path / L"joueur")) &&
                check_install_root(prior, {}, documents, 0) ==
                    RootRefusal::none &&
                is_plain_directory(prior.path / L"etat")) {
                priority_root = prior.path;
                candidates.insert(candidates.begin(), prior);
            }
        }
    }
    std::erase_if(candidates, [&](const auto& candidate) {
        return folders_overlap(candidate.path, package) ||
               check_install_root(candidate, game.value_or(fs::path{}),
                                  documents, 0) != RootRefusal::none;
    });
    if (priority_root && !candidates.empty() &&
        candidates.front().path == *priority_root) {
        auto inspect = session.config();
        inspect.root = *priority_root;
        if (!installed_release(inspect) && !interrupted_setup(inspect.root)) {
            session.root = *priority_root;
            session.log = Logger(log_folder(session.root), "lanceur", kFixture);
            session.log.line("registered root needs verification: " +
                             narrow(priority_root->wstring()));
            return start_installed(session, package);
        }
    }
    std::vector<fs::path> complete;
    for (const auto& candidate : candidates) {
        if (folders_overlap(candidate.path, package) ||
            std::ranges::any_of(complete, [&](const auto& seen) {
                return folders_overlap(seen, candidate.path);
            }))
            continue;
        auto inspect = session.config();
        inspect.root = candidate.path;
        if (installed_release(inspect))
            complete.push_back(candidate.path);
    }
    if (!complete.empty()) {
        session.root = complete.front();
        session.log = Logger(log_folder(session.root), "lanceur", kFixture);
        for (const auto& candidate : candidates)
            if (!folders_overlap(session.root, candidate.path) &&
                is_plain_file(state_file(candidate.path)))
                session.log.line("other root found: " +
                                 narrow(candidate.path.wstring()));
        if (places)
            for (std::size_t n = 1; n < complete.size(); ++n)
                other_installation(session, package, complete[n], *places);
        return start_installed(session, package);
    }
    // A damaged installation gets a chance to recover before a new one is made.
    // A root held by the preview's own installer is never adopted.
    if (const auto existing = existing_installation(candidates)) {
        if (existing->preview) {
#if !defined(TDUR_LAUNCHER_FIXTURE)
            const std::string where = narrow(existing->root.wstring());
            show_local_message(local_format(
                system_language(),
                "Uninstall the preview in {} before installing Project Oʻahu.",
                where));
#endif
            return kExitRefused;
        }
        // A registration records a location, not authority to execute a file.
        session.root = existing->root;
        session.log = Logger(log_folder(session.root), "lanceur", kFixture);
        return start_installed(session, package);
    }
    const auto original = game.value_or(fs::path{});
    std::erase_if(candidates, [&](const auto& candidate) {
        return check_new_root(candidate, original, documents, 0) !=
               RootRefusal::none;
    });
    const auto choice = choose_install_root(candidates, original, documents,
                                            disc::bytes + (1ULL << 30));
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (!choice.root)
        return kExitRefused;
    session.root = *choice.root;
#elif defined(TDUR_LAUNCHER_TRIALS)
    if (!choice.root)
        return kExitRefused;
    session.root = *choice.root;
    game = find_game_folder({}).folder;
#else
    const auto selected = first_install_page(
        choice.root.value_or(candidates.empty() ? fs::path{}
                                                : candidates.front().path),
        documents);
    if (!selected)
        return kExitOk;
    session.root = selected->launcher;
    game.reset();
    if (!selected->source.empty()) {
        if (!holds_audited_game(selected->source)) {
            show_message("Vérifiez votre dossier du jeu.",
                         "Check the game folder.");
            return kExitRefused;
        }
        game = selected->source;
    }
#endif
    // Recheck after extraction. Never adopt an existing empty directory.
    if (check_new_root(root_facts(session.root), game.value_or(original),
                       documents,
                       disc::bytes + (1ULL << 30)) != RootRefusal::none ||
        folders_overlap(session.root, original) ||
        folders_overlap(session.root, package) ||
        (!kept_progress_only(session.root) &&
         !interrupted_setup(session.root) &&
         !create_private_directory(session.root, error)) ||
        !ensure_private_root(session.root, error)) {
#if !defined(TDUR_LAUNCHER_FIXTURE)
        show_local_message(local_format(system_language(),
                                        "Project Oʻahu cannot use {}. {}",
                                        narrow(session.root.wstring()), error));
#endif
        return kExitRefused;
    }
    session.log = Logger(log_folder(session.root), "lanceur", kFixture);
    const auto started_at = GetTickCount64();
    const auto installed = install_from_folder(session.config(), package);
    report_stage(&session.log, "install", installed.ok, started_at);
    if (!installed.ok && installed.detail != "already installed") {
        session.log.line("first installation refused: " + installed.detail);
#if !defined(TDUR_LAUNCHER_FIXTURE)
        // What the package itself fails says to extract it again; anything
        // else (disk, lock) is named as it is.
        const bool package_fault =
            installed.detail.find("envelope") != std::string::npos ||
            installed.detail.find("signature") != std::string::npos ||
            installed.detail.find("SHA-256") != std::string::npos ||
            installed.detail.find("size") != std::string::npos ||
            installed.detail.find("missing") != std::string::npos;
        if (package_fault ||
            !antivirus_notice(system_language(), installed.detail).empty())
            report_dialog(widen(kInstallFailed.in(system_language())),
                          system_language(), "package: " + installed.detail,
                          session.root);
        else
            show_local_message(local_format(
                system_language(), "Could not install Project Oʻahu in {}. {}",
                narrow(session.root.wstring()), installed.detail));
#endif
        return kExitRefused;
    }
    session.log.line(installed.ok ? "first installation from " +
                                        narrow(package.wstring())
                                  : std::string("already installed"));
    // The game folder found, kept for the window and the player mode.
    if (installed.ok && game) {
        std::string kept_error;
        if (!keep_game_folder(session.root, *game, true, kept_error))
            session.log.line("game folder not kept: " + kept_error);
    }
    // Shortcuts and the Windows entry, on a new installation only: what
    // fails is named, and the installation stays.
    InstallState state;
    if (installed.ok && places && load_state(session.root, state, error)) {
        const auto registered = register_installation(*places, session.root,
                                                      to_string(state.current));
        if (!registered.detail.empty())
            session.log.line("registration: " + registered.detail);
#if !defined(TDUR_LAUNCHER_FIXTURE)
        if (!registered.desktop && !registered.programs) {
            const std::string bootstrap =
                narrow((session.root / widen(kBootstrapFileName)).wstring());
            show_local_message(local_format(
                system_language(),
                "Project Oʻahu is installed without a shortcut. Start {}.",
                bootstrap));
        }
#endif
    } else if (installed.ok) {
        session.log.line("registration skipped: " +
                         (places ? error : places_error));
    }
#if !defined(TDUR_LAUNCHER_TRIALS) && !defined(TDUR_LAUNCHER_FIXTURE)
    if (installed.ok && game) {
        OptionValues options;
        for (const auto& language : disc::languages) {
            if (language.id == selected->language &&
                options.set("gameplay.language", language.code)) {
                if (!write_file_atomically(session.root / L"etat" /
                                               L"options.json",
                                           options.write(), error))
                    session.log.line("language not kept: " + error);
                break;
            }
        }
        if (!load_state(session.root, state, error) ||
            !verify_version_folder(session.config(), state.current,
                                   state.current_sequence)
                 .ok ||
            prepare_game(session.root,
                         version_folder(session.root, state.current), false,
                         nullptr, game)
                    .result != "ok")
            show_message("Lanceur installé. Vérifiez le dossier du jeu et "
                         "relancez la préparation.",
                         "Launcher installed. Check the game folder and retry "
                         "preparation.");
    }
#endif
    return start_installed(session, package);
}

int command_started(const Arguments& arguments, Session& session) {
    SelfCheck checked;
    std::string error;
    LaunchReads reads(&session.log);
    const auto started_at = GetTickCount64();
    const bool passed = self_check(session, checked, error);
    report_stage(&session.log, "verify", passed, started_at);
    if (!passed) {
        session.log.line("self-check: " + error);
#if !defined(TDUR_LAUNCHER_FIXTURE)
        // On trial, the bootstrap comes back to the previous version; a
        // confirmed version has no one else to tell the player.
        if (arguments.value(L"--health-file") == nullptr)
            report_dialog(widen(kDamaged.in(system_language())),
                          system_language(), "self-check: " + error,
                          session.root);
#endif
        return kExitSelfCheck;
    }
    session.log.line("started " + to_string(checked.version));
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (const auto* health = arguments.value(L"--health-file")) {
        JsonObject content;
        content.text("version", to_string(checked.version));
        content.number("pid", GetCurrentProcessId());
        if (!write_file_atomically(fs::path(*health), content.str(), error)) {
            session.log.line("health not written: " + error);
            return kExitSelfCheck;
        }
    }
    return kExitOk;
#else
    if (!arguments.value(L"--health-file") &&
        !refresh_starter(session.config(), checked.version, error))
        session.log.line("shortcut refresh: " + error);
    return open_window(arguments, session, checked);
#endif
}

#if !defined(TDUR_LAUNCHER_FIXTURE)
constexpr Text kUninstallNotStarted{
    "La désinstallation n'a pas pu commencer : relancez-la depuis les "
    "Applications de Windows.",
    "The uninstallation could not start: start it again from the Apps of "
    "Windows."};
#endif

// Uninstallation. Stage one asks (the uninstall page of the release build;
// at once in a test variant) and hands the removal over to a copy of the
// launcher outside the root; stage two waits for stage one to end, then
// removes. A test variant takes its places from the command line or, when
// the bootstrap starts it, from the environment, and never touches the
// user's own shortcuts or entry.
int command_uninstall(const Arguments& arguments) {
    std::string error;
#if defined(TDUR_LAUNCHER_FIXTURE)
    const auto setting =
        [&](std::wstring_view option,
            const wchar_t* variable) -> std::optional<std::wstring> {
        if (const auto* value = arguments.value(option))
            return *value;
        wchar_t buffer[1024]{};
        const DWORD length = GetEnvironmentVariableW(variable, buffer, 1024);
        if (length > 0 && length < 1024)
            return std::wstring(buffer, length);
        return std::nullopt;
    };
    const auto key = setting(L"--fixture-registry-key",
                             L"TDUR_LAUNCHER_FIXTURE_REGISTRY_KEY");
    const auto shortcuts = setting(L"--fixture-shortcut-dir",
                                   L"TDUR_LAUNCHER_FIXTURE_SHORTCUT_DIR");
    const auto report = setting(L"--uninstall-report",
                                L"TDUR_LAUNCHER_FIXTURE_UNINSTALL_REPORT");
    if (!key || !shortcuts)
        return usage("the test variant needs --fixture-registry-key and "
                     "--fixture-shortcut-dir");
    const auto places =
        test_registration_places(*key, fs::path(*shortcuts), error);
    if (!places)
        return usage(error);
#endif
    if (arguments.has(L"--uninstall-stage2")) {
        const auto* root = arguments.value(L"--root");
        const auto* parent = arguments.value(L"--parent-handle");
        if (root == nullptr || parent == nullptr)
            return usage("stage two needs --root and --parent-handle");
        // Stage one has ended: the programs of the root are free.
        if (!wait_for_parent(*parent, 60000)) {
#if !defined(TDUR_LAUNCHER_FIXTURE)
            show_message(kUninstallNotStarted);
#endif
            return usage("stage one did not end");
        }
        // The trace of the removal stays beside this copy, outside the root.
        const auto self = executable_path();
        const Logger trace(self ? self->parent_path() : fs::path(),
                           "ProjetOahu-desinstallation", kFixture);
        UninstallRequest request;
        request.root = fs::path(*root);
        request.purge_progress = arguments.has(L"--purge-progress");
        request.log = &trace;
#if defined(TDUR_LAUNCHER_FIXTURE)
        request.places = *places;
        request.hidden_console = true;
        request.player_timeout_ms = 60000;
        const auto outcome = uninstall_installation(request);
        JsonObject result;
        result.text("command", "uninstall-stage2");
        result.text("status", outcome.ok ? "uninstalled" : "stopped");
        result.text("stage", outcome.stage);
        result.text("code", outcome.code);
        result.text("detail", outcome.detail);
        result.boolean("progress_kept", outcome.progress_kept);
        result.boolean("root_removed", outcome.root_removed);
        if (report &&
            !write_file_atomically(fs::path(*report), result.str(), error))
            return usage("uninstall report not written: " + error);
        return outcome.ok ? kExitOk : kExitRefused;
#else
        const auto places = user_registration_places(error);
        if (!places) {
            show_message(kUninstallNotStarted);
            return usage(error);
        }
        request.places = *places;
        request.shader_programs = tdur::render::d3d9sm2::player_cache_root();
        WindowContext context;
        context.root = request.root;
        context.uninstall = UninstallPhase::running;
        context.removal = std::move(request);
        return run_window(std::move(context));
#endif
    }
    // Stage one, from the installation it removes.
    fs::path root;
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (const auto* configured = arguments.value(L"--fixture-root"))
        root = fs::path(*configured);
#endif
    if (root.empty()) {
        const auto place = own_place(error);
        if (!place) {
#if !defined(TDUR_LAUNCHER_FIXTURE)
            show_message(kNotInstalled);
#endif
            return usage(error);
        }
        root = place->root;
    }
#if defined(TDUR_LAUNCHER_FIXTURE)
    std::vector<std::wstring> extra{L"--fixture-registry-key", *key,
                                    L"--fixture-shortcut-dir", *shortcuts};
    if (report) {
        extra.emplace_back(L"--uninstall-report");
        extra.push_back(*report);
    }
    JsonObject result;
    result.text("command", "uninstall");
    const bool handed = hand_over_uninstall(
        root, arguments.has(L"--purge-progress"), extra, true, error);
    result.text("status", handed ? "handed-over" : "refused");
    result.text("detail", error);
    return finish(arguments, result, handed ? kExitOk : kExitRefused);
#else
    WindowContext context;
    context.root = root;
    context.uninstall = UninstallPhase::confirm;
    return run_window(std::move(context));
#endif
}

#if defined(TDUR_LAUNCHER_FIXTURE)
std::string joined(const std::vector<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
        if (!text.empty())
            text += ',';
        text += name;
    }
    return text;
}

int state_error(const Arguments& arguments, JsonObject& result,
                const std::string& error) {
    result.text("status", "local-error");
    result.text("detail", error);
    return finish(arguments, result, kExitLocal);
}

// The check of the player and the start of a session, through the same
// functions as the window, with the stand-in player of the tests only: a
// test variant never starts a real player mode.
constexpr unsigned kFixtureCheckMilliseconds = 5000;

bool stand_in_player(const fs::path& folder, std::string& error) {
    std::string bytes;
    if (!read_small_file(folder / widen(kPlayerFileName), 64u << 20, bytes,
                         error))
        return false;
    if (bytes.find("TDUR-FAKE-PLAYER") == std::string::npos) {
        error = "not the stand-in player of the tests";
        return false;
    }
    return true;
}

int command_player_check(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "player-check");
    InstallState state;
    std::string error;
    if (!load_state(session.root, state, error))
        return state_error(arguments, result, error);
    const auto folder = version_folder(session.root, state.current);
    if (!stand_in_player(folder, error))
        return state_error(arguments, result, error);
    const auto checked =
        check_player(session.root, folder, true, kFixtureCheckMilliseconds);
    result.text("status", checked.can_play ? "playable" : "unavailable");
    result.text("capabilities", joined(checked.capabilities));
    result.text("detail", checked.reason);
    result.text("code", checked.code);
    result.text("message", checked.message);
    if (const auto last = last_session(session.root))
        result.text("last_session", last->result + "/" + last->code);
    return finish(arguments, result, checked.can_play ? kExitOk : kExitRefused);
}

int command_prepare_game(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "prepare-game");
    InstallState state;
    std::string error;
    if (!load_state(session.root, state, error))
        return state_error(arguments, result, error);
    const auto folder = version_folder(session.root, state.current);
    if (!stand_in_player(folder, error))
        return state_error(arguments, result, error);
    // The game folder the launcher knows, given to the player.
    const auto game = find_game_folder(session.root).folder;
    const auto report = prepare_game(session.root, folder, true, nullptr, game);
    result.text("status", report.result);
    result.text("code", report.code);
    return finish(arguments, result,
                  report.result == "ok" ? kExitOk : kExitRefused);
}

int command_play(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "play");
    InstallState state;
    std::string error;
    if (!load_state(session.root, state, error))
        return state_error(arguments, result, error);
    const auto folder = version_folder(session.root, state.current);
    if (!stand_in_player(folder, error))
        return state_error(arguments, result, error);
    const auto checked =
        check_player(session.root, folder, true, kFixtureCheckMilliseconds);
    if (!checked.can_play) {
        result.text("status", "unavailable");
        result.text("detail", checked.reason);
        return finish(arguments, result, kExitRefused);
    }
    Capabilities capabilities;
    capabilities.names = checked.capabilities;
    // The last session's options first: the changes count from them. The
    // player answered its check: a session still running keeps them.
    if (settle_launched_options(session.root, Target::retail_166a, true,
                                error) == LaunchSettled::waiting) {
        result.text("status", "unavailable");
        result.text("detail", "session-still-running");
        return finish(arguments, result, kExitRefused);
    }
    const auto values = read_option_values(session.root);
    const auto options = write_play_options(session.root, Target::retail_166a,
                                            values, capabilities, error);
    if (!options)
        return state_error(arguments, result, error);
    LaunchReads sharing(&session.log);
    const auto ready = verify_version_folder(session.config(), state.current,
                                             state.current_sequence);
    if (!ready.ok)
        return state_error(arguments, result, "folder: " + ready.detail);
    auto started = start_play(session.root, folder, *options, true);
    if (!started.process)
        return state_error(arguments, result, started.error);
    const auto retained =
        retained_options(Target::retail_166a, values, capabilities);
    if (!hold_launched_options(session.root, Target::retail_166a, *options,
                               retained, started.report, error))
        result.text("launched_options", error);
    const auto process = static_cast<HANDLE>(started.process->process);
    DWORD exit_code = 1;
    if (WaitForSingleObject(process, 120000) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process, &exit_code);
    } else {
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 5000);
    }
    close_child(*started.process);
    result.number("player_exit", exit_code);
    const auto report = finish_session(started.report);
    result.text("status", report.result);
    result.text("code", report.code);
    result.text("session", report.session);
    // The player's process ended (or was stopped): its report is final.
    std::string settle_error;
    const auto settled = settle_launched_options(
        session.root, Target::retail_166a, true, settle_error);
    result.text("last_launch", settled == LaunchSettled::recorded  ? "recorded"
                               : settled == LaunchSettled::dropped ? "dropped"
                               : settled == LaunchSettled::failed  ? "failed"
                               : settled == LaunchSettled::waiting
                                   ? "waiting"
                                   : "unchanged");
    return finish(arguments, result,
                  report.result == "ok" ? kExitOk : kExitRefused);
}

int command_install(const Arguments& arguments, Session& session) {
    JsonObject result;
    result.text("command", "install-from");
    const auto installed = install_from_folder(
        session.config(), fs::path(*arguments.value(L"--install-from")));
    result.text("status", installed.ok ? "installed" : "refused");
    result.text("detail", installed.detail);
    // Shortcuts and entry as the first installation makes them, in the
    // places of the test.
    const auto* key = arguments.value(L"--fixture-registry-key");
    const auto* shortcuts = arguments.value(L"--fixture-shortcut-dir");
    if (installed.ok && key != nullptr && shortcuts != nullptr) {
        std::string error;
        InstallState state;
        auto places =
            test_registration_places(*key, fs::path(*shortcuts), error);
        if (places)
            session.bind_registration(*places);
        if (!places || !load_state(session.root, state, error)) {
            result.text("registration", error);
            return finish(arguments, result, kExitLocal);
        }
        const auto registered = register_installation(*places, session.root,
                                                      to_string(state.current));
        result.boolean("entry", registered.entry);
        result.boolean("desktop", registered.desktop);
        result.boolean("programs", registered.programs);
        result.text("registration", registered.detail);
    }
    return finish(arguments, result, installed.ok ? kExitOk : kExitRefused);
}
#endif

int run(const std::vector<std::wstring>& args) {
    const std::set<std::wstring> flags = {
        L"--check-update",
        L"--apply-update",
        L"--started-by-bootstrap",
        L"--uninstall",    L"--uninstall-stage2", L"--purge-progress",
#if defined(TDUR_LAUNCHER_FIXTURE)
        L"--fixture-fast", L"--player-check", L"--play",
        L"--prepare-game",
#endif
        L"--first-install",
    };
    const std::set<std::wstring> values = {
        L"--verify-envelope",
        L"--out",
        L"--health-file",
        L"--rolled-back-from",
        L"--root",
        L"--parent-handle",
#if defined(TDUR_LAUNCHER_FIXTURE)
        L"--fixture-root",
        L"--fixture-base-url",
        L"--fixture-channel",
        L"--fixture-public-key",
        L"--install-from",
        L"--fixture-cancel-at",
        L"--fixture-cancel-after-ms",
        L"--fixture-progress-out",
        L"--fixture-registry-key",
        L"--fixture-shortcut-dir",
        L"--uninstall-report",
#endif
    };
    std::string error;
    const auto arguments = parse_arguments(args, flags, values, error);
    if (!arguments)
        return usage(error);
    int commands = 0;
    for (const auto* name :
         {L"--check-update", L"--apply-update", L"--started-by-bootstrap",
          L"--uninstall", L"--uninstall-stage2"})
        commands += arguments->has(name) ? 1 : 0;
    commands += arguments->value(L"--verify-envelope") ? 1 : 0;
#if defined(TDUR_LAUNCHER_FIXTURE)
    commands += arguments->value(L"--install-from") ? 1 : 0;
    commands += arguments->has(L"--player-check") ? 1 : 0;
    commands += arguments->has(L"--play") ? 1 : 0;
    commands += arguments->has(L"--prepare-game") ? 1 : 0;
    commands += arguments->has(L"--first-install") ? 1 : 0;
    if (commands != 1)
        return usage("exactly one command is required");
#else
    commands += arguments->has(L"--first-install") ? 1 : 0;
    // Without a command, the release build opens its window.
    if (commands > 1)
        return usage("one command at most");
    const bool window = commands == 0;
#endif
    // Uninstall stages run independently of the HTTP session.
    if (arguments->has(L"--uninstall") || arguments->has(L"--uninstall-stage2"))
        return command_uninstall(*arguments);
    Session session;
    // Release: every command but the envelope check works on the
    // installation the launcher runs from. Test variant: on the configured
    // root, except the self-check, which runs from its folder like the
    // release.
    RootSource root_source = RootSource::own_place;
    if (arguments->value(L"--verify-envelope"))
        root_source = RootSource::none;
#if defined(TDUR_LAUNCHER_FIXTURE)
    else if (!arguments->has(L"--started-by-bootstrap"))
        root_source = RootSource::configured;
#else
    // The first installation chooses its root itself.
    else if (arguments->has(L"--first-install"))
        root_source = RootSource::none;
#endif
    const auto begin = GetTickCount64();
    const std::string refused = prepare(*arguments, session, root_source);
    report_stage(&session.log, "open", refused.empty(), begin);
    if (!refused.empty()) {
#if !defined(TDUR_LAUNCHER_FIXTURE)
        if (window)
            show_message(refused.find("not inside an installation") !=
                                 std::string::npos
                             ? kNotInstalled
                             : kDamaged);
        else if (arguments->has(L"--first-install"))
            show_message(kDamaged);
#endif
        return usage(refused);
    }
    if (arguments->value(L"--verify-envelope"))
        return command_verify(*arguments, session);
    if (arguments->has(L"--first-install"))
        return command_first_install(session, *arguments);
    if (arguments->has(L"--check-update"))
        return command_check(*arguments, session);
    if (arguments->has(L"--apply-update"))
        return command_apply(*arguments, session);
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (arguments->value(L"--install-from"))
        return command_install(*arguments, session);
    if (arguments->has(L"--player-check"))
        return command_player_check(*arguments, session);
    if (arguments->has(L"--play"))
        return command_play(*arguments, session);
    if (arguments->has(L"--prepare-game"))
        return command_prepare_game(*arguments, session);
#endif
    return command_started(*arguments, session);
}

int guarded_run(const std::vector<std::wstring>& args) {
    // Libraries loaded at run time come from System32 only.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    try {
        return run(args);
    } catch (const std::exception& error) {
        write_standard_error(std::string("tdur_launcher: ") + error.what() +
                             "\n");
        return kExitLocal;
    }
}

} // namespace

#if defined(TDUR_LAUNCHER_FIXTURE)
int wmain(int, wchar_t**) { return guarded_run(arguments_of_process()); }
#else
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    return guarded_run(arguments_of_process());
}
#endif
