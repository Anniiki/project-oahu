// The playtester's report: what it holds, and above all what it
// never holds, on synthetic files in a folder of the test's own. With
// --show, it prints the report of this computer for a check by hand; with
// --log and a file, a real log as the launcher shows and shares it.

#include "../../src/launcher/launch_diagnostic.hpp"
#include "tdur/launcher/game_log.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/player.hpp"
#include "tdur/launcher/renderer_status.hpp"
#include "tdur/launcher/test_report.hpp"
#include "tdur/launcher/updater.hpp"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

using namespace tdur::launcher;
namespace fs = std::filesystem;

int checks = 0;
int failures = 0;

void expect(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", label);
    }
}

bool holds(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

constexpr std::string_view kSession =
    R"({"command":"play","result":"alarm","code":"startup-failed",)"
    R"("message":"C:\\Users\\Someone\\secret","details":{)"
    R"("session":"20261225-010203","root":"C:\\Users\\Someone\\ProjetOahu",)"
    R"("documents":"C:\\Users\\Someone\\Documents","end_reason":"crash",)"
    R"("exit_code":3221225477,"anomalies":["observer-log-unreadable",)"
    R"("C:\\Users\\Someone"]}})";

constexpr std::string_view kMeasure =
    "Project O'ahu performance report\r\nVersion: 0.1.1\r\n"
    "Renderer: Direct3D 12\r\nFrames per second: 141.2\r\n"
    "Added by hand: C:\\Users\\Someone\r\nBad\x01line\r\nGPU: 97%\r\n";

void test_parts() {
    constexpr auto renderer =
        R"({"command":"play","result":"ok","code":"played","details":{"renderer":"next-lost"}})";
    std::string error;
    const auto parsed_report = read_player_report(renderer, error);
    expect(parsed_report && parsed_report->renderer == "next-lost" &&
               holds(renderer_status("next-lost", true), "Automatique") &&
               holds(session_summary(renderer), "graphics card stopped") &&
               holds(session_summary(renderer), "Automatic") &&
               renderer_status("unknown", false).empty(),
           "same reason in both languages and the shared report");
    const auto cause = [](std::string detail) {
        return session_summary(
            R"({"command":"play","result":"ok","code":"played","details":{)" +
            detail + "}}");
    };
    constexpr auto early =
        R"("game_resumed":true,"play_ms":4210,"presented":false,"end_reason":"exit","exit_code":1)";
    expect(!holds(cause(std::string(early) + R"(,"close_requested":true)"),
                  "possible-original"),
           "D1 close requested");
    expect(!holds(cause(std::string(early) + R"(,"user_quit":true)"),
                  "possible-original"),
           "D1 user quit");
    TestReport success;
    success.version = "0.1.6";
    success.launcher = {"OAHU-AVM file=dinput8.dll condition=missing",
                        "stage start ok 35"};
    expect(holds(write_test_report(success), "Code: OAHU-OK"),
           "T7 successful start clears old failure");
    expect(holds(cause(early), "possible-original-startup") &&
               holds(cause(early), "4210 ms") &&
               holds(cause(early), "no frame"),
           "D1 early return without a frame");
    expect(
        !holds(
            cause(
                R"("game_resumed":true,"play_ms":4200,"end_reason":"exit","exit_code":1)"),
            "possible-original") &&
            !holds(
                cause(
                    R"("game_resumed":true,"play_ms":4200,"presented":true,"end_reason":"exit","exit_code":1)"),
                "possible-original") &&
            !holds(
                cause(
                    R"("game_resumed":true,"play_ms":60000,"presented":false,"end_reason":"exit","exit_code":1)"),
                "possible-original"),
        "D1 normal Quit, unknown frame and long session");
    expect(
        holds(cause(R"("exit_code":3221225794)"), "dll-initialization") &&
            holds(cause(R"("exit_code":3221225595)"), "invalid-image") &&
            holds(cause(R"("exit_code":3221225781)"), "missing-dependency") &&
            holds(
                session_summary(
                    R"({"command":"play","result":"refused","code":"dll-refused","details":{}})"),
                "library-refused"),
        "D2 loader failures");
    expect(
        holds(cause(R"("end_reason":"hang-stopped")"), "game-hung") &&
            holds(cause(R"("end_reason":"crash-dumped")"), "game-crashed") &&
            !holds(cause(R"("end_reason":"crash-recovered")"), "game-crashed"),
        "D3 game failure not masked by successful player report");
    expect(
        holds(cause(R"("first_frame_ms":27,"play_ms":2323,"presented":true)"),
              "first frame 27 ms"),
        "T3 first frame");
    expect(
        shareable_launcher_line("stage copy ok 12").empty() &&
            shareable_launcher_line("stage prepare ok 137 FakeOwner").empty() &&
            shareable_launcher_line("stage prepare ok 137") ==
                "stage prepare ok 137",
        "T3 typed stage");
    const auto session = session_summary(kSession);
    expect(session == "20261225-010203: alarm, startup-failed, end crash, "
                      "exit code 0xC0000005, observer-log-unreadable",
           "session: result, end, exit code and anomalies");
    expect(!holds(session, "Someone"), "session: no folder, no message");
    expect(session_summary("{}").empty() &&
               session_summary("not json").empty() &&
               session_summary(R"({"command":"check","result":"ok",)"
                               R"("code":"compatible"})")
                   .empty(),
           "session: only the report of a game");
    const auto measure = shareable_measure(kMeasure);
    expect(holds(measure, "Frames per second: 141.2\r\n") &&
               holds(measure, "GPU: 97%\r\n"),
           "measure: its figures");
    expect(!holds(measure, "Someone") && !holds(measure, "Bad"),
           "measure: neither folder nor control character");
    const auto sent = shareable_launcher_line(
        "2026-12-27T20:00:00Z presence: activity sent: {\"pid\":1}\n");
    expect(holds(sent, "presence: activity sent") && !holds(sent, "pid"),
           "launcher: the text sent to Discord is left out");
    const auto moved = shareable_launcher_line(
        "2026-12-27T20:00:00Z trial started, output D:\\Some One\\x y\r\n");
    expect(holds(moved, "output [folder]") && !holds(moved, "One") &&
               !holds(shareable_launcher_line("a C:/Some One/b"), "One"),
           "launcher: no folder, even with spaces");
    const auto refused = shareable_launcher_line(
        "2026-12-27T20:00:00Z presence: Discord refused: "
        "{\\\"data\\\":{\\\"code\\\":4000,\\\"message\\\":\\\"Some One\\\"}}");
    expect(refused ==
               "2026-12-27T20:00:00Z presence: Discord refused: code 4000",
           "launcher: Discord's refusal keeps its number only");
    expect(
        shareable_launcher_line("Discord closed the connection: \\\"x\\\"") ==
            "Discord closed the connection:",
        "launcher: an answer without a number");
    GameLogLine shown;
    shown.text = "d3d12-direct-window-placed reason=created";
    GameLogLine other;
    other.text = "d3d12-direct-cadence frames=600";
    expect(said_of_display(shown) && !said_of_display(other),
           "log: the lines of the window");
    expect(shareable_measure("Something else\r\nGPU: 97%\r\n").empty(),
           "measure: another file is refused");
}

constexpr std::string_view kLog =
    "project=x pid=1 tid=2 tick=1000 event=hooks-installed error=0 "
    "reason=none path=\r\n"
    "project=x pid=1 tid=2 tick=1500 event=file-write-observed error=0 "
    "count=1 reason=none path=C:\\Users\\Some One\\my file.txt\r\n"
    "project=x pid=1 tid=2 tick=2000 event=nt-name-form-refused error=5 "
    "reason=x path=\\??\\regmon\r\n"
    "project=x pid=1 tid=2 tick=3000 event=device-lost error=0 "
    "reason=C:\\Users\\Some One\\a b path=\r\n"
    "project=x pid=1 tid=2 tick=3661234 event=device-lost error=0 "
    "reason=D:/Games/Some One/c path=\r\n"
    "project=x pid=1 tid=2 tick=3661234 event=play-minute error=0 "
    "reason=fps=60.0 limit=gpu mode=17 world=1 car=TT_Cpe_QS path=\r\n"
    "project=x pid=1 tid=2 tick=3661234 event=wheel-drive-off error=0 "
    "reason=gate=0 path=\r\n"
    "not an event of the mod: Some One\r\n";

// Other programs of the player, the game's own words and its commands.
constexpr std::string_view kPrograms =
    "tick=1 event=gamepad-guide-foreground error=0 reason=delay_ms=300 "
    "game=0 image=Private Chat.exe class=My Window visible=1 cloaked=0 path=\n"
    "tick=2 event=foreground-cursor-released error=0 reason=count=2 "
    "image=Discord.exe class=Chrome_WidgetWin_1 path=\n"
    "tick=3 event=gamepad-guide-foreground error=0 reason=game=1 image=game "
    "class=tdu visible=1 path=\n"
    "tick=4 event=foreground-cursor-released error=0 reason=n=1 "
    "image=explorer.exe class=ForegroundStaging path=\n"
    "tick=5 event=file-open error=0 caller_image=main caller_rva=0x1 "
    "reason=none path=\n"
    "tick=6 event=fscmd error=0 reason=src=flash text=nameSomeone arg2=0 "
    "path=\n"
    "tick=7 event=fscmd error=0 reason=src=flash text=sndp:driveout arg2=0 "
    "path=\n"
    "tick=8 event=fscmd error=0 reason=src=flash text=nameSome One arg2=8 "
    "path=\n"
    "tick=9 event=fscmd error=0 reason=src=flash text=name Some One arg2=9 "
    "path=\n"
    "tick=10 event=fscmd error=0 reason=src=flash text=name Some One path=\n";

void test_log() {
    const auto log = parse_game_log(kLog);
    expect(log.lines.size() == 6 && log.problems == 2 &&
               log.length_ms == 3660234,
           "log: its events, its trouble and its length");
    std::string all;
    for (const auto& line : log.lines)
        all += game_log_text(line) + "\n";
    expect(all.starts_with("0:00:00.000  hooks-installed\n") &&
               holds(all, "0:00:00.500  file-write-observed count=1 [file]\n"),
           "log: time since the start, empty fields left out");
    expect(holds(all, "0:00:02.000  device-lost [file] (x2)"),
           "log: the same line again counted");
    expect(!holds(all, "Some") && !holds(all, "One") && !holds(all, "file.txt"),
           "log: no folder and no file name");
    // Names of the mod's own events: whole words count, not pieces of them.
    for (const auto& [name, problem] :
         {std::pair{"display-hooks-installed", false},
          {"gearbox-mode-change", false},
          {"unconfined-write-refused", false},
          {"d3d12-direct-device-removed", true},
          {"present-stall", true},
          {"language-default-applied", false},
          {"pad-layer-access-fault", true},
          {"menu-quit-exception", true},
          {"perf-panel-draw-failed", true}}) {
        const auto one = parse_game_log(std::format("tick=1 event={}\n", name));
        expect(one.lines.size() == 1 && one.lines[0].problem == problem, name);
    }
    // A write that failed keeps who refused it and why, never where.
    const auto write = parse_game_log(
        "tick=1 event=game-data-write-failed error=3221225506 sample=1 "
        "count_total=1 reason=by=windows area=program-data why=none "
        "access=0x40100080 disposition=5 options=0x00000060 exists=1 "
        "read_only=1 hidden=0 system=0 path=\n");
    expect(write.lines.size() == 1 && write.lines[0].problem &&
               holds(write.lines[0].text, "by=windows area=program-data") &&
               holds(write.lines[0].text, "exists=1 read_only=1") &&
               !holds(write.lines[0].text, "[file]"),
           "log: a write that failed says why");
    std::string programs;
    for (const auto& line : parse_game_log(kPrograms).lines)
        programs += line.text + "\n";
    expect(!holds(programs, "Private") && !holds(programs, "Chat") &&
               !holds(programs, "My Window") && !holds(programs, "Discord") &&
               !holds(programs, "Chrome") && !holds(programs, "Some") &&
               !holds(programs, "One"),
           "log: neither another program nor a name in a command");
    expect(holds(programs, "delay_ms=300 game=0 [other program]\n") &&
               holds(programs, "image=game class=tdu visible=1\n") &&
               holds(programs, "image=explorer.exe class=ForegroundStaging") &&
               holds(programs, "caller_image=main caller_rva=0x1") &&
               holds(programs, "text=name... arg2=0\n") &&
               holds(programs, "text=name... arg2=8\n") &&
               holds(programs, "text=name... arg2=9\n") &&
               holds(programs, "text=sndp:driveout arg2=0\n"),
           "log: the game, Windows and the sounds stay");
    std::string much;
    for (std::size_t i = 0; i < kGameLogLines + 50; ++i)
        much += std::format("tick={} event={} reason={} path=\n", i,
                            i == 20000   ? "device-lost"
                            : i == 12030 ? "device-lost"
                                         : "e",
                            i);
    const auto cut = parse_game_log(much);
    expect(cut.lines.size() == kGameLogLines + 2 && cut.left_out == 49 &&
               cut.lines[kGameLogLines / 5].text == "[49 lines left out]" &&
               cut.lines[kGameLogLines / 5 + 1].text ==
                   "device-lost reason=12030" &&
               cut.problems == 2 && cut.lines.front().text == "e reason=0" &&
               cut.lines.back().text ==
                   std::format("e reason={}", kGameLogLines + 49),
           "log: past the limit, the middle goes, its trouble stays");
    TestReport report;
    PlayedSession game;
    game.name = "20261225T021005Z";
    game.start_ms = session_start_ms(game.name);
    game.end = game_end("crash-dumped");
    game.reason = "crash-dumped";
    expect(game.start_ms == 1798164605000ull &&
               session_start_ms("20261325T021005Z") == 0 &&
               session_start_ms("other") == 0,
           "session: its start from its name");
    expect(game_title(game, 60, true) ==
                   "25/12/2026, 03:10 : le jeu a planté" &&
               game_title(game, -180, false) ==
                   "2026-12-24, 23:10: the game crashed",
           "session: local time and end");
    expect(game_end("exit") == GameEnd::normal &&
               game_end("closed-during-hang") == GameEnd::froze &&
               game_end("startup-failed") == GameEnd::not_started &&
               game_end("deadline") == GameEnd::unexpected &&
               game_end("launcher-failure") == GameEnd::unexpected &&
               game_end("") == GameEnd::interrupted,
           "session: how it ended");
    GameLog large;
    for (int i = 0; i < 30000; ++i)
        large.lines.push_back({0, std::string(300, 'a'), false, 1});
    add_game(report, game, large);
    const auto text = write_test_report(report);
    expect(text.size() < kReportedLogBytes + 4096 &&
               holds(text, " lines left out]") && holds(text, "crash-dumped"),
           "report: a large log loses its middle");
}

void test_file() {
    std::error_code code;
    const auto root =
        fs::temp_directory_path() /
        widen(std::format("tdur-test-report-{}-{}", GetCurrentProcessId(),
                          GetTickCount64()));
    fs::create_directories(root / L"joueur" / L"rapports", code);
    std::string error;
    OptionValues values;
    const auto empty =
        write_test_report(gather_test_report(root, "0.1.2", values, false));
    expect(holds(empty, "Last sessions ==\r\nnone") &&
               holds(empty, "(Shift+F9 in the game) ==\r\nnone"),
           "file: a root without any game");

    expect(empty.starts_with("Problem: ") && holds(empty, "Code: OAHU-OK") &&
               holds(empty, "Action: "),
           "T7 summary comes first");
    fs::create_directories(report_folder(root), code);
    for (int i = 0; i < 14; ++i) {
        expect(write_new_file(report_folder(root) /
                                  widen(std::format("play-{:02}.json", i)),
                              kSession, error) &&
                   write_new_file(root / L"joueur" / L"rapports" /
                                      widen(std::format(
                                          "performance-20261225-{:06}.txt", i)),
                                  kMeasure, error),
               "file: fixtures written");
    }
    fs::create_directories(log_folder(root), code);
    std::string said;
    for (const auto& [message, code_name] :
         {std::pair{"cannot start tdur_player.exe (error 225)",
                    "OAHU-AV225 file=tdur_player.exe"},
          std::pair{"cannot read dinput8.dll (error 226)",
                    "OAHU-AV226 file=dinput8.dll"},
          std::pair{"write tdur_dump_helper.exe.part (error 225)",
                    "OAHU-AV225 file=tdur_dump_helper.exe"},
          std::pair{"missing file in the package: dinput8.dll",
                    "OAHU-AVM file=dinput8.dll"},
          std::pair{"cannot open tdur_launcher.exe (error 2)",
                    "OAHU-AVM file=tdur_launcher.exe"},
          std::pair{"folder: missing file: dinput8.dll OAHU-AVR",
                    "OAHU-AVR file=dinput8.dll"},
          std::pair{"missing file: options.json", "OAHU-ERR file=options.json"},
          std::pair{"folder: missing file: dinput8.dll.old",
                    "OAHU-B2 file=unknown"},
          std::pair{"folder: occupied dinput8.dll (error 32)",
                    "OAHU-B3 file=dinput8.dll"}})
        expect(classified_failure(message).starts_with(code_name), code_name);
    TestReport past_report;
    past_report.version = "0.1.5";
    past_report.sessions.push_back("ok, OAHU-D1 stopped");
    past_report.launcher.push_back(shareable_launcher_line(
        R"(update not applied: cannot read C:\Users\FakeOwner\dinput8.dll.part (error 226))"));
    const auto latest = write_test_report(past_report);
    expect(holds(latest, "Code: OAHU-AV226") &&
               holds(latest, "file=dinput8.dll") && !holds(latest, "FakeOwner"),
           "update refusal over stale game exit");
    expect(
        holds(shareable_launcher_line("offline update skipped: missing file in "
                                      "the package: tdur_observe_launch.exe"),
              "OAHU-AVM file=tdur_observe_launch.exe"),
        "offline missing program");
    const auto probe =
        R"(2026-12-27T20:00:00Z reopen refused: folder: missing file: dinput8.dll in C:\Users\FakeOwner\SecretPlace)";
    auto private_line = shareable_launcher_line(probe);
    expect(holds(private_line, "OAHU-AVM") &&
               holds(private_line, "dinput8.dll") &&
               !holds(private_line, "FakeOwner") &&
               !holds(private_line, "SecretPlace") &&
               shareable_launcher_line("unknown FakeOwner ABCD3-FAKE4-CODE0")
                   .empty(),
           "T4 only known file names and codes leave the launcher");
    said += "2026-12-27T20:01:00Z reopen refused: unexpected file: FakeOwner "
            "ABCD3-FAKE4-CODE0\n";
    for (int i = 0; i < 200; ++i)
        said += std::format("2026-12-27T20:00:00Z presence: line {}\n", i);
    for (int i = 10; i < 60; ++i)
        said += std::format("2026-12-27T20:00:{}Z presence: Discord not found; "
                            "trying again later\n",
                            i);
    said += std::string(probe) +
            "\n2026-12-27T20:01:00Z unknown FakeOwner ABCD3-FAKE4-CODE0\n";
    expect(
        write_new_file(log_folder(root) / L"lanceur-20261227.log", said, error),
        "launcher: fixture written");
    auto env =
        write_test_report(gather_test_report(root, "0.1.2", values, false));
    expect(holds(env, "HDR: ") && holds(env, "Disk: ") &&
               holds(env, "Antivirus: ") && holds(env, "Account: ") &&
               holds(env, "Overlays: "),
           "T5 explicit unknowns");
    auto secret =
        write_test_report(gather_test_report(root, "0.1.2", values, false));
    expect(!holds(secret, "ABCD3-FAKE4-CODE0") && !holds(secret, "FakeOwner") &&
               !holds(secret, "SecretPlace"),
           "T privacy");
    const auto with_log = gather_test_report(root, "0.1.2", values, false);
    expect(with_log.launcher.size() == kReportedLauncher &&
               holds(with_log.launcher.back(), "OAHU-AVM") &&
               with_log.launcher[kReportedLauncher - 2] ==
                   "2026-12-27T20:00:10Z presence: Discord not found; trying "
                   "again later (x50)" &&
               holds(with_log.launcher[kReportedLauncher - 3], "line 199") &&
               holds(write_test_report(with_log), "== Launcher ==\r\n"),
           "launcher: the last lines of its log");
    values.set("controls.glyphs", "xbox360");
    const auto wheel = root / L"etat" / L"volant.txt";
    fs::create_directories(wheel.parent_path(), code);
    expect(write_new_file(wheel, "tdur-wheel 1\nSome One\n", error),
           "wheel: fixture written");
    const auto refused =
        write_test_report(gather_test_report(root, "0.1.2", values, false));
    expect(holds(refused, "== Steering wheel ==\r\nrefused by the launcher") &&
               !holds(refused, "Some One"),
           "wheel: an unknown text is never copied");
    fs::remove(wheel, code);
    expect(!holds(write_test_report(
                      gather_test_report(root, "0.1.2", values, false)),
                  "Steering wheel"),
           "wheel: nothing said without a setup");
    fs::create_directories(wheel, code);
    const auto unread =
        write_test_report(gather_test_report(root, "0.1.2", values, false));
    expect(holds(unread, "== Steering wheel ==\r\ncannot be read\r\n") &&
               !holds(unread, "\\"),
           "wheel: a file that cannot be read is said, without its folder");
    fs::remove(wheel, code);
    expect(write_new_file(wheel,
                          "tdur-wheel 1\ndevice 046d c24f 0\nforce 30\n"
                          "steer_left 0 axis 0 32768 0\n"
                          "steer_right 0 axis 0 32768 65535\n"
                          "throttle 0 axis 1 65535 0\n"
                          "brake 0 axis 5 65535 0\n",
                          error),
           "wheel: fixture written");
    const auto session = session_folder(root) / L"20261225T021005Z";
    const auto earlier = session_folder(root) / L"20261224T021005Z-interrompue";
    fs::create_directories(session, code);
    fs::create_directories(earlier, code);
    expect(write_new_file(session / L"bilan.json",
                          R"({"end_reason":"hang-stopped","exit_code":3,)"
                          R"("root":"C:\\Users\\Someone"})",
                          error) &&
               write_new_file(session / L"observer.log", kLog, error) &&
               write_new_file(session / L"tdur-1.dmp", "x", error),
           "sessions: fixtures written");
    const auto games = played_sessions(root, false);
    expect(games.size() == 2 && games[0].end == GameEnd::froze &&
               games[0].exit_code == 3 && games[0].crash_file &&
               games[1].end == GameEnd::interrupted && !games[1].crash_file,
           "sessions: listed, the last one first");
    // The next start found the files of the earlier game: same second.
    const auto found = session_folder(root) / L"20261225T031005Z-interrompue";
    const auto next = session_folder(root) / L"20261225T031005Z";
    const auto large = found / L"observer.log";
    fs::create_directories(found, code);
    fs::create_directories(next, code);
    const auto playing = played_sessions(root, true);
    const auto ended = played_sessions(root, false);
    expect(playing.size() == 3 && playing[0].recovered && ended.size() == 4 &&
               !ended[0].recovered && ended[1].recovered &&
               holds(game_title(ended[1], 0, false), "earlier game"),
           "sessions: the one being played and the one found by its start");
    expect(write_new_file(next / L"bilan.json",
                          R"({"end_reason":"exit","exit_code":1,)"
                          R"("crash_handler_armed":false})",
                          error) &&
               played_sessions(root, false)[0].end == GameEnd::not_started,
           "sessions: a game that never ran is said so");
    expect(write_new_file(large, "x", error), "sessions: large log written");
    fs::resize_file(large, kGameLogBytes + 1, code);
    expect(!code && !read_game_log(root, ended[1], error) &&
               error == kGameLogTooLarge,
           "sessions: a log past the limit is not said missing");
    fs::remove_all(found, code);
    fs::remove_all(next, code);
    expect(
        !read_game_log(root, games[1], error) &&
            !read_game_log(root, {"..\\x", 0, {}, {}, 0, false, false}, error),
        "sessions: no log, or not a session");
    // A cable that comes and goes, after two lines of trouble.
    const auto loose = session_folder(root) / L"20261225T041005Z";
    std::string flaps = "tick=1 event=device-lost reason=1 path=\n"
                        "tick=2 event=device-lost reason=2 path=\n"
                        "tick=2 event=play-minute reason=fps=60.0 path=\n";
    for (int i = 0; i < 17; ++i)
        flaps +=
            std::format("tick=2 event=d3d12-direct-long-frame n={} "
                        "total_us=400000 pipeline_us=350000 error=0 path=\n",
                        i);
    for (int i = 0; i < 18; ++i)
        flaps += std::format("tick=2 event=d3d12-direct-hitches images={} "
                             "n=1 total_us=90000 error=0 path=\n",
                             i);
    for (std::size_t i = 0; i < kReportedTrouble * 2; ++i)
        flaps += std::format("tick={} event=wheel-drive-{} reason=gate=0 "
                             "path=\n",
                             i + 3, i % 2 == 0 ? "off" : "on");
    fs::create_directories(loose, code);
    expect(write_new_file(loose / L"bilan.json", R"({"end_reason":"exit"})",
                          error) &&
               write_new_file(loose / L"observer.log", flaps, error),
           "trouble: fixture written");
    const auto flapped = gather_test_report(root, "0.1.2", values, false);
    expect(flapped.log.size() == kReportedTrouble + 3 + 32 &&
               holds(flapped.log.front(), "device-lost reason=1") &&
               holds(flapped.log.back(), "wheel-drive-on"),
           "trouble: never hidden by the wheel's lines");
    const auto listed = write_test_report(flapped);
    expect(holds(listed, "d3d12-direct-long-frame n=16 total_us=400000 "
                         "pipeline_us=350000") &&
               !holds(listed, "d3d12-direct-long-frame n=0 ") &&
               holds(listed, "d3d12-direct-hitches images=2 ") &&
               !holds(listed, "d3d12-direct-hitches images=1 "),
           "the latest 16 pauses have their own budget in the report");
    expect(flapped.earlier.size() == kReportedEarlier &&
               holds(flapped.earlier[0].game,
                     game_end_text(games[0].end, false)) &&
               !flapped.earlier[0].log.empty() &&
               flapped.earlier[1].log.size() == 1 &&
               holds(flapped.earlier[1].log[0], "left no log") &&
               holds(listed, "Earlier game") && !holds(listed, "Someone"),
           "earlier: the two games before the last one, bounded");
    fs::remove_all(loose, code);
    const auto report = gather_test_report(root, "0.1.2", values, false);
    expect(report.sessions.size() == kReportedSessions &&
               report.measures.size() == kReportedMeasures,
           "file: bounded sessions and measures");
    const auto file = save_test_report(root, report, error);
    std::string text;
    expect(!file.empty() && read_small_file(file, 1 << 20, text, error) &&
               text == write_test_report(report),
           "file: written as composed");
    expect(holds(text, "Version: 0.1.2") &&
               holds(text, "controls.glyphs: xbox360") &&
               holds(text, "display.frame_cap: default") &&
               holds(text, "Windows: Windows 1") && holds(text, "Processor: "),
           "file: version, options and computer");
    wchar_t name[256]{};
    DWORD size = static_cast<DWORD>(std::size(name));
    expect(holds(text, "device-lost [file] (x2)") &&
               holds(text, "play-minute reason=fps=60.0 limit=gpu mode=17") &&
               holds(text, "wheel-drive-off reason=gate=0") &&
               holds(text, "== Steering wheel ==\r\ntdur-wheel 1\r\n") &&
               holds(text, "device 046d c24f 0\r\n") &&
               !holds(text, "hooks-installed"),
           "file: the trouble and the minutes of the last game only");
    expect(!holds(text, "Someone") && !holds(text, "Some One") &&
               !holds(text, "\\") &&
               !holds(text, narrow(root.filename().wstring())),
           "file: no folder at all");
    expect(!GetComputerNameW(name, &size) || size < 6 ||
               !holds(text, narrow(name)),
           "file: not the computer's name");
    expect(remove_tree(root, error), "file: folder of the test removed");
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--show") {
        const auto text = write_test_report(gather_test_report(
            fs::path(L"Z:\\none"), "test", OptionValues{}, false));
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--log") {
        std::string text;
        std::string error;
        if (!read_small_file(fs::path(argv[2]), kGameLogBytes, text, error)) {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        const auto log = parse_game_log(text);
        for (const auto& line : log.lines)
            std::printf("%c %s\n", line.problem ? '!' : ' ',
                        game_log_text(line).c_str());
        return 0;
    }
    test_parts();
    test_log();
    test_file();
    std::printf("test report: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
