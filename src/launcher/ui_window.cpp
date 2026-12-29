#include "ui_window.hpp"
#include "launch_diagnostic.hpp"

#include "disc_page.hpp"
#include "ui_art.hpp"
#include "wheel_page.hpp"

#include "tdur/game/installation.hpp"
#include "tdur/launcher/command_line.hpp"
#include "tdur/launcher/game_folder.hpp"
#include "tdur/launcher/game_log.hpp"
#include "tdur/launcher/install_root.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/play_history.hpp"
#include "tdur/launcher/player.hpp"
#include "tdur/launcher/presence_session.hpp"
#include "tdur/launcher/renderer_status.hpp"
#include "tdur/launcher/system_preferences.hpp"
#include "tdur/launcher/test_report.hpp"

#include <windows.h>

#include <objbase.h>

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace tdur::launcher {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kClassName[] = L"ProjetOahuLauncher";
constexpr wchar_t kTitle[] = L"Project Oʻahu";
constexpr UINT kUpdateDownloading = WM_APP + 1;
constexpr UINT kUpdateDone = WM_APP + 2;
constexpr UINT kUpdateProgress = WM_APP + 3;
constexpr UINT kPlayVerified = WM_APP + 9;
constexpr UINT kPlayerChecked = WM_APP + 4;
constexpr UINT kPrepared = WM_APP + 5;
constexpr UINT kUninstalled = WM_APP + 6;
// The search of the game folder on the disks ended.
constexpr UINT kGameFolderSearched = WM_APP + 8;
constexpr UINT_PTR kRedrawTimer = 6;
constexpr UINT_PTR kPadTimer = 1;
constexpr UINT_PTR kHealthTimer = 2;
constexpr UINT_PTR kRestartTimer = 3;
constexpr UINT_PTR kSessionTimer = 4;
constexpr UINT_PTR kTrialWatchTimer = 5; // a trial under way

// Discord application ID from the build settings.
// An empty value disables presence and leaves the option greyed out.
#if !defined(TDUR_DISCORD_APPLICATION_ID)
#define TDUR_DISCORD_APPLICATION_ID ""
#endif
constexpr std::string_view kDiscordApplicationId = TDUR_DISCORD_APPLICATION_ID;
constexpr std::string_view kDiscordCapability = "launcher-discord";

// Unix time in milliseconds.
std::uint64_t unix_ms_now() {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const std::uint64_t ticks =
        (std::uint64_t{now.dwHighDateTime} << 32) | now.dwLowDateTime;
    return (ticks - 116444736000000000ull) / 10000;
}

constexpr float kRailWidth = 236.0f;
constexpr float kHelpWidth = 320.0f;
constexpr float kRowHeight = 58.0f;
constexpr float kRowGap = 6.0f;
constexpr float kPlayHeight = 84.0f;
constexpr float kHomeTop = 24.0f;
constexpr float kGap = 14.0f;
constexpr float kRound = 10.0f;
constexpr float kTop = 104.0f;
constexpr float kBottom = 56.0f; // room for the hints
constexpr float kSpinnerWidth = 250.0f;
constexpr int kDefaultWidth = 1280;
constexpr int kDefaultHeight = 760;

constexpr UINT32 kBackground = 0x02050C;
constexpr UINT32 kPanel = 0x0B1526;
constexpr UINT32 kFocusFill = 0x12294A;
constexpr UINT32 kEdge = 0x1F4576;
constexpr UINT32 kText = 0xEEF3F8;
constexpr UINT32 kDim = 0x97A8BB;
constexpr UINT32 kGreyed = 0x7E92AD; // 4.5:1 on every dark ground
constexpr UINT32 kAccent = 0x3B8CFF;
constexpr UINT32 kPlayFill = 0x2674E8;
constexpr UINT32 kGood = 0x3ECF8E;
constexpr UINT32 kDiscordBlue = 0x5865F2;

// Where the two links of the rail lead: the project's own pages, opened in
// the user's browser and only when asked.
constexpr const wchar_t* kCommunityPage = L"https://discord.gg/pd6Gwq7PqC";
constexpr const wchar_t* kSourcePage =
    L"https://github.com/Anniiki/project-oahu";

// Icons of the pages in "Segoe MDL2 Assets", the symbols of Windows 10 and
// 11, in the order of kPages.
constexpr std::string_view kPageIcons[] = {"\uE80F", "\uE7F4", "\uE804",
                                           "\uE7FC", "\uE7EC", "\uE8FD",
                                           "\uE713", "\uE789", "\uE946"};
static_assert(std::size(kPageIcons) == std::size(kPages));
constexpr std::size_t kFirstMorePage = 5; // My games and what follows

constexpr Text kWheelDevices{"Appareils trouvés", "Devices found"};
constexpr Text kWheelLive{"En direct", "Live"};
constexpr Text kWheelTry{
    "Essayez chaque commande. Au repos, le volant est au milieu et les pédales "
    "à zéro.",
    "Try each control. At rest, the wheel sits in the middle and the pedals at "
    "zero."};
constexpr Text kWheelNotSetUp{
    "Le réglage demande chaque commande l'une après l'autre. Il convient à "
    "tout volant, même sans embrayage ni levier.",
    "The setup asks for each control in turn. It suits any wheel, even "
    "without a clutch or a shifter."};
constexpr Text kWheelUnplugged{"Un appareil ne répond plus : rebranchez-le.",
                               "A device stopped responding: plug it back in."};
constexpr Text kWheelNotKept{"Le réglage n'a pas pu être enregistré.",
                             "The setup could not be saved."};
constexpr Text kWheelPedalHint{
    "Allez jusqu'au bout, revenez, puis ne bougez plus un instant : la suite "
    "s'affiche toute seule.",
    "Go all the way, come back, then hold still for a moment: the next step "
    "starts on its own."};
constexpr Text kWheelButtonHint{
    "La suite s'affiche toute seule. « Passer » laisse cette commande vide.",
    "The next step starts on its own. \"Skip\" leaves this control out."};
constexpr Text kWheelOptionalHint{
    "Allez jusqu'au bout, revenez, puis ne bougez plus un instant. « Passer » "
    "laisse cette commande vide.",
    "Go all the way, come back, then hold still for a moment. \"Skip\" leaves "
    "this control out."};
constexpr Text kGear{"Vitesse", "Gear"};
constexpr Text kNeutral{"Point mort", "Neutral"};

constexpr Text kRailGame{"JEU", "GAME"};
constexpr Text kRailMore{"PLUS", "MORE"};
constexpr Text kLastCar{"DERNIÈRE VOITURE", "LAST CAR"};
constexpr Text kReadyKicker{"TEST DRIVE UNLIMITED", "TEST DRIVE UNLIMITED"};
constexpr Text kReadyTitle{"Prêt à prendre la route", "Ready to hit the road"};
constexpr Text kPlayTime{"Temps de jeu", "Play time"};
constexpr Text kSevenDays{"ces 7 derniers jours", "in the last 7 days"};
constexpr Text kInTotal{"au total", "in total"};
constexpr Text kLastGame{"Dernière partie", "Last game"};
constexpr Text kNoGameYet{
    "Vos parties lancées d'ici apparaîtront à cet endroit. Elles restent sur "
    "cet ordinateur.",
    "Games started from here will show up in this place. They stay on this "
    "computer."};
constexpr Text kOriginalProgram{"Jeu d'origine", "Original game"};
constexpr Text kOurProgram{"Project Oʻahu 64 bits (essai)",
                           "Project Oʻahu 64-bit (trial)"};
constexpr Text kNewsTitle{"Nouveautés", "What's new"};
constexpr Text kCarLabel{"Voiture", "Car"};
constexpr Text kLengthLabel{"Durée", "Length"};
constexpr Text kWhenLabel{"Quand", "When"};
constexpr Text kStatusTitle{"État", "Status"};
constexpr Text kGameCopy{"Copie du jeu", "Game copy"};
constexpr Text kGameReady{"vérifiée", "checked"};
constexpr Text kGameNotReady{"à préparer", "to prepare"};
constexpr Text kGameRuns{"en cours de jeu", "running"};
constexpr Text kPadLabel{"Manette", "Controller"};
constexpr Text kPadThere{"branchée", "connected"};
constexpr Text kPadGone{"non détectée", "not detected"};
constexpr Text kSeenByFriends{"Vu sur Discord", "Seen on Discord"};
constexpr Text kStatusShown{"Vos amis voient votre voiture et votre activité.",
                            "Your friends see your car and what you do."};
constexpr Text kStatusHidden{"Rien n'est montré à vos amis.",
                             "Nothing is shown to your friends."};
constexpr Text kOn{"Activé", "On"};
constexpr Text kOff{"Désactivé", "Off"};
// First letters of the days, Sunday first.
constexpr std::string_view weekdays[][7] = {
    {"D", "L", "M", "M", "J", "V", "S"},
    {"S", "M", "T", "W", "T", "F", "S"},
    {"S", "M", "D", "M", "D", "F", "S"},
    {"D", "S", "T", "Q", "Q", "S", "S"},
    {"D", "L", "M", "X", "J", "V", "S"},
    {"D", "L", "M", "M", "G", "V", "S"},
    {"Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"}};

std::string relative_day(std::uint64_t start, std::uint64_t now, int offset,
                         Language language) {
    if (language == Language::french || language == Language::english)
        return day_text(start, now, offset, language == Language::french);
    const auto days = local_day(now, offset) - local_day(start, offset);
    if (days <= 1)
        return std::string(
            translated(language, days <= 0 ? "today" : "yesterday"));
    return local_format(language, "{} days ago", days);
}

constexpr Text kChecking{"Vérification de la copie du jeu.",
                         "Checking the game copy."};
constexpr Text kDirect2dUnavailable{
    "Direct2D n'est pas disponible : le lanceur ne peut pas afficher sa "
    "fenêtre.",
    "Direct2D is unavailable: the launcher cannot draw its window."};
constexpr Text kPlayerWithoutPlay{
    "Le mode joueur de cette version ne sait pas encore lancer le jeu depuis "
    "le lanceur.",
    "The player mode of this version cannot start the game from the launcher "
    "yet."};
constexpr Text kPlayerNotAnswering{
    "Le mode joueur ne répond pas ; il sera interrogé de nouveau à votre "
    "retour dans le lanceur.",
    "The player mode does not answer; it is asked again when you come back "
    "to the launcher."};
constexpr Text kPlayNotStarted{
    "Le mode joueur n'a pas démarré ; le détail est dans le journal du "
    "lanceur.",
    "The player mode did not start; details are in the launcher's log."};
constexpr Text kCopyToRedo{
    "La copie du jeu est à refaire : « Préparer le jeu » la refait, votre "
    "progression est gardée.",
    "The game copy must be made again: Prepare the game makes it again, your "
    "progress is kept."};
constexpr Text kPrepareCancelled{
    "Préparation annulée : « Préparer le jeu » la reprend.",
    "Preparation cancelled: Prepare the game starts it again."};
constexpr Text kProgressHelp{
    "Votre progression est le profil de Project Oʻahu, dans le dossier joueur "
    "de l'installation. Vos sauvegardes d'origine, dans Documents, ne sont "
    "jamais touchées.",
    "Your progress is the profile of Project Oʻahu, in the joueur folder of "
    "the installation. Your original saves, in Documents, are never "
    "touched."};
constexpr Text kTestReportHelp{
    "Un fichier texte pour les testeurs : votre matériel, vos réglages, la fin "
    "de vos dernières parties, la dernière minute par minute (images par "
    "seconde, voiture) et vos rapports Maj+F9. Il ne contient ni votre nom, ni "
    "vos dossiers, ni vos sauvegardes.\n\nRien n'est envoyé : "
    "lisez-le, puis déposez-le vous-même dans le salon playtest du Discord.",
    "A text file for testers: your hardware, your settings, how your last "
    "games ended, the last one minute by minute (frame rate, car) and your "
    "Shift+F9 reports. It holds neither your name, nor "
    "your folders, nor your saves.\n\nNothing is sent: read it, then post it "
    "yourself in the playtest channel on Discord."};
constexpr Text kGamesHelp{
    "Choisissez une partie pour lire son journal : ce que le mod a fait, "
    "minute par minute, et ce qui s'est mal passé.\n\nLes journaux restent "
    "sur cet ordinateur. Pour demander de l'aide, ouvrez la partie puis "
    "choisissez « Fichier à partager » : il ne contient ni votre nom, ni vos "
    "dossiers.",
    "Select a game to read its log: what the mod did, minute by minute, and "
    "what went wrong.\n\nLogs stay on this computer. To ask for help, open "
    "the game, then select \"File to share\": it holds neither your name nor "
    "your folders."};
constexpr Text kNoLog{"Cette partie n'a pas laissé de journal.",
                      "This game left no log."};
constexpr Text kLogTooLarge{
    "Ce journal est trop gros pour être affiché ici. Il reste dans son "
    "dossier.",
    "This log is too large to be shown here. It stays in its folder."};
constexpr Text kNoTrouble{"Aucun problème relevé dans ce journal.",
                          "No trouble found in this log."};
constexpr Text kShared{"Fichier créé", "File created"};
constexpr Text kNotShared{"Échec : réessayer", "Failed: try again"};
constexpr Text kLogHints{
    "Haut et Bas : défiler    Page haut et bas : un écran    B ou Échap : "
    "retour",
    "Up and Down: scroll    Page Up and Down: one screen    B or Esc: back"};
constexpr float kLogLine = 18.0f;
constexpr UINT32 kTroubleText = 0xFFB454;
constexpr Text kTestReportMade{"Rapport créé : à déposer dans playtest",
                               "Report created: post it in playtest"};
constexpr Text kTestReportFailed{"Rapport non créé : réessayer",
                                 "Report not created: try again"};
constexpr Text kFrozen{
    "Le jeu tourne : ce réglage revient à sa fermeture.",
    "The game is running: this setting comes back when it closes."};
constexpr Text kSessionStillRunning{
    "Une session de jeu se termine encore : Jouer revient à sa fin.",
    "A game session is still ending: Play comes back at its end."};
constexpr Text kHints{
    "A ou Entrée : choisir    B ou Échap : retour    LB/RB ou Tab : pages    "
    "Start : jouer",
    "A or Enter: select    B or Esc: back    LB/RB or Tab: pages    Start: "
    "play"};

constexpr Text kSetupHints{
    "A ou Entrée : choisir    B ou Échap : annuler le réglage",
    "A or Enter: select    B or Esc: cancel the setup"};

enum class HitKind {
    page,
    row,
    retry_direct,
    previous_choice,
    next_choice,
    community,
    source_code,
    discord_status
};

struct HitBox {
    D2D1_RECT_F rect;
    HitKind kind;
    std::size_t index;
};

// The user's languages in their order: Windows' preferred languages (the
// language of applications), then the display language. With Windows in
// English and applications in French, French comes first.
std::vector<std::string> user_languages() {
    auto languages = preferred_languages();
    if (auto display = display_language(); !display.empty())
        languages.push_back(std::move(display));
    return languages;
}

bool contains(const D2D1_RECT_F& rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

std::string hresult_text(const char* what, HRESULT result) {
    return std::format("{} (0x{:08x})", what, static_cast<unsigned>(result));
}

// Work area of the monitor of a window, or of the main monitor.
RECT work_area(HWND window) {
    const HMONITOR monitor =
        window != nullptr
            ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
            : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &info))
        return RECT{0, 0, kDefaultWidth, kDefaultHeight};
    return info.rcWork;
}

class LauncherWindow {
  public:
    explicit LauncherWindow(WindowContext context)
        : context_(std::move(context)), capabilities_(context_.capabilities) {}
    ~LauncherWindow() {
        stop_disc();
        closing_ = true;
        if (verify_worker_.joinable())
            verify_worker_.join();
        if (refresh_worker_.joinable())
            refresh_worker_.join();
        if (worker_.joinable())
            worker_.join();
        if (player_worker_.joinable())
            player_worker_.join();
        if (prepare_worker_.joinable())
            prepare_worker_.join();
        if (removal_worker_.joinable())
            removal_worker_.join();
        if (search_worker_.joinable())
            search_worker_.join();
        end_session(true);
    }
    LauncherWindow(const LauncherWindow&) = delete;
    LauncherWindow& operator=(const LauncherWindow&) = delete;
    int run();
    std::optional<disc::Request> first_page(const disc::Path& proposal,
                                            const disc::Path& documents);
    bool render_to_png(const PreviewRequest& request, std::string& error);

  private:
    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam,
                                      LPARAM lparam);
    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);
    bool open_window(const std::wstring& class_name);
    int run_uninstall(const std::wstring& class_name);
    bool create_resources();
    bool create_brush();
    bool ensure_target();
    void paint();
    HRESULT draw_frame();
    void draw_row(const Row& row, std::size_t index, float left, float right,
                  float top, float height);
    void draw_help(const std::vector<Row>& rows, D2D1_RECT_F area);
    void draw_flag(Language language, float x, float y);
    void draw_text(std::string_view text, IDWriteTextFormat* format,
                   D2D1_RECT_F rect, UINT32 rgb, bool chrome = false);
    // Chrome letters over their shadow, as on the banners of the project.
    void draw_title(std::string_view text, IDWriteTextFormat* format,
                    D2D1_RECT_F rect);
    void draw_disc(D2D1_SIZE_F size);
    void disc_input(Input value);
    void poll_disc();
    void begin_discovery();
    std::optional<disc::Request> first_choice_;
    disc::Discovery discovery_;
    disc::CopyPreview preview_;
    disc::Path suggested_extraction_;
    void stop_disc() {
        disc_cancel_ = true;
        if (disc_worker_.joinable())
            disc_worker_.join();
    }
    void input(Input value);
    void carry_out(const Effect& effect);
    void click(float x, float y);
    void start_update(bool apply);
    bool wait_until_confirmed();
    void finish_update();
    void start_player_check();
    void finish_player_check();
    OptionValues session_values();
    void start_session();
    void start_prepare();
    void finish_prepare();
    void follow_running_session();
    void poll_session();
    void end_session(bool closing);
    void show_last_session(const PlayerReport& report);
    // The home page and the games it tells about.
    void panel(D2D1_RECT_F rect, UINT32 rgb, float radius);
    void ring(D2D1_RECT_F rect, UINT32 rgb, float width, float radius);
    void dot(float x, float y, UINT32 rgb);
    D2D1_RECT_F card(D2D1_RECT_F area, std::string_view title);
    void draw_rail(float height, bool uninstalling);
    void draw_home(D2D1_SIZE_F size);
    void draw_play_time(D2D1_RECT_F area);
    void draw_last_game(D2D1_RECT_F area);
    void draw_status(D2D1_RECT_F area);
    void draw_log(D2D1_SIZE_F size);
    void draw_wheel(D2D1_SIZE_F size);
    void draw_wheel_buttons(const std::vector<Row>& rows, float left,
                            float right, float top);
    void draw_wheel_live(D2D1_RECT_F area);
    void bar(D2D1_RECT_F rect, float value, bool centred);
    void poll_wheel();
    // The games page: its list read when it is shown, one log at a time.
    void follow_games_page();
    void list_games();
    void open_game();
    void filter_log();
    void share_game();
    void show_in_folder(const std::filesystem::path& file);
    std::uint64_t now_ms() const;
    void change_language(Language language);
    presence::Language status_language() const;
    void load_history();
    void follow_game();
    void record_game();
    LaunchSettled settle_launches(bool player_ended);
    void log(std::string_view text) const;
    // The Discord status of a session: wanted with the build's
    // application and the preference on; started once the game process is
    // known, stopped at the end of the session.
    bool presence_wanted() const;
    void start_presence(const GameProcess& game,
                        const std::filesystem::path& documents);
    void declare_launcher_capabilities();
    void find_local_choices();
    // The game folder: the known one at once, the search of the
    // disks on a worker, never on this thread; shown on the gameplay page;
    // asked to the player in the folder dialog of Windows.
    void find_known_game_folder_now();
    void start_game_folder_search();
    void finish_game_folder_search();
    void show_game_folder(std::string_view refused_fr = {},
                          std::string_view refused_en = {});
    void show_game_folder_row();
    std::size_t read_game_languages();
    std::optional<std::filesystem::path> ask_game_folder();
    void measure_screen();
    void start_uninstall();
    void start_removal();
    void finish_removal();
    void show_uninstall_result(UninstallPhase phase, OwnedText text);
    void poll_pad();
    void write_health();
    void keep_unreadable_options(const std::string& reason);
    bool save_options();
    void read_held_options();
    void take_game_choices();
    std::string notes_for(const std::string& english,
                          const std::string& french) const;
    float scale() const {
        return hwnd_ != nullptr
                   ? static_cast<float>(GetDpiForWindow(hwnd_)) / 96.0f
                   : 1.0f;
    }
    void invalidate() {
        if (hwnd_ != nullptr)
            InvalidateRect(hwnd_, nullptr, FALSE);
    }

    DiscPage disc_page_;
    bool close_after_disc_ = false;
    std::thread disc_worker_;
    std::atomic<bool> disc_cancel_ = false, disc_done_ = false;
    std::atomic<unsigned> disc_progress_ = 0;
    disc::Result disc_result_;
    WindowContext context_;
    HWND hwnd_ = nullptr;
    PageFit page_fit_;
    bool preparing_shaders_ = false;
    std::optional<std::filesystem::path> game_folder_;
    GameFolderSource game_folder_source_ = GameFolderSource::none;
    std::string game_folder_fr_;
    bool folder_refused_ = false;
    bool folder_incomplete_ = false;
    std::string game_folder_en_;
    std::thread search_worker_;
    std::optional<GameFolderSearch> search_result_; // under mutex_
    bool searching_ = false;
    // The folder given to the player mode's preparation under way; refused,
    // the next preparation asks the player for a folder first.
    std::optional<std::filesystem::path> prepared_with_;
    bool ask_game_folder_next_ = false;
    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDWriteTextFormat> title_format_;
    ComPtr<IDWriteTextFormat> body_format_;
    ComPtr<IDWriteTextFormat> small_format_;
    // One line each, cut with an ellipsis rather than spilling over.
    ComPtr<IDWriteTextFormat> label_format_;
    ComPtr<IDWriteTextFormat> reason_format_;
    ComPtr<IDWriteTextFormat> value_format_;
    ComPtr<IDWriteTextFormat> hero_format_;  // the car's name
    ComPtr<IDWriteTextFormat> brand_format_; // the project's name, card titles
    ComPtr<IDWriteTextFormat> figure_format_;
    ComPtr<IDWriteTextFormat> kicker_format_;
    ComPtr<IDWriteTextFormat> play_format_; // centred both ways
    ComPtr<IDWriteTextFormat> day_format_;
    ComPtr<IDWriteTextFormat> right_format_;
    ComPtr<IDWriteTextFormat> icon_format_;
    ComPtr<IDWriteTextFormat> log_format_;
    ComPtr<IDWriteInlineObject> ellipsis_;
    // Rows scroll so that the focused one stays visible.
    float scroll_ = 0.0f;
    float visible_top_ = 0.0f;
    float visible_bottom_ = 0.0f;
    // The window's target, or a bitmap's for a preview; target_ draws.
    ComPtr<ID2D1HwndRenderTarget> hwnd_target_;
    ComPtr<ID2D1RenderTarget> target_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    Pictures pictures_;
    UiState state_;
    OptionValues values_;
    std::filesystem::path options_file_;
    bool options_writable_ = true;
    bool options_unread_ = false; // held by another program at the opening
    std::vector<HitBox> hits_;
    WindowRedraw redraw_;
    HPOWERNOTIFY display_notice_ = nullptr;
    bool painted_ = false;
    bool health_written_ = false;
    std::jthread refresh_worker_;
    std::thread verify_worker_;
    std::atomic<bool> verification_done_{false};
    std::string verification_error_;
    std::function<void()> pending_play_;
    bool refreshed_ = false; // Read only after joining the worker.
    bool check_after_health_ = false;
    // The player mode: its capabilities, the reason why Play is greyed, the
    // check running in the background and the session started from here.
    Capabilities capabilities_;
    std::string play_reason_fr_;
    std::string play_reason_en_;
    std::string renderer_fr_, renderer_en_, renderer_code_;
    std::string refusal_code_;
    bool preparation_refused_ = false;
    void refresh_refusal();
    std::optional<PlayerReport> shown_report_;
    std::string last_session_fr_;
    std::string last_session_en_;
    // The texts of a preview of the trial page.
    OwnedText preview_welcome_;
    OwnedText preview_stage_;
    // The uninstall page: the removal of stage two and what it ended with.
    std::thread removal_worker_;
    std::optional<UninstallOutcome> removal_result_;
    std::string uninstall_fr_;
    std::string uninstall_en_;
    std::thread player_worker_;
    std::optional<PlayerCheck> player_result_;
    bool player_retry_ = false;
    std::thread prepare_worker_;
    std::optional<PlayerReport> prepare_result_;
    HANDLE session_process_ = nullptr;
    std::filesystem::path session_report_;
    // The Discord status of the session under way: started once, from the
    // game process the session names; the start of the session in Unix
    // milliseconds; the launcher closing at Play waits for the end of the
    // session without its window.
    PresenceSession presence_;
    bool presence_tried_ = false;
    bool presence_missing_said_ = false;
    bool expect_live_ = false;
    std::uint64_t session_tick_ = 0;
    std::uint64_t session_start_ms_ = 0;
    bool close_after_session_ = false;
    // The games played, for the home page. While a game runs: its folder and
    // its private Documents, then the last state the mod published there.
    PlayHistory history_;
    WheelPage wheel_;
    bool wheel_not_kept_ = false;
    ULONGLONG wheel_drawn_at_ = 0;
    bool games_listed_ = false;
    bool game_log_read_ = false;
    std::vector<PlayedSession> games_;
    std::optional<GameLog> game_log_;
    std::string game_log_error_;
    std::vector<std::size_t> log_shown_; // lines of game_log_
    std::filesystem::path history_file_;
    std::filesystem::path live_game_folder_;
    std::filesystem::path live_documents_;
    std::optional<PublishedState> live_state_;
    unsigned long live_pid_ = 0;
    std::uint64_t live_start_ms_ = 0;
    ULONGLONG live_read_at_ = 0;
    std::uint64_t now_ms_ = 0; // fixed by a preview
    int utc_offset_ = 0;       // minutes
    bool play_after_update_ = false;
    bool updating_ = false;
    bool updates_after_session_ = false;
    std::thread worker_;
    std::atomic<bool> closing_{false};
    std::atomic<std::uint64_t> progress_done_{0};
    std::atomic<std::uint64_t> progress_total_{0};
    std::atomic<ULONGLONG> progress_posted_at_{0};
    std::mutex mutex_;
    std::optional<CheckOutcome> check_result_;
    std::optional<ApplyOutcome> apply_result_;
    bool automatic_updates_ = true;
    bool restart_after_close_ = false;
    std::optional<DWORD> pad_index_;
    ULONGLONG pad_scan_at_ = 0;
    WORD pad_buttons_ = 0;
    std::optional<Input> pad_held_;
    ULONGLONG pad_repeat_at_ = 0;
};

std::string LauncherWindow::notes_for(const std::string& english,
                                      const std::string& french) const {
    return state_.language == Language::french && !french.empty() ? french
                                                                  : english;
}

bool LauncherWindow::create_resources() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 d2d_.GetAddressOf())))
        return false;
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
        return false;
    const auto format = [&](float size, DWRITE_FONT_WEIGHT weight,
                            ComPtr<IDWriteTextFormat>& out) {
        return SUCCEEDED(dwrite_->CreateTextFormat(
            L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"", out.GetAddressOf()));
    };
    if (!format(26.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, title_format_) ||
        !format(16.0f, DWRITE_FONT_WEIGHT_NORMAL, body_format_) ||
        !format(13.0f, DWRITE_FONT_WEIGHT_NORMAL, small_format_) ||
        !format(16.0f, DWRITE_FONT_WEIGHT_NORMAL, label_format_) ||
        !format(13.0f, DWRITE_FONT_WEIGHT_NORMAL, reason_format_) ||
        !format(16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, value_format_) ||
        !format(34.0f, DWRITE_FONT_WEIGHT_BOLD, hero_format_) ||
        !format(18.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, brand_format_) ||
        !format(28.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, figure_format_) ||
        !format(12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, kicker_format_) ||
        !format(19.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, play_format_) ||
        !format(12.0f, DWRITE_FONT_WEIGHT_NORMAL, day_format_) ||
        !format(14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, right_format_))
        return false;
    if (FAILED(dwrite_->CreateTextFormat(
            L"Segoe MDL2 Assets", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 17.0f, L"",
            icon_format_.GetAddressOf())))
        return false;
    if (FAILED(dwrite_->CreateTextFormat(
            L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"",
            log_format_.GetAddressOf())))
        return false;
    play_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    play_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    day_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    right_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    value_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    for (auto* single :
         {label_format_.Get(), reason_format_.Get(), value_format_.Get(),
          hero_format_.Get(), brand_format_.Get(), figure_format_.Get(),
          kicker_format_.Get(), play_format_.Get(), day_format_.Get(),
          right_format_.Get(), log_format_.Get()}) {
        single->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(
                single, ellipsis_.ReleaseAndGetAddressOf())))
            single->SetTrimming(&trimming, ellipsis_.Get());
    }
    return true;
}

bool LauncherWindow::create_brush() {
    return SUCCEEDED(target_->CreateSolidColorBrush(D2D1::ColorF(kText),
                                                    brush_.GetAddressOf()));
}

bool LauncherWindow::ensure_target() {
    if (target_)
        return true;
    if (hwnd_ == nullptr)
        return false;
    RECT client{};
    GetClientRect(hwnd_, &client);
    const auto dpi = static_cast<float>(GetDpiForWindow(hwnd_));
    const auto properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi);
    const auto window = D2D1::HwndRenderTargetProperties(
        hwnd_, D2D1::SizeU(static_cast<UINT32>(client.right - client.left),
                           static_cast<UINT32>(client.bottom - client.top)));
    if (FAILED(d2d_->CreateHwndRenderTarget(properties, window,
                                            hwnd_target_.GetAddressOf())))
        return false;
    target_ = hwnd_target_;
    pictures_ = {};
    if (!create_brush()) {
        target_.Reset();
        hwnd_target_.Reset();
        return false;
    }
    return true;
}

void LauncherWindow::draw_flag(Language language, float x, float y) {
    constexpr UINT32 red = 0xCE1126, white = 0xFFFFFF, blue = 0x123C87,
                     gold = 0xFFCD00;
    auto band = [&](float a, float b, float w, float h, UINT32 color) {
        brush_->SetColor(D2D1::ColorF(color));
        target_->FillRectangle({x + a, y + b, x + a + w, y + b + h},
                               brush_.Get());
    };
    switch (language) {
    case Language::french:
    case Language::italian:
        band(0, 0, 9, 18, language == Language::french ? 0x002395u : 0x009246u);
        band(9, 0, 9, 18, white);
        band(18, 0, 9, 18, red);
        break;
    case Language::german:
        band(0, 0, 27, 6, 0x101010);
        band(0, 6, 27, 6, red);
        band(0, 12, 27, 6, gold);
        break;
    case Language::russian:
        band(0, 0, 27, 6, white);
        band(0, 6, 27, 6, blue);
        band(0, 12, 27, 6, red);
        break;
    case Language::spanish:
        band(0, 0, 27, 18, red);
        band(0, 4.5f, 27, 9, gold);
        break;
    case Language::portuguese:
        band(0, 0, 11, 18, 0x006600);
        band(11, 0, 16, 18, red);
        brush_->SetColor(D2D1::ColorF(gold));
        target_->FillEllipse({{x + 11, y + 9}, 4, 4}, brush_.Get());
        band(8.5f, 6, 5, 5, red);
        band(9.5f, 7, 3, 3, white);
        band(10.5f, 8, 1, 1, blue);
        break;
    case Language::english:
        band(0, 0, 27, 18, blue);
        target_->PushAxisAlignedClip({x, y, x + 27, y + 18},
                                     D2D1_ANTIALIAS_MODE_ALIASED);
        for (auto color : {white, red}) {
            brush_->SetColor(D2D1::ColorF(color));
            const float width = color == white ? 3.5f : 1.5f;
            target_->DrawLine({x, y}, {x + 27, y + 18}, brush_.Get(), width);
            target_->DrawLine({x, y + 18}, {x + 27, y}, brush_.Get(), width);
        }
        target_->PopAxisAlignedClip();
        band(10, 0, 7, 18, white);
        band(0, 5.5f, 27, 7, white);
        band(11.5f, 0, 4, 18, red);
        band(0, 7, 27, 4, red);
        break;
    }
}

void LauncherWindow::draw_text(std::string_view text, IDWriteTextFormat* format,
                               D2D1_RECT_F rect, UINT32 rgb, bool chrome) {
    if (text.empty())
        return;
    const auto width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0)
        return;
    const auto wide = widen(text);
    brush_->SetColor(D2D1::ColorF(rgb));
    ComPtr<IDWriteTextLayout> layout;
    const auto count = static_cast<UINT32>(wide.size());
    if (FAILED(dwrite_->CreateTextLayout(wide.data(), count, format, width,
                                         height, layout.GetAddressOf())))
        return;
    // Measure without the inherited ellipsis. Keep logs and arbitrary paths
    // readable even when they cannot fit at the minimum font size.
    DWRITE_TRIMMING none{};
    layout->SetTrimming(&none, nullptr);
    auto size = format->GetFontSize();
    for (;;) {
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics)))
            break;
        if (metrics.width <= width && metrics.height <= height)
            break;
        if (size <= 11.0f) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            layout->SetTrimming(&trim, ellipsis_.Get());
            break;
        }
        size = std::max(11.0f, size - 1.0f);
        if (FAILED(layout->SetFontSize(size, {0, count})))
            break;
    }
    ComPtr<ID2D1LinearGradientBrush> metal;
    DWRITE_TEXT_METRICS placed{};
    if (chrome && SUCCEEDED(layout->GetMetrics(&placed))) {
        constexpr D2D1_GRADIENT_STOP stops[] = {
            {0.0f, {1, 1, 1, 1}},
            {0.40f, {0.93f, 0.95f, 0.98f, 1}},
            {0.66f, {0.66f, 0.73f, 0.82f, 1}},
            {0.84f, {0.80f, 0.86f, 0.93f, 1}},
            {1.0f, {1, 1, 1, 1}}};
        // The capitals stand between these shares of a line.
        const float top = rect.top + placed.top + placed.height * 0.27f;
        const float foot = rect.top + placed.top + placed.height * 0.79f;
        ComPtr<ID2D1GradientStopCollection> list;
        if (SUCCEEDED(target_->CreateGradientStopCollection(
                stops, static_cast<UINT32>(std::size(stops)), &list)))
            target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({0, top}, {0, foot}),
                list.Get(), &metal);
    }
    ID2D1Brush* ink = brush_.Get();
    if (metal)
        ink = metal.Get();
    target_->DrawTextLayout({rect.left, rect.top}, layout.Get(), ink,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void LauncherWindow::draw_title(std::string_view text,
                                IDWriteTextFormat* format, D2D1_RECT_F rect) {
    draw_text(text, format,
              {rect.left + 1, rect.top + 2, rect.right + 1, rect.bottom + 2},
              0x000000);
    draw_text(text, format, rect, 0xFFFFFF, true);
}

void LauncherWindow::panel(D2D1_RECT_F rect, UINT32 rgb, float radius) {
    brush_->SetColor(D2D1::ColorF(rgb));
    target_->FillRoundedRectangle({rect, radius, radius}, brush_.Get());
}

void LauncherWindow::ring(D2D1_RECT_F rect, UINT32 rgb, float width,
                          float radius) {
    brush_->SetColor(D2D1::ColorF(rgb));
    target_->DrawRoundedRectangle({rect, radius, radius}, brush_.Get(), width);
}

void LauncherWindow::dot(float x, float y, UINT32 rgb) {
    brush_->SetColor(D2D1::ColorF(rgb));
    target_->FillEllipse({{x, y}, 5, 5}, brush_.Get());
}

void LauncherWindow::draw_row(const Row& row, std::size_t index, float left,
                              float right, float top, float height) {
    const auto language = state_.language;
    const bool focused = !state_.rail_focus && index == state_.focus;
    const D2D1_RECT_F rect{left, top, right, top + height};
    // Only the visible part of a row answers a click.
    const auto clipped = [&](D2D1_RECT_F area) {
        area.top = std::max(area.top, visible_top_);
        area.bottom = std::min(area.bottom, visible_bottom_);
        return area;
    };
    if (const auto visible = clipped(rect); visible.bottom > visible.top)
        hits_.push_back({visible, HitKind::row, index});
    if (row.kind == RowKind::play) {
        const bool enabled = state_.play_available && !state_.game_running;
        panel(rect, enabled ? kPlayFill : kPanel, kRound);
        if (focused)
            ring({left - 3, top - 3, right + 3, top + height + 3}, kText, 2.0f,
                 kRound + 3);
        draw_text(play_label(state_).in(language), title_format_.Get(),
                  {left + 24, top + 14, right - 24, top + 50},
                  enabled ? kText : kGreyed);
        // Greyed: why. Enabled: how the last session ended (the trial page
        // shows the last trial on a row of its own), or why the game is to
        // be prepared again.
        const bool explain = !enabled || (state_.prepare_needed &&
                                          !state_.play_reason.fr.empty());
        draw_text(explain         ? state_.play_reason.in(language)
                  : state_.trials ? std::string_view()
                                  : state_.last_session.in(language),
                  reason_format_.Get(),
                  {left + 24, top + 54, right - 24, top + height - 4},
                  enabled ? kText : kDim);
        return;
    }
    panel(rect, focused ? kFocusFill : kPanel, kRound);
    if (focused)
        ring(rect, kAccent, 2.0f, kRound);
    if (row.kind == RowKind::purge_progress) {
        const D2D1_RECT_F box{left + 16, top + 18, left + 38, top + 40};
        ring(box, kText, 2.0f, 3.0f);
        if (state_.purge_progress)
            panel({left + 20, top + 22, left + 34, top + 36}, kAccent, 2.0f);
        draw_text(row.label.in(language), label_format_.Get(),
                  {left + 52, top + 17, right - 12, top + height - 4}, kText);
        return;
    }
    if (row.kind != RowKind::option) {
        // A refused game folder says why on several lines.
        const bool wraps =
            row.kind == RowKind::text || height > 1.5f * kRowHeight;
        draw_text(row.label.in(language),
                  wraps ? body_format_.Get() : label_format_.Get(),
                  {left + 18, top + 17, right - 18, top + height - 4},
                  row.enabled ? kText : kGreyed);
        return;
    }
    const OptionSpec& option = *row.option;
    const auto status =
        option_state(option, state_.target, capabilities_, values_);
    const bool frozen = state_.game_running && !option.launcher_preference;
    const bool enabled = status.enabled && !frozen;
    const float spinner = right - kSpinnerWidth;
    draw_text(option.label.in(language), label_format_.Get(),
              {left + 18, top + 8, spinner - 12, top + 32},
              enabled ? kText : kGreyed);
    const std::string_view last_renderer = language == Language::french
                                               ? std::string_view(renderer_fr_)
                                               : std::string_view(renderer_en_);
    const std::string_view reason = !status.enabled ? status.reason.in(language)
                                    : option.id == "display.direct" && !frozen
                                        ? last_renderer
                                    : frozen ? kFrozen.in(language)
                                             : std::string_view();
    draw_text(reason, reason_format_.Get(),
              {left + 18, top + 33, right - 18, top + height - 4}, kGreyed);
    const auto choices = choices_of(option, capabilities_);
    const auto current = effective_value(option, values_, capabilities_);
    std::string_view label = current;
    for (const auto& choice : choices) {
        if (choice.value == current)
            label = choice.label.in(language);
    }
    // The value sits between its two arrows, at the right of the row.
    const bool flag = option.id == "launcher.language";
    if (flag)
        draw_flag(language, spinner + 31, top + 11);
    draw_text(label, value_format_.Get(),
              {spinner + (flag ? 62 : 30), top + 8, right - 30, top + 32},
              enabled ? kText : kGreyed);
    if (enabled && choices.size() > 1) {
        if (option.id == "display.direct" && current == "auto") {
            const auto retry =
                clipped({spinner + 30, top, right - 30, top + 40});
            if (retry.bottom > retry.top)
                hits_.push_back({retry, HitKind::retry_direct, index});
        }
        const D2D1_RECT_F previous{spinner, top, spinner + 30, top + 40};
        const D2D1_RECT_F next{right - 30, top, right, top + 40};
        draw_text("\xE2\x80\xB9", value_format_.Get(),
                  {previous.left, top + 7, previous.right, top + 33}, kAccent);
        draw_text("\xE2\x80\xBA", value_format_.Get(),
                  {next.left, top + 7, next.right, top + 33}, kAccent);
        if (const auto area = clipped(previous); area.bottom > area.top)
            hits_.push_back({area, HitKind::previous_choice, index});
        if (const auto area = clipped(next); area.bottom > area.top)
            hits_.push_back({area, HitKind::next_choice, index});
    }
}

void LauncherWindow::draw_help(const std::vector<Row>& rows, D2D1_RECT_F area) {
    panel(area, kPanel, kRound);
    const auto language = state_.language;
    const D2D1_RECT_F inner{area.left + 18, area.top + 16, area.right - 18,
                            area.bottom - 16};
    // The uninstall page explains its choice only.
    if (state_.page == Page::uninstall) {
        if (state_.focus < rows.size() &&
            rows[state_.focus].kind == RowKind::purge_progress)
            draw_text(kProgressHelp.in(language), body_format_.Get(), inner,
                      kDim);
        return;
    }
    if (state_.rail_focus || rows.empty() || state_.focus >= rows.size()) {
        draw_text(
            notes_for(context_.installed_notes_en, context_.installed_notes_fr),
            body_format_.Get(), inner, kDim);
        return;
    }
    const Row& row = rows[state_.focus];
    if (row.kind == RowKind::option) {
        const auto& option = *row.option;
        draw_text(option.label.in(language), body_format_.Get(),
                  {inner.left, inner.top, inner.right, inner.top + 28}, kText);
        draw_text(option.help.in(language), body_format_.Get(),
                  {inner.left, inner.top + 36, inner.right, inner.bottom},
                  kDim);
        return;
    }
    if (state_.page == Page::games) {
        draw_text(kGamesHelp.in(language), body_format_.Get(), inner, kDim);
        return;
    }
    if (row.kind == RowKind::test_report) {
        draw_text(kTestReportHelp.in(language), body_format_.Get(), inner,
                  kDim);
        return;
    }
    // Notes of an available update, else those of the installed version.
    draw_text(!state_.update.notes.empty()
                  ? state_.update.notes
                  : notes_for(context_.installed_notes_en,
                              context_.installed_notes_fr),
              body_format_.Get(), inner, kDim);
}

void LauncherWindow::paint() {
    const bool waiting = redraw_.pending();
    const HRESULT drawn = ensure_target() ? draw_frame() : E_FAIL;
    if (SUCCEEDED(drawn)) {
        painted_ = true;
        // The first result can describe EndDraw, not current visibility.
        // Consume it here. Only the later timer probe decides visibility.
        redraw_.drawn(hwnd_target_ && hwnd_target_->CheckWindowState() ==
                                          D2D1_WINDOW_STATE_OCCLUDED);
    } else {
        brush_.Reset();
        target_.Reset();
        hwnd_target_.Reset();
        redraw_.failed();
    }
    if (!waiting && redraw_.pending()) {
        if (!SetTimer(hwnd_, kRedrawTimer, 500, nullptr))
            redraw_ = {};
    } else if (waiting && !redraw_.pending()) {
        KillTimer(hwnd_, kRedrawTimer);
    }
}

// The pages at the left, in two groups, and the project's two links at the
// bottom (they are also rows of the About page, for a controller).
void LauncherWindow::draw_rail(float height, bool uninstalling) {
    const auto language = state_.language;
    draw_rail_light(target_.Get(), {0, 0, kRailWidth, height});
    draw_mark(target_.Get(), {16, 19, 64, 67});
    draw_text("Project O\xCA\xBB"
              "ahu",
              brand_format_.Get(), {74, 21, kRailWidth - 8, 46}, kText);
    if (!uninstalling)
        draw_text(local_format(language, "Version {}", state_.update.installed),
                  reason_format_.Get(), {74, 45, kRailWidth - 8, 64}, kDim);
    if (uninstalling)
        return;
    // Short windows bring the pages closer rather than losing the links.
    const float step = height < 700 ? 38.0f : 44.0f;
    float y = height < 700 ? 82.0f : 96.0f;
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        if (i == 0 || i == kFirstMorePage) {
            y += i == 0 ? 0.0f : 10.0f;
            draw_text((i == 0 ? kRailGame : kRailMore).in(language),
                      kicker_format_.Get(), {26, y, kRailWidth - 12, y + 20},
                      kGreyed);
            y += 24;
        }
        const D2D1_RECT_F rect{12, y, kRailWidth - 12, y + step - 4};
        const bool current = kPages[i] == state_.page;
        if (current) {
            panel(rect, state_.rail_focus ? kFocusFill : 0x17304F, 8);
            if (state_.rail_focus)
                ring(rect, kAccent, 2.0f, 8);
        }
        const float middle = (rect.top + rect.bottom) / 2;
        const UINT32 tint = current ? kAccent : kDim;
        if (kPages[i] == Page::wheel) {
            // The system's icons have no steering wheel.
            brush_->SetColor(D2D1::ColorF(tint));
            const D2D1_POINT_2F centre{34, middle};
            target_->DrawEllipse({centre, 8, 8}, brush_.Get(), 1.5f);
            target_->DrawEllipse({centre, 2, 2}, brush_.Get(), 1.5f);
            for (const D2D1_POINT_2F end :
                 {D2D1_POINT_2F{-7, -2}, {7, -2}, {0, 8}})
                target_->DrawLine({34 + end.x * 0.3f, middle + end.y * 0.3f},
                                  {34 + end.x, middle + end.y}, brush_.Get(),
                                  1.5f);
        } else {
            draw_text(kPageIcons[i], icon_format_.Get(),
                      {26, middle - 9, 50, middle + 12}, tint);
        }
        draw_text(page_title(kPages[i]).in(language), label_format_.Get(),
                  {60, middle - 12, rect.right - 8, middle + 14},
                  current ? kText : kDim);
        hits_.push_back({rect, HitKind::page, i});
        y += step;
    }
    const D2D1_RECT_F source{16, height - 56, kRailWidth - 16, height - 20};
    const D2D1_RECT_F community{16, height - 100, kRailWidth - 16, height - 64};
    if (community.top < y + 4)
        return;
    panel(community, kDiscordBlue, 8);
    draw_text("Discord", play_format_.Get(), community, 0xFFFFFF);
    hits_.push_back({community, HitKind::community, 0});
    panel(source, 0x1C2A3D, 8);
    draw_text("GitHub", play_format_.Get(), source, kText);
    hits_.push_back({source, HitKind::source_code, 0});
}

// The title of a card and what is left under it.
D2D1_RECT_F LauncherWindow::card(D2D1_RECT_F area, std::string_view title) {
    panel(area, kPanel, kRound);
    ring(area, kEdge, 1.0f, kRound);
    draw_text(title, brand_format_.Get(),
              {area.left + 18, area.top + 13, area.right - 18, area.top + 37},
              kText);
    return {area.left + 18, area.top + 46, area.right - 18, area.bottom - 14};
}

// The home page: the picture with Play, the news, the update row, then what
// is known of the games played. Only its two rows take the focus.
void LauncherWindow::draw_home(D2D1_SIZE_F size) {
    const auto language = state_.language;
    const auto rows = rows_of(state_);
    const float left = kRailWidth + 24;
    const float right = size.width - 24;
    const float bottom = size.height - 44;
    const float side = right - kHelpWidth; // the narrow column at the right
    const float update_height = 50;
    visible_top_ = 0;
    visible_bottom_ = size.height;
    const float room = bottom - kHomeTop;
    const float hero_height = std::clamp(room * 0.50f, 220.0f, 460.0f);
    const D2D1_RECT_F hero{left, kHomeTop, side - kGap, kHomeTop + hero_height};
    draw_earth(d2d_.Get(), target_.Get(), pictures_, hero, 14);
    ring(hero, kEdge, 1.0f, 14);
    const auto* last = history_.last();
    const bool known = last != nullptr && !last->car.empty();
    const float words = hero.right - 28;
    draw_text((known ? kLastCar : kReadyKicker).in(language),
              kicker_format_.Get(),
              {left + 28, hero.top + 26, words, hero.top + 46}, 0x8CC4FF);
    draw_title(known ? std::string_view(last->car) : kReadyTitle.in(language),
               hero_format_.Get(),
               {left + 28, hero.top + 44, words, hero.top + 94});
    if (last != nullptr) {
        const auto line = local_format(language, "Last game {}",
                                       relative_day(last->start_ms, now_ms(),
                                                    utc_offset_, language)) +
                          ", " + duration_text(last->seconds);
        draw_text(line, label_format_.Get(),
                  {left + 28, hero.top + 94, words, hero.top + 120}, 0xDCE6F2);
    }
    // Play, with why it is greyed or what the last session says.
    const bool enabled = state_.play_available && !state_.game_running;
    const D2D1_RECT_F play{left + 28, hero.bottom - 78,
                           std::min(left + 28 + 230, words), hero.bottom - 24};
    panel(play, enabled ? kPlayFill : 0x2A3A50, 8);
    if (!state_.rail_focus && state_.focus == 0)
        ring({play.left - 4, play.top - 4, play.right + 4, play.bottom + 4},
             0xFFFFFF, 2.0f, 11);
    draw_text(play_label(state_).in(language), play_format_.Get(), play,
              enabled ? 0xFFFFFF : 0xA9B7C8);
    hits_.push_back({play, HitKind::row, 0});
    const bool explain =
        !enabled || (state_.prepare_needed && !state_.play_reason.fr.empty());
    if (explain) {
        const D2D1_RECT_F why{play.right + 16, play.top - 4, words,
                              play.bottom + 8};
        if (why.right - why.left > 120)
            draw_text(state_.play_reason.in(language), small_format_.Get(), why,
                      0xFFFFFF);
    }
    // What changed: the version offered, else the one installed.
    const auto news =
        card({side, kHomeTop, right, hero.bottom}, kNewsTitle.in(language));
    target_->PushAxisAlignedClip(news, D2D1_ANTIALIAS_MODE_ALIASED);
    draw_text(!state_.update.notes.empty()
                  ? state_.update.notes
                  : notes_for(context_.installed_notes_en,
                              context_.installed_notes_fr),
              small_format_.Get(), news, kDim);
    target_->PopAxisAlignedClip();
    // Which program Play starts, at the left of the updates, once the
    // installed player brings ours.
    const bool programs = rows.size() > 2;
    const std::size_t last_row = rows.size() - 1;
    const float split = left + (right - left) * 0.5f;
    if (programs) {
        const D2D1_RECT_F program{left, hero.bottom + kGap, split - kGap / 2,
                                  hero.bottom + kGap + update_height};
        const bool focused = !state_.rail_focus && state_.focus == 1;
        panel(program, focused ? kFocusFill : kPanel, kRound);
        ring(program, focused ? kAccent : kEdge, focused ? 2.0f : 1.0f, kRound);
        draw_text(rows[1].label.in(language), label_format_.Get(),
                  {left + 18, program.top + 13, left + 170, program.bottom - 6},
                  rows[1].enabled ? kText : kGreyed);
        draw_text((state_.native_chosen ? kOurProgram : kOriginalProgram)
                      .in(language),
                  right_format_.Get(),
                  {left + 170, program.top + 15, program.right - 18,
                   program.bottom - 6},
                  state_.native_chosen ? kAccent : kDim);
        hits_.push_back({program, HitKind::row, 1});
    }
    // Updates: the row, and what they last said.
    const float update_left = programs ? split + kGap / 2 : left;
    const D2D1_RECT_F update{update_left, hero.bottom + kGap, right,
                             hero.bottom + kGap + update_height};
    const bool update_focused = !state_.rail_focus && state_.focus == last_row;
    panel(update, update_focused ? kFocusFill : kPanel, kRound);
    ring(update, update_focused ? kAccent : kEdge, update_focused ? 2.0f : 1.0f,
         kRound);
    if (rows.size() > 1) {
        const float middle =
            update_left + (right - update_left) * (programs ? 0.55f : 0.45f);
        draw_text(
            rows[last_row].label.in(language), label_format_.Get(),
            {update_left + 18, update.top + 13, middle, update.bottom - 6},
            rows[last_row].enabled ? kText : kGreyed);
        draw_text(update_line(state_), right_format_.Get(),
                  {middle + 12, update.top + 15, right - 18, update.bottom - 6},
                  state_.update.phase == UpdatePhase::available    ? kAccent
                  : state_.update.phase == UpdatePhase::up_to_date ? kGood
                                                                   : kDim);
        hits_.push_back({update, HitKind::row, last_row});
    }
    const float top = update.bottom + kGap;
    const float wide = (side - kGap - left - kGap) / 2;
    draw_play_time({left, top, left + wide, bottom});
    draw_last_game({left + wide + kGap, top, side - kGap, bottom});
    draw_status({side, top, right, bottom});
    draw_text(kHints.in(language), small_format_.Get(),
              {left, size.height - 32, right, size.height - 8}, kDim);
}

void LauncherWindow::draw_play_time(D2D1_RECT_F area) {
    const auto language = state_.language;
    const auto inner = card(area, kPlayTime.in(language));
    const auto days = history_.last_days(now_ms(), utc_offset_);
    std::uint64_t week = 0;
    std::uint64_t most = 3600; // a short day never fills the whole height
    for (const auto seconds : days) {
        week += seconds;
        most = std::max(most, seconds);
    }
    draw_text(duration_text(week), figure_format_.Get(),
              {inner.left, inner.top - 6, inner.right, inner.top + 34}, kText);
    draw_text(std::string(kSevenDays.in(language)) + ", " +
                  duration_text(history_.total_seconds) + " " +
                  std::string(kInTotal.in(language)),
              reason_format_.Get(),
              {inner.left, inner.top + 30, inner.right, inner.top + 50}, kDim);
    const float base = inner.bottom - 20;
    const float ceiling = inner.top + 58;
    const float slot = (inner.right - inner.left) / 7;
    const auto today = local_day(now_ms(), utc_offset_);
    const auto& letters = weekdays[static_cast<std::size_t>(language)];
    for (std::size_t i = 0; i < days.size(); ++i) {
        const float x = inner.left + slot * static_cast<float>(i);
        const float share =
            static_cast<float>(days[i]) / static_cast<float>(most);
        const float tall = std::max(4.0f, (base - ceiling) * share);
        if (base > ceiling)
            panel({x + slot * 0.22f, base - tall, x + slot * 0.78f, base},
                  days[i] == 0 ? kEdge
                  : i == 6     ? kAccent
                               : 0x2F5F9E,
                  3);
        const auto weekday =
            weekday_of(today - 6 + static_cast<std::int64_t>(i));
        draw_text(letters[static_cast<std::size_t>(weekday)], day_format_.Get(),
                  {x, base + 4, x + slot, base + 22}, i == 6 ? kText : kDim);
    }
}

void LauncherWindow::draw_last_game(D2D1_RECT_F area) {
    const auto language = state_.language;
    const auto inner = card(area, kLastGame.in(language));
    const auto* last = history_.last();
    float y = inner.top;
    if (last == nullptr) {
        draw_text(kNoGameYet.in(language), small_format_.Get(),
                  {inner.left, y, inner.right, y + 60}, kDim);
        y += 64;
    } else {
        const auto line = [&](Text label, std::string_view value) {
            draw_text(label.in(language), reason_format_.Get(),
                      {inner.left, y, inner.left + 80, y + 22}, kDim);
            draw_text(value, right_format_.Get(),
                      {inner.left + 84, y - 1, inner.right, y + 22}, kText);
            y += 26;
        };
        if (!last->car.empty())
            line(kCarLabel, last->car);
        line(kLengthLabel, duration_text(last->seconds));
        line(kWhenLabel,
             relative_day(last->start_ms, now_ms(), utc_offset_, language));
        y += 6;
    }
    // How it ended, in the player mode's words, in what is left.
    if (inner.bottom - y >= 18) {
        const D2D1_RECT_F rest{inner.left, y, inner.right, inner.bottom};
        target_->PushAxisAlignedClip(rest, D2D1_ANTIALIAS_MODE_ALIASED);
        draw_text(state_.last_session.in(language), small_format_.Get(), rest,
                  kDim);
        target_->PopAxisAlignedClip();
    }
}

void LauncherWindow::draw_status(D2D1_RECT_F area) {
    const auto language = state_.language;
    const auto inner = card(area, kStatusTitle.in(language));
    float y = inner.top;
    const auto line = [&](Text label, Text value, UINT32 colour) {
        dot(inner.left + 6, y + 10, colour);
        draw_text(label.in(language), reason_format_.Get(),
                  {inner.left + 22, y, inner.left + 150, y + 22}, kText);
        draw_text(value.in(language), right_format_.Get(),
                  {inner.left + 120, y - 1, inner.right, y + 22}, kDim);
        y += 26;
    };
    const bool ready = state_.play_available && !state_.prepare_needed;
    line(kGameCopy,
         state_.game_running ? kGameRuns
         : ready             ? kGameReady
                             : kGameNotReady,
         state_.game_running || ready ? kGood : kGreyed);
    line(kPadLabel, pad_index_ ? kPadThere : kPadGone,
         pad_index_ ? kGood : kGreyed);
    if (kDiscordApplicationId.empty())
        return;
    const bool shown = presence_wanted();
    const float first = y;
    line(kSeenByFriends, shown ? kOn : kOff, shown ? kGood : kGreyed);
    draw_text((shown ? kStatusShown : kStatusHidden).in(language),
              small_format_.Get(),
              {inner.left + 22, y - 4, inner.right, inner.bottom}, kDim);
    // A click switches it; a controller finds it in Preferences.
    hits_.push_back(
        {{inner.left, first - 3, inner.right, y}, HitKind::discord_status, 0});
}

// An open game: four buttons, then its log over the whole width.
void LauncherWindow::draw_log(D2D1_SIZE_F size) {
    const auto language = state_.language;
    const float left = kRailWidth + 28;
    const float right = size.width - 24;
    if (state_.game < state_.games.size()) {
        const auto& title = state_.games[state_.game];
        draw_text(language == Language::french ? title.fr : title.en,
                  brand_format_.Get(), {left, 26, right, 56}, kText);
    }
    const auto rows = rows_of(state_);
    const std::size_t buttons = rows.size() - 1;
    const float wide = (right - left - kGap * static_cast<float>(buttons - 1)) /
                       static_cast<float>(buttons);
    for (std::size_t i = 0; i < buttons; ++i) {
        const float x = left + (wide + kGap) * static_cast<float>(i);
        const D2D1_RECT_F rect{x, 66, x + wide, 106};
        const bool focused = !state_.rail_focus && state_.focus == i;
        panel(rect, focused ? kFocusFill : kPanel, 8);
        ring(rect, focused ? kAccent : kEdge, focused ? 2.0f : 1.0f, 8);
        draw_text(rows[i].label.in(language), label_format_.Get(),
                  {rect.left + 14, rect.top + 9, rect.right - 8, rect.bottom},
                  kText);
        hits_.push_back({rect, HitKind::row, i});
    }
    const D2D1_RECT_F area{left, 118, right, size.height - 44};
    panel(area, kPanel, kRound);
    if (!state_.rail_focus && state_.focus == buttons)
        ring(area, kAccent, 1.0f, kRound);
    const float inside = area.bottom - area.top - 20;
    state_.log_visible =
        std::max<std::size_t>(1, static_cast<std::size_t>(inside / kLogLine));
    const std::size_t most = log_shown_.size() > state_.log_visible
                                 ? log_shown_.size() - state_.log_visible
                                 : 0;
    state_.log_top = std::min(state_.log_top, most);
    if (!game_log_ || log_shown_.empty())
        draw_text((game_log_ && !game_log_->lines.empty() ? kNoTrouble
                   : game_log_error_ == kGameLogTooLarge  ? kLogTooLarge
                                                          : kNoLog)
                      .in(language),
                  body_format_.Get(),
                  {area.left + 18, area.top + 14, area.right - 18, area.bottom},
                  kDim);
    for (std::size_t i = 0;
         i < state_.log_visible && state_.log_top + i < log_shown_.size();
         ++i) {
        const auto& line = game_log_->lines[log_shown_[state_.log_top + i]];
        const float y = area.top + 10 + kLogLine * static_cast<float>(i);
        draw_text(game_log_text(line), log_format_.Get(),
                  {area.left + 14, y, area.right - 22, y + kLogLine},
                  line.problem ? kTroubleText : kText);
    }
    // Where the lines shown are in the log.
    if (most > 0) {
        const float track = area.bottom - area.top - 20;
        const float all = static_cast<float>(log_shown_.size());
        const float tall = std::max(
            24.0f, track * static_cast<float>(state_.log_visible) / all);
        const float y = area.top + 10 +
                        (track - tall) * static_cast<float>(state_.log_top) /
                            static_cast<float>(most);
        panel({area.right - 12, y, area.right - 6, y + tall}, kGreyed, 3);
    }
    draw_text(kLogHints.in(language), small_format_.Get(),
              {left, size.height - 32, right, size.height - 8}, kDim);
}

// A travel from 0 to 1, from the left; or from -1 to 1, from the middle.
void LauncherWindow::bar(D2D1_RECT_F rect, float value, bool centred) {
    panel(rect, kFocusFill, 4);
    const float wide = rect.right - rect.left;
    const float from = centred ? rect.left + wide / 2 : rect.left;
    const float to = from + value * (centred ? wide / 2 : wide);
    if (std::abs(to - from) >= 1.0f)
        panel({std::min(from, to), rect.top, std::max(from, to), rect.bottom},
              kAccent, 4);
    if (centred)
        panel({from - 1, rect.top - 3, from + 1, rect.bottom + 3}, kDim, 0);
}

void LauncherWindow::draw_wheel_live(D2D1_RECT_F area) {
    using input::wheel::Control;
    const auto language = state_.language;
    const auto inner = card(area, kWheelLive.in(language));
    if (!wheel_.setup())
        return; // forgotten since the last reading
    const auto& commands = wheel_.commands();
    const auto& sources = wheel_.setup()->sources;
    constexpr std::array kPedals{Control::throttle, Control::brake,
                                 Control::clutch, Control::handbrake};
    const auto bars =
        1 + std::ranges::count_if(kPedals, [&](Control control) {
            return sources[static_cast<std::size_t>(control)].has_value();
        });
    // In a small window: two columns, and the bars alone.
    const bool tight =
        inner.top + 44 + 28 * static_cast<float>(bars) + 26 > area.bottom;
    if (!tight)
        draw_text(kWheelTry.in(language), small_format_.Get(),
                  {inner.left, inner.top - 2, inner.right, inner.top + 34},
                  kDim);
    float y = tight ? inner.top : inner.top + 44;
    const float middle = (inner.left + inner.right) / 2;
    bool second = false;
    const auto line = [&](std::string_view name, float value, bool centred) {
        const float from = second ? middle + 14 : inner.left;
        const float to = tight && !second ? middle - 14 : inner.right;
        draw_text(name, reason_format_.Get(), {from, y, from + 120, y + 22},
                  kText);
        bar({from + 130, y + 5, to, y + 15}, value, centred);
        second = tight && !second;
        if (!second)
            y += tight ? 24 : 28;
    };
    line(page_title(Page::wheel).in(language), input::wheel::steering(commands),
         true);
    for (const auto control : {Control::throttle, Control::brake,
                               Control::clutch, Control::handbrake})
        if (const auto index = static_cast<std::size_t>(control);
            sources[index])
            line(wheel_control_name(control).in(language), commands[index],
                 false);
    if (second)
        y += 24;
    // The gear in place, then every button held.
    std::string held;
    if (input::wheel::has_gate(*wheel_.setup())) {
        const int gear = input::wheel::gate_gear(commands);
        held = gear < 0
                   ? std::string(
                         wheel_control_name(Control::gear_reverse).in(language))
               : gear == 0 ? std::string(kNeutral.in(language))
                           : std::format("{} {}", kGear.in(language), gear);
    }
    for (std::size_t i = 0; i < input::wheel::kControls; ++i) {
        const auto control = static_cast<Control>(i);
        if (input::wheel::takes_axis(control) ||
            (control >= Control::gear_reverse && control <= Control::gear_7) ||
            commands[i] < 0.5f)
            continue;
        held += (held.empty() ? "" : "   ") +
                std::string(wheel_control_name(control).in(language));
    }
    if (y + 24 < area.bottom)
        draw_text(held, value_format_.Get(),
                  {inner.left, y, inner.right, y + 26}, kGood);
}

void LauncherWindow::draw_wheel_buttons(const std::vector<Row>& rows,
                                        float left, float right, float top) {
    const auto count = static_cast<float>(rows.size());
    const float wide = (right - left - kGap * (count - 1)) / count;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const float x = left + (wide + kGap) * static_cast<float>(i);
        const D2D1_RECT_F rect{x, top, x + wide, top + 44};
        const bool focused = !state_.rail_focus && state_.focus == i;
        panel(rect, focused ? kFocusFill : kPanel, 8);
        ring(rect, focused ? kAccent : kEdge, focused ? 2.0f : 1.0f, 8);
        draw_text(rows[i].label.in(state_.language), label_format_.Get(),
                  {rect.left + 14, rect.top + 11, rect.right - 8, rect.bottom},
                  rows[i].enabled ? kText : kGreyed);
        hits_.push_back({rect, HitKind::row, i});
    }
}

// The wheel page: what is plugged in, the assistant or the way to it, then
// the commands as the game will receive them.
void LauncherWindow::draw_wheel(D2D1_SIZE_F size) {
    const auto language = state_.language;
    const float left = kRailWidth + 28;
    const float right = size.width - 24;
    const auto rows = rows_of(state_);
    draw_title(page_title(Page::wheel).in(language), title_format_.Get(),
               {left, 22, right, 64});
    draw_text((wheel_.assistant() ? kSetupHints : kHints).in(language),
              small_format_.Get(),
              {left, size.height - 40, right, size.height - 12}, kDim);
    if (const auto* assistant = wheel_.assistant()) {
        const auto control = assistant->control();
        const D2D1_RECT_F area{left, 84, right, 380};
        panel(area, kPanel, kRound);
        ring(area, kAccent, 1.0f, kRound);
        const auto step = std::format("{} / {}", assistant->step() + 1,
                                      input::wheel::Assistant::kSteps);
        draw_text(
            wheel_control_name(control).in(language), kicker_format_.Get(),
            {area.left + 28, area.top + 24, area.right - 120, area.top + 48},
            kAccent);
        draw_text(
            step, right_format_.Get(),
            {area.right - 120, area.top + 24, area.right - 28, area.top + 48},
            kDim);
        draw_text(
            wheel_step_text(control).in(language), title_format_.Get(),
            {area.left + 28, area.top + 58, area.right - 28, area.top + 138},
            kText);
        const bool travels = input::wheel::takes_axis(control);
        if (travels)
            bar({area.left + 28, area.top + 152, area.right - 28,
                 area.top + 166},
                assistant->travel(), false);
        std::string note((input::wheel::needs_axis(control) ? kWheelPedalHint
                          : travels                         ? kWheelOptionalHint
                                                            : kWheelButtonHint)
                             .in(language));
        UINT32 colour = kDim;
        if (assistant->note() == input::wheel::Note::unplugged) {
            note = kWheelUnplugged.in(language);
            colour = kTroubleText;
        } else if (assistant->note() == input::wheel::Note::already_used) {
            const auto name =
                wheel_control_name(assistant->used_by()).in(language);
            note = local_format(
                language, "Already used by \"{}\". Choose another control.",
                name);
            colour = kTroubleText;
        }
        draw_text(
            note, body_format_.Get(),
            {area.left + 28, area.top + 180, area.right - 28, area.top + 226},
            colour);
        draw_wheel_buttons(rows, area.left + 28, area.right - 28,
                           area.bottom - 62);
        return;
    }
    float y = 84;
    visible_top_ = 0;
    visible_bottom_ = size.height;
    if (!state_.wheel_devices.empty()) {
        const float tall =
            60 + 24 * static_cast<float>(state_.wheel_devices.size());
        const auto inner =
            card({left, y, right, y + tall}, kWheelDevices.in(language));
        for (std::size_t i = 0; i < state_.wheel_devices.size(); ++i) {
            const float line = inner.top + 24 * static_cast<float>(i);
            dot(inner.left + 5, line + 9, kGood);
            draw_text(state_.wheel_devices[i], reason_format_.Get(),
                      {inner.left + 18, line, inner.right, line + 22}, kText);
        }
        y += tall + kGap;
    }
    if (state_.wheel_ready && !state_.wheel_devices.empty()) {
        // Side by side: room is left for the live card with four devices.
        draw_wheel_buttons(rows, left, right, y);
        y += 44 + kGap;
    } else {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            draw_row(rows[i], i, left, right, y, kRowHeight);
            y += kRowHeight + kRowGap;
        }
        y += kGap - kRowGap;
    }
    if (state_.wheel_ready) {
        const float bottom = std::min(y + 262, size.height - 48);
        if (bottom > y + 150)
            draw_wheel_live({left, y, right, bottom});
        return;
    }
    draw_text((wheel_not_kept_ ? kWheelNotKept : kWheelNotSetUp).in(language),
              body_format_.Get(), {left + 4, y, right, y + 70},
              wheel_not_kept_ ? kTroubleText : kDim);
}

// Every tick of the controller's timer; drawn again thirty times a second at
// most, and only while the page is shown.
void LauncherWindow::poll_wheel() {
    const bool wanted = state_.page == Page::wheel && !IsIconic(hwnd_);
    if (!wanted) {
        if (wheel_.shown()) {
            wheel_.hide();
            state_.wheel_running = false;
        }
        return;
    }
    wheel_.show();
    std::string error;
    const bool running = state_.wheel_running;
    const auto now = GetTickCount64();
    if (!wheel_.poll(state_, now, error)) {
        wheel_not_kept_ = true;
        log("wheel setup not saved: " + error);
    }
    if (running != state_.wheel_running)
        state_.focus = 0;
    if (now - wheel_drawn_at_ >= 32) {
        wheel_drawn_at_ = now;
        invalidate();
    }
}

void LauncherWindow::follow_games_page() {
    if (state_.page != Page::games) {
        games_listed_ = false;
        game_log_.reset();
        log_shown_.clear();
        return;
    }
    // Back from a log: a game may have ended meanwhile.
    if (!games_listed_ || (!state_.game_open && game_log_read_))
        list_games();
}

void LauncherWindow::list_games() {
    games_ = played_sessions(context_.root, state_.game_running);
    game_log_read_ = false;
    state_.games.clear();
    for (const auto& game : games_)
        state_.games.push_back({game_title(game, utc_offset_, true),
             game_title(game, utc_offset_, false, state_.language)});
    games_listed_ = true;
}

void LauncherWindow::open_game() {
    game_log_.reset();
    game_log_error_.clear();
    game_log_read_ = true;
    if (state_.game < games_.size())
        game_log_ =
            read_game_log(context_.root, games_[state_.game], game_log_error_);
    if (!game_log_)
        log("game log not read: " + game_log_error_);
    filter_log();
}

// The latest lines first in view: how the game ended.
void LauncherWindow::filter_log() {
    log_shown_.clear();
    if (game_log_)
        for (std::size_t i = 0; i < game_log_->lines.size(); ++i)
            if (!state_.trouble_only || game_log_->lines[i].problem)
                log_shown_.push_back(i);
    state_.log_lines = log_shown_.size();
    state_.log_top = log_shown_.size();
}

void LauncherWindow::share_game() {
    if (state_.game >= games_.size())
        return;
    auto report =
        gather_test_report(context_.root, to_string(context_.installed),
                           values_, state_.game_running);
    GameLog missing;
    if (!game_log_)
        missing.lines.push_back(
            {0, "[" + game_log_missing(game_log_error_) + "]"});
    add_game(report, games_[state_.game], game_log_ ? *game_log_ : missing);
    std::string error;
    const auto file = save_test_report(context_.root, report, error);
    state_.log_shared = file.empty() ? kNotShared : kShared;
    if (file.empty())
        log("game report not written: " + error);
    else
        show_in_folder(file);
}

// Its folder in Windows, with the file selected.
void LauncherWindow::show_in_folder(const std::filesystem::path& file) {
    const std::wstring select = L"/select,\"" + file.wstring() + L"\"";
    ShellExecuteW(hwnd_, L"open", L"explorer.exe", select.c_str(), nullptr,
                  SW_SHOWNORMAL);
}

std::uint64_t LauncherWindow::now_ms() const {
    return now_ms_ != 0 ? now_ms_ : unix_ms_now();
}

HRESULT LauncherWindow::draw_frame() {
    target_->BeginDraw();
    target_->Clear(D2D1::ColorF(kBackground));
    hits_.clear();
    const auto area = target_->GetSize();
    page_fit_ = fit_page(area.width, area.height);
    const auto factor = page_fit_.factor;
    target_->SetTransform(D2D1::Matrix3x2F::Scale(factor, factor));
    const auto size = D2D1::SizeF(page_fit_.logical(area.width),
                                  page_fit_.logical(area.height));
    draw_space(target_.Get(), pictures_, {0, 0, size.width, size.height});
    const auto language = state_.language;
    if (disc_page_.open) {
        draw_disc(size);
        return target_->EndDraw();
    }
    // The uninstall page stands alone: no other page is offered.
    const bool uninstalling = state_.page == Page::uninstall;
    draw_rail(size.height, uninstalling);
    if (state_.page == Page::home && !state_.trials) {
        state_.native_offered = capabilities_.has("native-client");
        state_.native_chosen = effective_value(*find_option("gameplay.native"),
                                               values_, capabilities_) == "on";
        draw_home(size);
        return target_->EndDraw();
    }
    if (state_.page == Page::games && state_.game_open) {
        draw_log(size);
        return target_->EndDraw();
    }
    if (state_.page == Page::wheel) {
        draw_wheel(size);
        return target_->EndDraw();
    }
    const float left = kRailWidth + 28;
    const float right = size.width - kHelpWidth - 28;
    draw_title(page_title(state_.page).in(language), title_format_.Get(),
               {left, 22, right, 64});
    if (!uninstalling)
        draw_text(update_line(state_), small_format_.Get(),
                  {left, 64, size.width - 24, 90}, kDim);
    const auto rows = rows_of(state_);
    visible_top_ = kTop;
    visible_bottom_ = std::max(kTop + kRowHeight, size.height - kBottom);
    const float visible = visible_bottom_ - visible_top_;
    std::vector<float> heights;
    float total = 0.0f;
    float focus_top = 0.0f;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        float height = kRowHeight;
        if (rows[i].kind == RowKind::play)
            height = kPlayHeight;
        else if (rows[i].kind == RowKind::text && uninstalling)
            height = 3 * kRowHeight; // its choices stay in view below
        else if (rows[i].kind == RowKind::text && state_.trials &&
                 state_.page == Page::home)
            // The stage of a trial on one row, its welcome below in what is
            // left.
            height = i + 1 < rows.size()
                         ? kRowHeight
                         : std::max(kRowHeight, visible - total);
        else if (rows[i].kind == RowKind::text && state_.page == Page::about)
            height = 2.4f * kRowHeight; // its links stay in view below
        else if (rows[i].kind == RowKind::text)
            height = std::max(kRowHeight, visible);
        else if (rows[i].kind == RowKind::game_folder &&
                 (folder_refused_ || folder_incomplete_))
            height = 2.4f * kRowHeight;
        if (i == state_.focus)
            focus_top = total;
        heights.push_back(height);
        total += height + kRowGap;
    }
    // The focused row stays entirely visible; nothing scrolls past the end.
    if (state_.focus < heights.size()) {
        const float focus_bottom = focus_top + heights[state_.focus];
        if (focus_top < scroll_)
            scroll_ = focus_top;
        else if (focus_bottom > scroll_ + visible)
            scroll_ = focus_bottom - visible;
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, total - visible));
    target_->PushAxisAlignedClip(
        {left - 4, visible_top_ - 4, right + 4, visible_bottom_},
        D2D1_ANTIALIAS_MODE_ALIASED);
    float y = kTop - scroll_;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (y + heights[i] > visible_top_ - 4 && y < visible_bottom_)
            draw_row(rows[i], i, left, right, y, heights[i]);
        y += heights[i] + kRowGap;
    }
    if (state_.page == Page::news) {
        draw_text(
            notes_for(context_.installed_notes_en, context_.installed_notes_fr),
            body_format_.Get(),
            {left + 18, kTop + 44 - scroll_, right - 18, visible_bottom_ - 12},
            kText);
    }
    target_->PopAxisAlignedClip();
    draw_help(rows, {size.width - kHelpWidth - 8, kTop, size.width - 16,
                     visible_bottom_});
    draw_text(kHints.in(language), small_format_.Get(),
              {left, size.height - 40, size.width - 24, size.height - 12},
              kDim);
    return target_->EndDraw();
}

// An options file this version cannot read is never written over: it is
// renamed aside, and the defaults apply until the player changes a setting.
void LauncherWindow::keep_unreadable_options(const std::string& reason) {
    SYSTEMTIME now{};
    GetSystemTime(&now);
    const auto aside = options_file_.parent_path() /
                       widen(std::format("options-illisible-{:04}{:02}{:02}-"
                                         "{:02}{:02}{:02}.json",
                                         now.wYear, now.wMonth, now.wDay,
                                         now.wHour, now.wMinute, now.wSecond));
    const bool moved = MoveFileExW(options_file_.c_str(), aside.c_str(),
                                   MOVEFILE_WRITE_THROUGH) != FALSE;
    if (context_.updater.log != nullptr)
        context_.updater.log->line(
            "options unreadable (" + reason + "): " +
            (moved ? "kept as " + narrow(aside.filename().wstring())
                   : std::string("left in place, not saved")));
    options_writable_ = moved;
}

// Another program holds the file, or keeps it closed to us: it may read well
// later. Anything else (too large, a link) never would.
bool held_by_another(const std::filesystem::path& file) {
    const HANDLE handle = CreateFileW(
        file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
        return false;
    }
    const auto failure = GetLastError();
    return failure == ERROR_SHARING_VIOLATION ||
           failure == ERROR_LOCK_VIOLATION || failure == ERROR_ACCESS_DENIED;
}

// Options held at the opening, read again before they are changed or played
// with: the defaults shown until then never replace them.
void LauncherWindow::read_held_options() {
    if (!options_unread_)
        return;
    std::string text;
    std::string error;
    if (!read_small_file(options_file_, 64 * 1024, text, error))
        return;
    options_unread_ = false;
    options_writable_ = true;
    std::string unreadable;
    values_ = OptionValues::read(text, unreadable);
    if (!unreadable.empty())
        keep_unreadable_options(unreadable);
    log("options read again");
}

bool LauncherWindow::save_options() {
    if (!options_writable_)
        return false;
    std::string error;
    if (write_file_atomically(options_file_, values_.write(), error))
        return true;
    if (context_.updater.log != nullptr)
        context_.updater.log->line("options not saved: " + error);
    return false;
}

// What the player changed over the game (F10) becomes the launcher's values:
// read once, when no session runs.
void LauncherWindow::take_game_choices() {
    const auto file = context_.root / L"joueur" / L"reglages-en-jeu.txt";
    if (!options_writable_ || !is_plain_file(file))
        return;
    std::string text;
    std::string error;
    if (!read_small_file(file, 4096, text, error)) {
        log("in-game settings not read: " + error);
        return;
    }
    if (values_.take_game_choices(text) != 0 && !save_options())
        return; // kept for the next time
    DeleteFileW(file.c_str());
}

// The notes of the installed version follow the language; those of an offered
// update come with the next check.
void LauncherWindow::refresh_refusal() {
    const auto language = state_.language;
    play_reason_en_ = std::string(translated(
                          language, preparation_refused_ ? "Game setup stopped."
                                                         : "Cannot play.")) +
                      " " + player_refusal_en(refusal_code_, language);
    if (preparation_refused_ && refusal_code_ == "game-not-supported" &&
        state_.can_install_disc)
        play_reason_en_ +=
            " " + std::string(translated(language,
                                         "Repair from your copy in Gameplay."));
}

void LauncherWindow::change_language(Language language) {
    const auto shown =
        notes_for(context_.installed_notes_en, context_.installed_notes_fr);
    state_.language = language;
    if (shown_report_) {
        const auto status = renderer_code_;
        show_last_session(*shown_report_);
        renderer_code_ = status;
    }
    renderer_fr_ = renderer_status(renderer_code_, true);
    renderer_en_ = renderer_status(renderer_code_, false, language);
    if (!state_.play_reason.fr.empty() &&
        state_.play_reason.fr.data() == play_reason_fr_.data() &&
        !state_.trials) {
        refresh_refusal();
        state_.play_reason = {play_reason_fr_, play_reason_en_};
    }
    for (std::size_t i = 0; i < games_.size() && i < state_.games.size(); ++i)
        state_.games[i].en =
            game_title(games_[i], utc_offset_, false, language);
    measure_screen();
    if (!state_.game_folder.en.empty() && !folder_refused_)
        show_game_folder();
    if (state_.update.notes == shown)
        state_.update.notes =
            notes_for(context_.installed_notes_en, context_.installed_notes_fr);
}

void LauncherWindow::carry_out(const Effect& effect) {
    switch (effect.kind) {
    case EffectKind::option_changed:
        if (options_unread_) {
            read_held_options();
            if (!options_unread_)
                values_.set(effect.option_id, effect.value);
        }
        save_options();
        if (effect.option_id == "display.direct" && !state_.game_running &&
            capabilities_.has("direct-auto")) {
            std::string error;
            const auto dir = context_.root / L"etat";
            const bool retry = effect.value == "auto";
            const bool saved =
                ensure_plain_directory(dir, error) &&
                write_file_atomically(dir / L"direct-retry",
                                      retry ? "retry-v1" : "cancel", error);
            const auto status = !saved ? "state" : retry ? "retry" : "";
            renderer_code_ = status;
            renderer_fr_ = renderer_status(status, true);
            renderer_en_ = renderer_status(status, false, state_.language);
        }
        if (effect.option_id == "launcher.language")
            change_language(choose_language(effect.value, user_languages()));
        if (effect.option_id == "launcher.install_updates") {
            automatic_updates_ = effect.value == "automatic";
            state_.ask_before_update = !automatic_updates_;
        }
        // The Discord status off: cleared at once; on again: shown from the
        // next tick of a session under way.
        if (effect.option_id == "launcher.discord_status") {
            if (effect.value != "on")
                presence_.stop();
            presence_tried_ = false;
        }
        break;
    case EffectKind::check_updates:
        start_update(false);
        break;
    case EffectKind::apply_update:
        start_update(true);
        break;
    case EffectKind::open_logs: {
        const auto folder = log_folder(context_.root);
        ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    }
    case EffectKind::make_test_report: {
        std::string error;
        const auto file = save_test_report(
            context_.root,
            gather_test_report(context_.root, to_string(context_.installed),
                               values_, state_.game_running),
            error);
        state_.test_report = file.empty() ? kTestReportFailed : kTestReportMade;
        if (file.empty()) {
            log("test report not written: " + error);
            break;
        }
        show_in_folder(file);
        break;
    }
    case EffectKind::start_wheel:
    case EffectKind::suggest_wheel:
    case EffectKind::manual_wheel:
        wheel_not_kept_ = false;
        wheel_.start(effect.kind == EffectKind::suggest_wheel,
                     effect.kind == EffectKind::manual_wheel);
        state_.wheel_running = wheel_.assistant() != nullptr;
        poll_wheel(); // the buttons of the new step, before they are drawn
        break;
    case EffectKind::skip_wheel:
        wheel_.skip();
        poll_wheel(); // may have been the last step
        break;
    case EffectKind::back_wheel:
        wheel_.back();
        poll_wheel();
        break;
    case EffectKind::stop_wheel:
        wheel_.stop();
        state_.wheel_running = false;
        break;
    case EffectKind::force_wheel:
        if (std::string error; !wheel_.set_force(state_.wheel_force, error)) {
            wheel_not_kept_ = true;
            log("wheel strength not saved: " + error);
        }
        break;
    case EffectKind::forget_wheel:
        if (std::string error; !wheel_.forget(error))
            log("wheel setup not removed: " + error);
        state_.wheel_ready = wheel_.setup().has_value();
        break;
    case EffectKind::open_game:
        open_game();
        break;
    case EffectKind::filter_log:
        filter_log();
        break;
    case EffectKind::share_game:
        share_game();
        break;
    case EffectKind::open_game_folder:
        if (state_.game < games_.size()) {
            const auto folder =
                session_folder(context_.root) / widen(games_[state_.game].name);
            ShellExecuteW(hwnd_, L"explore", folder.c_str(), nullptr, nullptr,
                          SW_SHOWNORMAL);
        }
        break;
    case EffectKind::open_community:
        ShellExecuteW(hwnd_, L"open", kCommunityPage, nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case EffectKind::open_source_code:
        ShellExecuteW(hwnd_, L"open", kSourcePage, nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case EffectKind::quit:
        if (hwnd_ != nullptr)
            DestroyWindow(hwnd_);
        break;
    case EffectKind::play:
        start_session();
        break;
    case EffectKind::uninstall:
        start_uninstall();
        break;
    case EffectKind::install_disc:
        if (!state_.can_install_disc || state_.preparing ||
            state_.game_running || closing_ || updating_ ||
            player_worker_.joinable() || worker_.joinable() ||
            prepare_worker_.joinable() || disc_worker_.joinable() ||
            path_exists(context_.root / L"installation.json"))
            break;
        hits_.clear();
        disc_page_ = {};
        disc_page_.open = true;
        disc_page_.select_language(
            state_.language,
            values_.stored(*find_option("gameplay.language")).value_or(""));
        disc_page_.request.launcher = context_.root;
        begin_discovery();
        break;
    case EffectKind::choose_game_folder:
        if (const auto chosen = ask_game_folder()) {
            // The new folder's languages: read again, the folder kept.
            find_local_choices();
            log("game folder chosen: " + narrow(chosen->wstring()));
        }
        break;
    case EffectKind::none:
        break;
    }
}

void LauncherWindow::draw_disc(D2D1_SIZE_F size) {
    const auto& page = disc_page_;
    // One column in the middle, the mark of the project above it.
    const auto width = std::min(size.width - 84.0f, 980.0f);
    const auto left = (size.width - width) / 2, right = left + width;
    draw_mark(target_.Get(), {left, 23, left + 48, 71});
    draw_text("PROJECT O\xCA\xBB"
              "AHU",
              kicker_format_.Get(), {left + 58, 23, right, 43}, kAccent);
    draw_title(
        page.first_install
            ? (std::string(
                  Text{"Installer Project Oʻahu", "Install Project Oʻahu"}.in(
                      page.locale)))
            : std::string(Text{"Installer le jeu depuis ma copie",
                               "Install the game from my copy"}
                              .in(page.locale)),
        title_format_.Get(), {left + 58, 37, right, 78});
    const bool running = page.view == DiscPage::View::running;
    draw_text(page.hint(), body_format_.Get(),
              {left, 92, right, running ? 135.0f : 158.0f},
              page.message.empty() ? kDim : kTroubleText);
    constexpr auto visible = DiscPage::page_rows;
    const auto first = page.cursor / visible * visible;
    const auto rows = page.rows(first, visible);
    const auto stride = std::min(66.0f, (size.height - 230.0f) / 7.0f);
    if (running) {
        panel({left, 138, right, 146}, kPanel, 4);
        const auto pct = static_cast<float>(page.progress % 101) / 100.0f;
        if (pct > 0)
            panel({left, 138, left + std::max(8.0f, width * pct), 146}, kAccent,
                  4);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const auto y = 170 + stride * static_cast<float>(i);
        const D2D1_RECT_F rect{left, y, right, y + stride - 8};
        const bool focused = first + i == page.cursor;
        const bool play = row.primary && row.enabled;
        panel(rect, play ? kPlayFill : focused ? kFocusFill : kPanel, kRound);
        if (focused)
            ring(rect, play ? kText : kAccent, 2, kRound);
        const auto middle = (rect.top + rect.bottom) / 2;
        const auto tint = row.enabled ? kText : kGreyed;
        if (row.primary) {
            draw_text(row.label, play_format_.Get(), rect, tint);
        } else {
            draw_text(row.icon, icon_format_.Get(),
                      {left + 20, middle - 9, left + 46, middle + 12},
                      focused ? kAccent : kDim);
            const auto split = row.value.empty() ? right - 20 : left + 380;
            draw_text(row.label, label_format_.Get(),
                      {left + 56, middle - 11, split, middle + 14}, tint);
            draw_text(row.choice ? "\u2039   " + row.value + "   \u203A"
                                 : row.value,
                      right_format_.Get(),
                      {split + 12, middle - 10, right - 20, middle + 12},
                      focused ? kText : kDim);
        }
        hits_.push_back({rect, HitKind::row, first + i});
    }
    const auto help = std::string(
        Text{"A / Entrée   Choisir       B / Échap   Retour       LB / RB   "
             "Page",
             "A / Enter   Select       B / Esc   Back       LB / RB   Page"}
            .in(page.locale));
    draw_text(help, small_format_.Get(),
              {left, size.height - 50, right - 110, size.height - 10}, kDim);
    draw_text(std::format("{} / {}", page.cursor + 1, page.count()),
              small_format_.Get(),
              {right - 100, size.height - 50, right, size.height - 10}, kDim);
}
void LauncherWindow::begin_discovery() {
    disc_cancel_ = false;
    disc_done_ = false;
    disc_progress_ = 0;
    disc_page_.view = DiscPage::View::searching;
    disc_page_.cursor = 0;
    suggested_extraction_.clear();
    discovery_ = {};
    try {
        disc_worker_ = std::thread([this, root = disc_page_.request.launcher] {
            try {
                discovery_ = disc::discover(root, disc_cancel_);
                preview_ = {};
                if (!discovery_.choices.empty()) {
                    const auto& source = discovery_.choices.front().source;
                    if (source != source.root_path() &&
                        is_plain_directory(source))
                        preview_ = disc::preview_copy(source, disc_cancel_);
                }
                if (!disc_cancel_) {
                    suggested_extraction_ = disc::suggest_extraction(root);
                }
            } catch (...) {
                discovery_ = {};
            }
            disc_done_ = true;
        });
    } catch (const std::exception&) {
        disc_page_.discovered({});
    }
}

void LauncherWindow::poll_disc() {
    if (!disc_worker_.joinable())
        return;
    if (disc_done_.load()) {
        disc_worker_.join();
        hits_.clear();
        if (close_after_disc_) {
            DestroyWindow(hwnd_);
            return;
        }
        auto& page = disc_page_;
        if (page.checking_copy) {
            page.previewed(disc_cancel_ ? disc::CopyPreview{} : preview_);
        } else if (page.view == DiscPage::View::searching) {
            if (!disc_cancel_ && !suggested_extraction_.empty()) {
                page.request.destination = suggested_extraction_;
                page.proposed_destination = true;
            }
            page.discovered(disc_cancel_ ? disc::Discovery{{}, {}, true}
                                         : std::move(discovery_));
            if (page.first_install)
                page.choose_root(page.request.launcher);
            if (!page.request.source.empty() &&
                page.request.source != page.request.source.root_path() &&
                is_plain_directory(page.request.source))
                page.previewed(preview_);
        } else {
            page.finish(disc_result_);
            if (page.automatic && !disc_cancel_ &&
                page.view == DiscPage::View::finished) {
                disc_input(Input::activate);
                return;
            }
        }
        invalidate();
    } else if (const auto progress = disc_progress_.load();
               progress != disc_page_.progress) {
        disc_page_.progress = progress;
        invalidate();
    }
}

void LauncherWindow::disc_input(Input value) {
    auto& page = disc_page_;
    hits_.clear();
    const auto action = page.input(value);
    if (page.first_install) {
        if (!page.open) {
            DestroyWindow(hwnd_);
            return;
        }
        if (action == DiscPage::Action::prepare) {
            first_choice_ = page.request;
            first_choice_->source = page.installed;
            DestroyWindow(hwnd_);
            return;
        }
    }
    if (action == DiscPage::Action::preview) {
        disc_done_ = false;
        disc_cancel_ = false;
        page.cursor = 0;
        try {
            disc_worker_ = std::thread([this, source = page.request.source] {
                preview_ = disc::preview_copy(source, disc_cancel_);
                disc_done_ = true;
            });
        } catch (...) {
            page.previewed({});
        }
    } else if (action == DiscPage::Action::install) {
        if (game_folder_)
            page.request.known_game = *game_folder_;
        page.request.create_destination = page.proposed_destination;
        disc_done_ = false;
        disc_cancel_ = false;
        disc_progress_ = 0;
        try {
            disc_worker_ = std::thread([this, request = page.request] {
                try {
                    auto port = disc::windows_port();
                    disc_result_ = disc::install(
                        *port, request, disc_cancel_, [this](disc::Progress p) {
                            disc_progress_ =
                                static_cast<unsigned>(p.step) * 101u +
                                p.percent;
                        });
                } catch (...) {
                    disc_result_ = {disc::Issue::write};
                }
                disc_done_ = true;
            });
        } catch (const std::exception&) {
            page.finish({disc::Issue::write});
        }
    } else if (action == DiscPage::Action::cancel) {
        disc_cancel_ = true;
    } else if (action == DiscPage::Action::prepare) {
        std::string error;
        auto options = values_;
        if (state_.game_running || !state_.can_install_disc ||
            path_exists(context_.root / L"installation.json") ||
            !holds_audited_game(page.installed) || !options_writable_ ||
            !options.set("gameplay.language",
                         disc::languages[page.language].code) ||
            !keep_game_folder(context_.root, page.installed, true, error) ||
            !write_file_atomically(options_file_, options.write(), error)) {
            page.message =
                std::string(Text{"Préparation impossible. Vérifiez le "
                                 "dossier du jeu et les droits du lanceur.",
                                 "Cannot prepare. Check the game folder "
                                 "and launcher permissions."}
                                .in(page.locale));
        } else {
            values_ = std::move(options);
            game_folder_ = page.installed;
            game_folder_source_ = GameFolderSource::chosen;
            show_game_folder();
            read_game_languages();
            ask_game_folder_next_ = false;
            page.open = false;
            state_.page = Page::home;
            state_.rail_focus = false;
            state_.focus = 0;
            start_prepare();
        }
    }
    invalidate();
}

void LauncherWindow::input(Input value) {
    if (disc_page_.open) {
        disc_input(value);
        return;
    }
    carry_out(handle_input(state_, value, values_, capabilities_));
    follow_games_page();
    invalidate();
}

void LauncherWindow::click(float x, float y) {
    if (disc_page_.open) {
        for (const auto hit : hits_) {
            if (hit.kind == HitKind::row && contains(hit.rect, x, y) &&
                hit.index < disc_page_.count()) {
                disc_page_.cursor = hit.index;
                disc_input(Input::activate);
                return;
            }
        }
        return;
    }
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (!contains(it->rect, x, y))
            continue;
        switch (it->kind) {
        case HitKind::page:
            state_.page = kPages[it->index];
            state_.focus = 0;
            state_.rail_focus = false;
            state_.game_open = false;
            follow_games_page();
            invalidate();
            return;
        case HitKind::row: {
            // A click on an option shows its explanation; only the arrows
            // change it. The home page has neither: a click changes it.
            state_.rail_focus = false;
            state_.focus = it->index;
            const auto rows = rows_of(state_);
            if (it->index < rows.size() && state_.page != Page::home &&
                rows[it->index].kind == RowKind::option)
                invalidate();
            else
                input(Input::activate);
            return;
        }
        case HitKind::community:
            carry_out({EffectKind::open_community, {}, {}});
            return;
        case HitKind::source_code:
            carry_out({EffectKind::open_source_code, {}, {}});
            return;
        case HitKind::discord_status: {
            const auto* status = find_option("launcher.discord_status");
            const std::string value = presence_wanted() ? "off" : "on";
            if (status != nullptr && values_.set(status->id, value))
                carry_out({EffectKind::option_changed, status->id, value});
            invalidate();
            return;
        }
        case HitKind::retry_direct:
            state_.rail_focus = false;
            state_.focus = it->index;
            input(Input::activate);
            return;
        case HitKind::previous_choice:
        case HitKind::next_choice:
            state_.rail_focus = false;
            state_.focus = it->index;
            carry_out(step_option(state_,
                                  it->kind == HitKind::next_choice ? 1 : -1,
                                  values_, capabilities_));
            invalidate();
            return;
        }
    }
}

void LauncherWindow::start_update(bool apply) {
    if (disc_page_.open)
        return;
    if (worker_.joinable() || closing_)
        return;
    // Never during a game or while the player prepares the game: the
    // updates are looked for once it ends.
    if (state_.game_running || state_.preparing) {
        updates_after_session_ = true;
        return;
    }
    updating_ = true;
    // The explanation of a rollback stays on screen during the check.
    if (state_.update.phase != UpdatePhase::rolled_back)
        state_.update.phase = UpdatePhase::checking;
    invalidate();
    const bool automatic = automatic_updates_;
    worker_ = std::thread([this, apply, automatic] {
        const auto started_at = GetTickCount64();
        CheckOutcome check;
        std::optional<ApplyOutcome> applied;
        try {
            check = check_for_update(context_.updater);
            const bool offered =
                check.status == CheckStatus::update_available ||
                check.status == CheckStatus::revoked_downgrade;
            // A game started meanwhile, from here or elsewhere, holds the
            // update back.
            if (offered && (apply || automatic) && wait_until_confirmed() &&
                !session_running(context_.root)) {
                {
                    const std::lock_guard lock(mutex_);
                    check_result_ = check;
                }
                PostMessageW(hwnd_, kUpdateDownloading, 0, 0);
                applied = apply_update(context_.updater, check);
            }
        } catch (const std::exception& error) {
            check.status = CheckStatus::local_error;
            check.detail = error.what();
            if (applied)
                applied->status = ApplyStatus::local_error;
            if (context_.updater.log != nullptr)
                context_.updater.log->line(std::string("update stopped: ") +
                                           error.what());
        }
        {
            const std::lock_guard lock(mutex_);
            const bool network =
                check.status == CheckStatus::network_error ||
                (applied && applied->status == ApplyStatus::network_error);
            const bool ok =
                !network && check.status != CheckStatus::local_error &&
                check.status != CheckStatus::refused &&
                (!applied || applied->status == ApplyStatus::applied ||
                 applied->status == ApplyStatus::nothing_to_apply);
            report_stage(context_.updater.log, "update", ok, started_at);
            if (!ok && context_.updater.log) {
                const auto& reason = applied ? applied->detail : check.detail;
                if (classified_failure(reason).starts_with("OAHU-AV"))
                    context_.updater.log->line("update not applied: " + reason);
                else
                    context_.updater.log->line(
                        network ? "OAHU-C1 update failed"
                                : "OAHU-C2 update not applied");
            }
            check_result_ = std::move(check);
            apply_result_ = std::move(applied);
        }
        PostMessageW(hwnd_, kUpdateDone, 0, 0);
    });
}

// No update is applied while the installed version is on trial: the
// bootstrap confirms it once this window has written its health file, a few
// seconds after opening. Runs on the update worker.
bool LauncherWindow::wait_until_confirmed() {
    for (int attempt = 0; attempt < 240 && !closing_; ++attempt) {
        InstallState state;
        std::string error;
        if (load_state(context_.root, state, error) &&
            state.state == SlotState::confirmed)
            return true;
        Sleep(500);
    }
    return false;
}

void LauncherWindow::finish_update() {
    if (worker_.joinable())
        worker_.join();
    updating_ = false;
    std::optional<CheckOutcome> check;
    std::optional<ApplyOutcome> applied;
    {
        const std::lock_guard lock(mutex_);
        check = std::move(check_result_);
        applied = std::move(apply_result_);
        check_result_.reset();
        apply_result_.reset();
    }
    if (!check)
        return;
    const auto& reason = applied ? applied->detail : check->detail;
    if (!closing_ && classified_failure(reason).starts_with("OAHU-AV"))
        report_dialog(widen(local_format(state_.language,
                                         "Update failed: version {} kept",
                                         to_string(context_.installed))),
                      state_.language, reason, context_.root);
    auto& update = state_.update;
    // Only a release on offer replaces the version and notes shown: never a
    // refused, older or current one.
    const bool offered = check->status == CheckStatus::update_available ||
                         check->status == CheckStatus::revoked_downgrade;
    if (check->manifest && offered) {
        update.available = to_string(check->manifest->version);
        update.notes =
            notes_for(check->manifest->notes_en, check->manifest->notes_fr);
    }
    switch (check->status) {
    case CheckStatus::update_available:
    case CheckStatus::revoked_downgrade:
        update.phase = UpdatePhase::available;
        break;
    case CheckStatus::network_error:
        update.phase = UpdatePhase::offline;
        break;
    case CheckStatus::refused:
        update.phase = UpdatePhase::refused;
        break;
    case CheckStatus::local_error:
        update.phase = UpdatePhase::failed;
        break;
    case CheckStatus::up_to_date:
    case CheckStatus::refused_previously:
    case CheckStatus::older_ignored:
        // After a rollback, the explanation stays until a newer release.
        update.phase = context_.rolled_back_from ? UpdatePhase::rolled_back
                                                 : UpdatePhase::up_to_date;
        break;
    }
    if (applied) {
        switch (applied->status) {
        case ApplyStatus::applied:
            update.phase = UpdatePhase::applied;
            restart_after_close_ = true;
            SetTimer(hwnd_, kRestartTimer, 1500, nullptr);
            break;
        case ApplyStatus::nothing_to_apply:
            update.phase = UpdatePhase::up_to_date;
            break;
        case ApplyStatus::network_error:
            update.phase = UpdatePhase::offline;
            break;
        case ApplyStatus::refused:
            update.phase = UpdatePhase::refused;
            break;
        case ApplyStatus::local_error:
            update.phase = UpdatePhase::failed;
            break;
        case ApplyStatus::cancelled:
            update.phase = UpdatePhase::cancelled;
            break;
        }
    }
    invalidate();
    // Play pressed during the update: the session starts now, unless the
    // launcher restarts into a new version.
    if (play_after_update_ && !restart_after_close_)
        start_session();
}

// The player program of the installed version says whether a session can
// start, and with which capabilities of the mod. Runs in the background and
// stops when the window closes.
void LauncherWindow::start_player_check() {
    if (disc_page_.open)
        return;
    if (player_worker_.joinable() || closing_)
        return;
    const auto root = context_.root;
    const auto folder = version_folder(context_.root, context_.installed);
    player_worker_ = std::thread([this, root, folder] {
        PlayerCheck checked;
        try {
            checked = check_player(root, folder, false, 60000, &closing_);
        } catch (const std::exception& error) {
            checked.reason = "player-not-started";
            checked.message = error.what();
        }
        {
            const std::lock_guard lock(mutex_);
            player_result_ = std::move(checked);
        }
        PostMessageW(hwnd_, kPlayerChecked, 0, 0);
    });
}

void LauncherWindow::finish_player_check() {
    if (player_worker_.joinable())
        player_worker_.join();
    std::optional<PlayerCheck> checked;
    {
        const std::lock_guard lock(mutex_);
        checked = std::move(player_result_);
        player_result_.reset();
    }
    if (!checked || checked->reason == "cancelled")
        return;
    player_retry_ = false;
    if (!checked->can_play &&
        !antivirus_notice(state_.language, checked->message).empty()) {
        if (checked->reason == "player-not-started")
            checked->code = classified_failure(checked->message);
        if (context_.updater.log)
            context_.updater.log->line("player check rejected: " +
                                       checked->message);
        report_dialog(widen(kPlayNotStarted.in(state_.language)),
                      state_.language, checked->message, context_.root);
    }
    capabilities_.names = checked->capabilities;
    declare_launcher_capabilities();
    state_.play_available = checked->can_play;
    state_.can_install_disc = false;
    state_.prepare_needed = false;
    switch (play_gate(checked->can_play, checked->reason, checked->code)) {
    case PlayGate::play:
        state_.play_reason = {};
        break;
    case PlayGate::prepare:
        state_.can_install_disc =
            !path_exists(context_.root / L"installation.json");
        // The game copy and the profile come first: Play prepares them.
        state_.prepare_needed = true;
        state_.play_available = true;
        state_.play_reason = {};
        break;
    case PlayGate::repair:
        // The copy of the game is to be made again: Play makes it again.
        state_.prepare_needed = true;
        state_.play_available = true;
        state_.play_reason = kCopyToRedo;
        break;
    case PlayGate::no_player:
        // This release carries no player mode yet.
        state_.play_reason = context_.play_reason;
        break;
    case PlayGate::without_play:
        state_.play_reason = kPlayerWithoutPlay;
        break;
    case PlayGate::refused:
        // Keep the original French and explain the code in English.
        play_reason_fr_ = "Jouer n'est pas possible : " + checked->message;
        refusal_code_ = checked->code;
        preparation_refused_ = false;
        refresh_refusal();
        state_.play_reason = {play_reason_fr_, play_reason_en_};
        break;
    case PlayGate::retry:
        // Busy, not answering, no report: asked again when the player
        // comes back to the launcher.
        state_.play_reason = kPlayerNotAnswering;
        player_retry_ = true;
        break;
    }
    if (!checked->can_play && context_.updater.log != nullptr)
        context_.updater.log->line("player check: " + checked->reason + " " +
                                   checked->code + " " + checked->message);
    invalidate();
}


void LauncherWindow::log(std::string_view text) const {
    if (context_.updater.log != nullptr)
        context_.updater.log->line(text);
}

bool LauncherWindow::presence_wanted() const {
    const auto* status = find_option("launcher.discord_status");
    return !kDiscordApplicationId.empty() && status != nullptr &&
           values_.value(*status) == "on";
}

presence::Language LauncherWindow::status_language() const {
    return presence_language(values_.value(*find_option("launcher.language")),
                             user_languages());
}

void LauncherWindow::start_presence(const GameProcess& game,
                                    const std::filesystem::path& documents) {
    if (presence_.started() || !presence_wanted())
        return;
    PresenceSession::Settings settings;
    settings.client_id = std::string(kDiscordApplicationId);
    settings.game = game;
    settings.state_file = documents / widen(kGameStateFileName);
    settings.language = status_language();
    settings.start_ms = session_start_ms_;
    const Logger* logger = context_.updater.log;
    if (presence_.start(std::move(settings), [logger](std::string_view line) {
            if (logger != nullptr)
                logger->line(line);
        }))
        log("presence: following the game process " + std::to_string(game.pid));
}

// The Discord status is offered only by a build that has its application.
void LauncherWindow::declare_launcher_capabilities() {
    if (!kDiscordApplicationId.empty() &&
        !capabilities_.has(kDiscordCapability))
        capabilities_.names.emplace_back(kDiscordCapability);
}

OptionValues LauncherWindow::session_values() {
    auto options = values_;
    const auto* setting = find_option("controls.wheel");
    if (!wheel_.setup() || !setting || !capabilities_.has("wheel") ||
        options.value(*setting) == "off")
        return options;
    for (const auto& key : wheel_.setup()->devices) {
        if (key.bus != input::wheel::DeviceKey::Bus::xbox_manual)
            continue;
        // A slot gives no serial number. Never reserve an ordinary controller
        // on the strength of the previous session alone.
        const auto text =
            widen(local_format(state_.language,
                               "Is the wheel still on XInput slot {}? Choose "
                               "No to play without the wheel.",
                               unsigned(key.rank) + 1));
        if (MessageBoxW(hwnd_, text.c_str(), kTitle,
                        MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) {
            options.set("controls.wheel", "off");
            break;
        }
    }
    return options;
}

// Starts a session with the options shown. Never during an update.
void LauncherWindow::start_session() {
    if (disc_page_.open)
        return;
    if (preparing_shaders_ || closing_ || state_.game_running ||
        state_.preparing || !state_.play_available)
        return;
    if (updating_) {
        play_after_update_ = true; // "Updating, then playing"
        invalidate();
        return;
    }
    play_after_update_ = false;
    if (state_.prepare_needed) {
        start_prepare();
        return;
    }
    std::string error;
    // A session that ended while the launcher was closed: its options become
    // the last launch's if it ended normally. The player answered its check
    // since; a session still running keeps them, and Play waits for it,
    // never writing over what it holds.
    if (settle_launches(true) == LaunchSettled::waiting) {
        state_.play_reason = kSessionStillRunning;
        invalidate();
        return;
    }
    read_held_options();
    // The screen as it is now.
    measure_screen();
    preparing_shaders_ = true;
    const auto selected = session_values();
    const auto options =
        write_play_options(context_.root, Target::retail_166a, selected,
                           capabilities_, error, hwnd_);
    preparing_shaders_ = false;
    if (closing_ || !IsWindow(hwnd_)) {
        return;
    }
    const auto* close_on_play = find_option("launcher.close_on_play");
    const bool close =
        values_.value(*close_on_play) == "on" &&
        option_state(*close_on_play, Target::retail_166a, capabilities_)
            .enabled;
    const auto started_at = GetTickCount64();
    player_retry_ = false;
    verification_error_.clear();
    verification_done_ = false;
    if (options) {
        state_.preparing = true;
        state_.play_available = false;
        invalidate();
        try {
            verify_worker_ = std::thread([this, window = hwnd_] {
                try {
                    LaunchReads sharing(context_.updater.log);
                    const auto ready = verify_version_folder(
                        context_.updater, context_.installed,
                        context_.installed_sequence);
                    if (!ready.ok)
                        verification_error_ = "folder: " + ready.detail;
                } catch (...) {
                    verification_error_ = "folder: verification failed";
                }
                verification_done_ = true;
                PostMessageW(window, kPlayVerified, 0, 0);
            });
        } catch (...) {
            state_.preparing = false;
            verification_error_ = "folder: cannot start verification";
        }
    }
    pending_play_ = [this, selected, options, close, started_at,
                     error]() mutable {
        PlayStart started;
        if (!options)
            started.error = error;
        else if (!verification_error_.empty())
            started.error = verification_error_;
        else
            started =
                start_play(context_.root,
                           version_folder(context_.root, context_.installed),
                           *options, false);
        report_stage(context_.updater.log, "start", bool(started.process),
                     started_at);
        if (!started.process) {
            if (context_.updater.log != nullptr)
                context_.updater.log->line("session not started: " +
                                           started.error);
            if (started.error.starts_with("folder:") ||
                !antivirus_notice(state_.language, started.error).empty())
                report_dialog(widen(kPlayNotStarted.in(state_.language)),
                              state_.language, started.error, context_.root);
            state_.play_available = false;
            state_.play_reason = kPlayNotStarted;
            player_retry_ =
                antivirus_notice(state_.language, started.error).empty();
            invalidate();
            return;
        }
        if (context_.updater.log != nullptr)
            context_.updater.log->line("session started, report " +
                                       narrow(started.report.wstring()));
        // The options of this launch: the next one counts its changes from them
        // once this session ended normally.
        const auto retained =
            retained_options(Target::retail_166a, selected, capabilities_);
        if (!hold_launched_options(context_.root, Target::retail_166a, *options,
                                   retained, started.report, error) &&
            context_.updater.log != nullptr)
            context_.updater.log->line("launched options not held: " + error);
        if (close) {
            // The window goes as it always did; the launcher stays without it
            // until the session ends, for the games of the home page and the
            // Discord presence, then closes.
            ShowWindow(hwnd_, SW_HIDE);
            close_after_session_ = true;
            log("window closed: the launcher follows the session");
        }
        session_process_ = static_cast<HANDLE>(started.process->process);
        session_report_ = started.report;
        expect_live_ = expects_live_session(selected, capabilities_);
        session_start_ms_ = unix_ms_now();
        presence_missing_said_ = false;
        session_tick_ = GetTickCount64();
        live_pid_ = 0;
        live_state_.reset();
        live_game_folder_.clear();
        presence_tried_ = false;
        state_.game_running = true;
        SetTimer(hwnd_, kSessionTimer, 1000, nullptr);
        invalidate();
    };
    if (!verify_worker_.joinable())
        SendMessageW(hwnd_, kPlayVerified, 0, 0);
}

// The gameplay page, on the row that says what is wrong with the folder and
// lets the player choose again.
void LauncherWindow::show_game_folder_row() {
    state_.page = Page::gameplay;
    const auto rows = rows_of(state_);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].kind == RowKind::game_folder)
            state_.focus = i;
    }
    state_.rail_focus = false;
    invalidate();
}

// The player mode prepares the game copy and the profile, with its own
// progress window; the launcher waits, then asks the player again.
void LauncherWindow::start_prepare() {
    if (prepare_worker_.joinable() || closing_)
        return;
    // The game folder, asked first when the launcher knows none, or when the
    // player mode refused the one it was given: the player mode then copies
    // it without its own question. Cancelled, the player mode asks
    // itself, as before.
    std::optional<std::filesystem::path> game = game_folder_;
    if (!game_folder_ || ask_game_folder_next_) {
        if (ask_game_folder()) {
            find_local_choices();
            game = game_folder_;
            if (folder_incomplete_) {
                // Read once before the long copy; the next Play goes on.
                ask_game_folder_next_ = false;
                show_game_folder_row();
                return;
            }
        } else if (folder_refused_) {
            // Asking once more without a word would leave the player guessing.
            show_game_folder_row();
            return;
        } else if (ask_game_folder_next_) {
            game.reset();
        }
        ask_game_folder_next_ = false;
    }
    prepared_with_ = game;
    state_.preparing = true;
    state_.play_available = false;
    state_.play_reason = {}; // no earlier reason under the running button
    invalidate();
    const auto root = context_.root;
    const auto folder = version_folder(context_.root, context_.installed);
    const auto places = context_.places;
    const auto version = to_string(context_.installed);
    prepare_worker_ = std::thread([this, root, folder, places, version, game] {
        const auto started_at = GetTickCount64();
        PlayerReport report;
        try {
            report = prepare_game(root, folder, false, &closing_, game);
            // The Windows entry tells the size of the new game copy.
            std::string ignored;
            if (report.result == "ok" && places)
                refresh_uninstall_entry(*places, root, version, true, ignored);
        } catch (const std::exception& error) {
            report.result = "refused";
            report.code = "player-not-started";
            report.message = error.what();
        }
        {
            const std::lock_guard lock(mutex_);
            report_stage(context_.updater.log, "prepare", report.result == "ok",
                         started_at);
            prepare_result_ = std::move(report);
        }
        PostMessageW(hwnd_, kPrepared, 0, 0);
    });
}

void LauncherWindow::finish_prepare() {
    if (prepare_worker_.joinable())
        prepare_worker_.join();
    std::optional<PlayerReport> report;
    {
        const std::lock_guard lock(mutex_);
        report = std::move(prepare_result_);
        prepare_result_.reset();
    }
    state_.preparing = false;
    const auto given = std::exchange(prepared_with_, std::nullopt);
    // The launcher closing stopped the wait: nothing more to show.
    if (!report || closing_)
        return;
    // The folder given refused: no longer kept, asked at the next Play.
    if (report->result == "refused" && given) {
        std::string error;
        if (!forget_game_folder(context_.root, error))
            log("game folder not forgotten: " + error);
        ask_game_folder_next_ = true;
        log("game folder refused by the player mode: " +
            narrow(given->wstring()));
    }
    const auto end = prepare_end(report->result);
    if (end == PrepareEnd::check_again) {
        state_.prepare_needed = false;
        state_.can_install_disc = false;
        state_.play_reason = kChecking;
        // The new copy of the game: its languages are read again.
        find_local_choices();
        start_player_check();
    } else if (end == PrepareEnd::offer_again) {
        // Closed in the player's own window: Play offers it again.
        state_.play_available = true;
        state_.play_reason = kPrepareCancelled;
        if (context_.updater.log != nullptr)
            context_.updater.log->line("game preparation cancelled by the "
                                       "player: " +
                                       report->code);
    } else {
        // Play offers the preparation again, with what went wrong.
        state_.play_available = true;
        const auto& code = report->code;
        const std::string why =
            code == "game-not-supported"
                ? "le programme de cette copie diffère de l’original requis, "
                  "Test Drive Unlimited PC 1.66 A"
            : !report->message.empty()     ? report->message
            : code == "player-missing"     ? "le mode joueur manque"
            : code == "player-not-started" ? "le mode joueur n'a pas démarré"
            : code == "player-no-report"   ? "le mode joueur n'a rien rapporté"
                                           : "raison " + code;
        play_reason_fr_ = "La préparation du jeu n'a pas abouti : " + why;
        refusal_code_ = code;
        preparation_refused_ = true;
        refresh_refusal();
        if (code == "game-not-supported" && state_.can_install_disc) {
            play_reason_fr_ += ". Dans Jouabilité, « Installer le jeu depuis "
                               "ma copie » peut la réparer";
        }
        state_.play_reason = {play_reason_fr_, play_reason_en_};
        if (context_.updater.log != nullptr)
            context_.updater.log->line("game preparation: " + report->result +
                                       " " + report->code + " " +
                                       report->message);
    }
    invalidate();
    // Updates held back during the preparation are looked for now.
    if (updates_after_session_ && !state_.game_running) {
        updates_after_session_ = false;
        start_update(false);
    }
}

// A session of this installation runs, started here or elsewhere: the game
// options are greyed and no update is looked for until it ends.
void LauncherWindow::follow_running_session() {
    state_.game_running = true;
    SetTimer(hwnd_, kSessionTimer, 1000, nullptr);
    invalidate();
}

void LauncherWindow::poll_session() {
    const bool ended =
        session_process_ != nullptr
            ? WaitForSingleObject(session_process_, 0) == WAIT_OBJECT_0
            : !session_running(context_.root);
    if (ended) {
        end_session(false);
        return;
    }
    if (!expect_live_)
        return;
    follow_game();
    // The Discord status, once the player wrote its live record of the
    // session started here: the game process, its private Documents.
    if (session_process_ != nullptr && !presence_tried_ && presence_wanted()) {
        std::string error;
        if (const auto live = read_live_session(session_report_, error)) {
            presence_tried_ = true;
            if (!live->ended)
                start_presence(live->game, live->documents);
        } else if (!presence_missing_said_ &&
                   GetTickCount64() - session_tick_ > 180000) {
            // Said once: a silent wait once hid that no player wrote it.
            presence_missing_said_ = true;
            log("presence: no live record of the session yet, " + error);
        }
    }
}

// The games played, for the home page. A file that cannot be read again is
// left alone: this window then starts an empty list and writes nothing.
void LauncherWindow::load_history() {
    TIME_ZONE_INFORMATION zone{};
    const DWORD season = GetTimeZoneInformation(&zone);
    LONG bias = zone.Bias;
    if (season == TIME_ZONE_ID_DAYLIGHT)
        bias += zone.DaylightBias;
    else if (season == TIME_ZONE_ID_STANDARD)
        bias += zone.StandardBias;
    utc_offset_ = -static_cast<int>(bias);
    const auto file = context_.root / L"etat" / widen(kPlayHistoryFileName);
    if (!path_exists(file)) {
        history_file_ = file;
        return;
    }
    std::string text;
    std::string error;
    if (read_small_file(file, kPlayHistoryBytes, text, error)) {
        if (auto read = PlayHistory::read(text)) {
            history_ = std::move(*read);
            history_file_ = file;
            return;
        }
        error = "not understood";
    }
    log("games played not read: " + error);
}

// Every ten seconds of a session started here: which game runs, and the car
// the mod last published. The mod's file is small and read whole.
void LauncherWindow::follow_game() {
    if (session_process_ == nullptr)
        return;
    const auto now = GetTickCount64();
    if (live_pid_ != 0 && now - live_read_at_ < 10000)
        return;
    std::string error;
    if (live_pid_ == 0) {
        const auto live = read_live_session(session_report_, error);
        if (!live || live->ended)
            return;
        const auto folder = game_folder_of(live->game);
        if (!folder)
            return;
        live_pid_ = live->game.pid;
        live_game_folder_ = *folder;
        live_documents_ = live->documents;
        live_start_ms_ = unix_ms_now();
    }
    live_read_at_ = now;
    std::string text;
    if (!read_small_file(live_documents_ / widen(kGameStateFileName), 4096,
                         text, error))
        return;
    auto state = read_published_state(text, error);
    // The menus publish no car: the last one driven stays.
    if (state && state->pid == live_pid_ &&
        (state->car_id != 0 || !state->car_file.empty()))
        live_state_ = std::move(state);
}

void LauncherWindow::record_game() {
    if (live_pid_ == 0)
        return;
    live_pid_ = 0;
    const auto now = unix_ms_now();
    PlayedGame game;
    game.start_ms = live_start_ms_;
    game.seconds = now > live_start_ms_ ? (now - live_start_ms_) / 1000 : 0;
    if (live_state_)
        game.car =
            car_name_in(live_game_folder_, status_language(), *live_state_);
    if (!history_.add(std::move(game)) || history_file_.empty())
        return;
    std::string error;
    if (!write_file_atomically(history_file_, history_.write(), error))
        log("games played not written: " + error);
}

// The session ended, or the window closes while it goes on (the session
// keeps running: the player mode owns it).
void LauncherWindow::end_session(bool closing) {
    if (hwnd_ != nullptr)
        KillTimer(hwnd_, kSessionTimer);
    // The Discord status ends with the session: cleared, its pipe closed.
    presence_.stop();
    presence_tried_ = false;
    const bool own = session_process_ != nullptr;
    if (own) {
        CloseHandle(session_process_);
        session_process_ = nullptr;
    }
    if (closing)
        return;
    state_.game_running = false;
    // The report of this session itself; for a session started elsewhere,
    // the report written last.
    if (own)
        show_last_session(finish_session(session_report_));
    else if (const auto last = last_session(context_.root))
        show_last_session(*last);
    if (own)
        record_game();
    take_game_choices();
    // The game just played joins the list, unless one is being read.
    if (state_.page == Page::games && !state_.game_open)
        list_games();
    // The player's live record of the session goes with it.
    if (own && expect_live_ && !session_report_.empty())
        DeleteFileW(live_session_path(session_report_).c_str());
    session_report_.clear();
    expect_live_ = false;
    // A session followed from elsewhere ends with its game: its player may
    // still be writing the report, which the next Play then reads.
    settle_launches(own);
    invalidate();
    // Closing at Play, the launcher waited for the end of the session
    // without its window, for the Discord status: it closes now, unless it
    // was shown again meanwhile.
    if (close_after_session_) {
        close_after_session_ = false;
        if (!IsWindowVisible(hwnd_)) {
            DestroyWindow(hwnd_);
            return;
        }
    }
    if (updates_after_session_) {
        updates_after_session_ = false;
        start_update(false);
    }
}

// The line under Play: how the last session ended, with the player's own
// reason for a refusal and, for an unusual end, the folder of the
// installation where the player mode keeps the record of the session: short
// enough for the line.
void LauncherWindow::show_last_session(const PlayerReport& report) {
    if (!shown_report_ || &report != &*shown_report_)
        shown_report_ = report;
    std::string folder;
    if (!report.session.empty())
        folder = "joueur\\sessions\\" + report.session;
    auto line = session_line(report.result, report.code, report.message, folder,
                             state_.language);
    // The English line sends the player to the log: the reason is there.
    if ((!shown_report_ || &report != &*shown_report_) &&
        context_.updater.log != nullptr && report.result == "refused")
        context_.updater.log->line("last session refused: " + report.code +
                                   " " + report.message);
    renderer_code_ = report.renderer;
    renderer_fr_ = renderer_status(report.renderer, true);
    renderer_en_ = renderer_status(report.renderer, false, state_.language);
    if (!renderer_fr_.empty() && report.result == "ok") {
        line.fr = renderer_fr_ + " " + line.fr;
        line.en = renderer_en_ + " " + line.en;
    }
    if (!report.diagnostic.empty() && report.result != "alarm") {
        const auto key = report.diagnostic == "D1"
                             ? "No image. The original game's licence may be "
                               "involved. Try the 64-bit client."
                         : report.diagnostic == "D3H"
                             ? "Game stopped responding. Try the standard "
                               "renderer and create a report."
                         : report.diagnostic == "D3"
                             ? "Game closed unexpectedly. Try the standard "
                               "renderer and create a report."
                         : report.diagnostic == "D2"
                             ? "Library initialization failed (0xc0000142). "
                               "Check the game files and create a report."
                         : report.diagnostic == "D2B"
                             ? "Invalid library format (0xc000007b). Repair "
                               "the game files and create a report."
                         : report.diagnostic == "D4"
                             ? "Missing library (0xc0000135). Check the game "
                               "installation and create a report."
                             : "Library refused. Repair from the signed ZIP "
                               "and create a report.";
        const auto prefix = "OAHU-" + report.diagnostic + " ";
        line.fr = prefix + std::string(translated(Language::french, key));
        line.en = prefix + std::string(translated(state_.language, key));
        log(prefix + report.explanation);
    }
    last_session_fr_ = std::move(line.fr);
    last_session_en_ = std::move(line.en);
    state_.last_session = {last_session_fr_, last_session_en_};
}

// The options a session held become the last launch's when it ended
// normally (player.hpp); the line in the log says which.
LaunchSettled LauncherWindow::settle_launches(bool player_ended) {
    std::string error;
    const auto settled = settle_launched_options(
        context_.root, Target::retail_166a, player_ended, error);
    if (context_.updater.log == nullptr || settled == LaunchSettled::nothing)
        return settled;
    context_.updater.log->line(
        settled == LaunchSettled::recorded ? "last launch recorded"
        : settled == LaunchSettled::dropped
            ? "last launch kept: the session did not end normally"
        : settled == LaunchSettled::failed
            ? "last launch not written: tried again at the next Play"
            : "last launch waits for the session's report");
    if (!error.empty())
        context_.updater.log->line("last launch: " + error);
    return settled;
}

// What this computer offers, read once the window is open: the languages
// of the game copy and the one the player prefers, the real modes of the
// main screen.
void LauncherWindow::find_local_choices() {
    find_known_game_folder_now();
    const auto languages = read_game_languages();
    measure_screen();
    if (context_.updater.log != nullptr)
        context_.updater.log->line(
            std::format("local choices: {} game languages, screen {}",
                        languages, capabilities_.screen_size));
}

// The player mode's copy of the game once prepared, else the player's game
// folder (game_folder.hpp): both hold the same text banks.
std::size_t LauncherWindow::read_game_languages() {
    std::filesystem::path game = context_.root / L"jeu";
    if (!is_plain_directory(game / L"Euro") && game_folder_)
        game = *game_folder_;
    const auto available = game_languages_in(game);
    if (const auto* option = find_option("gameplay.language")) {
        auto& offered = capabilities_.choices[std::string(option->id)];
        offered.clear();
        for (const auto& choice : option->choices) {
            if (std::find(available.begin(), available.end(), choice.value) !=
                available.end())
                offered.push_back({std::string(choice.value),
                                   std::string(choice.label.fr),
                                   std::string(choice.label.en)});
        }
        capabilities_.defaults[std::string(option->id)] = default_game_language(
            preferred_languages(), display_language(), available);
    }
    return available.size();
}

// The folder chosen, registered or found before, at once; without one, the
// search of the disks on a worker (a sleeping disk never holds the window).
void LauncherWindow::find_known_game_folder_now() {
    const auto known = find_known_game_folder(context_.root);
    game_folder_ = known.folder;
    game_folder_source_ = known.source;
    log("game folder: " + std::string(describe(known.source)) +
        (known.folder ? " " + narrow(known.folder->wstring()) : std::string()));
    if (!game_folder_)
        start_game_folder_search();
    show_game_folder();
}

void LauncherWindow::start_game_folder_search() {
    if (search_worker_.joinable() || closing_)
        return;
    searching_ = true;
    const auto root = context_.root;
    search_worker_ = std::thread([this, root] {
        GameFolderSearch result;
        try {
            result = search_this_computer(root);
        } catch (const std::exception&) {
            result = {};
        }
        {
            const std::lock_guard lock(mutex_);
            search_result_ = std::move(result);
        }
        PostMessageW(hwnd_, kGameFolderSearched, 0, 0);
    });
}

void LauncherWindow::finish_game_folder_search() {
    if (search_worker_.joinable())
        search_worker_.join();
    std::optional<GameFolderSearch> result;
    {
        const std::lock_guard lock(mutex_);
        result = std::move(search_result_);
        search_result_.reset();
    }
    searching_ = false;
    if (!result || closing_)
        return;
    std::string detail = std::string(describe(result->source));
    if (result->folder)
        detail += " " + narrow(result->folder->wstring());
    if (result->source == GameFolderSource::several)
        detail += std::format(" ({} copies)", result->found.size());
    log("game folder search: " + detail);
    // A folder chosen meanwhile stays.
    if (!game_folder_ && result->folder) {
        std::string error;
        if (!keep_game_folder(context_.root, *result->folder, false, error))
            log("game folder not kept: " + error);
        game_folder_ = result->folder;
        game_folder_source_ = GameFolderSource::found;
        log(std::format("local choices: {} game languages",
                        read_game_languages()));
    } else if (!game_folder_) {
        game_folder_source_ = result->source;
    }
    show_game_folder();
}

void LauncherWindow::show_game_folder(std::string_view refused_fr,
                                      std::string_view refused_en) {
    std::string fr;
    std::string en;
    folder_incomplete_ = false;
    if (game_folder_) {
        const auto path = narrow(game_folder_->wstring());
        fr = "Dossier du jeu : " + path + " (changer)";
        en = local_format(state_.language, "Game folder: {} (change)", path);
        std::string missing;
        for (const auto& name : missing_companions(*game_folder_))
            missing += (missing.empty() ? "" : ", ") + name;
        folder_incomplete_ = !missing.empty();
        if (folder_incomplete_) {
            // The program alone, copied into another installation, does not
            // start: said before the game is prepared.
            fr += ". Installation incomplète, il manque " + missing +
                  " : le jeu pourrait ne pas démarrer.";
            en += ". " + local_format(state_.language,
                                      "Incomplete installation, missing {}: "
                                      "the game may not start.",
                                      missing);
            log("game folder incomplete: " + missing);
        }
    } else if (searching_) {
        fr = "Recherche du dossier du jeu...";
        en = "Looking for the game folder...";
    } else if (game_folder_source_ == GameFolderSource::several) {
        fr = "Plusieurs copies du jeu trouvées : choisir la sienne";
        en = "Several copies of the game found: choose yours";
    } else {
        fr = "Dossier du jeu introuvable : le choisir";
        en = "Game folder not found: choose it";
    }
    // A refused choice says why, before the folder still in use.
    folder_refused_ = !refused_fr.empty();
    game_folder_fr_ =
        refused_fr.empty()
            ? fr
            : "Dossier refusé : il " + std::string(refused_fr) + ". " + fr;
    game_folder_en_ =
        refused_en.empty()
            ? en
            : std::string(translated(state_.language, "Folder refused")) +
                  ": " + std::string(translated(state_.language, refused_en)) +
                  ". " + std::string(translated(state_.language, en));
    state_.game_folder = {game_folder_fr_, game_folder_en_};
    invalidate();
}

// The folder dialog of Windows, owned by the window. A folder off a local
// disk, the launcher's own, or without the game is refused and said on the
// gameplay page; the folder chosen is kept in etat\, never written in the
// game's registry.
std::optional<std::filesystem::path> LauncherWindow::ask_game_folder() {
    if (folder_refused_)
        show_game_folder(); // the earlier refusal is over
    std::optional<std::filesystem::path> chosen;
    const HRESULT initialized = CoInitializeEx(
        nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    {
        // Every COM object released before the apartment closes.
        ComPtr<IFileOpenDialog> dialog;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                       CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(dialog.GetAddressOf())))) {
            DWORD flags = 0;
            dialog->GetOptions(&flags);
            dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                               FOS_PATHMUSTEXIST);
            const std::wstring title =
                widen(Text{"Où est installé Test Drive Unlimited ?",
                           "Where is Test Drive Unlimited installed?"}
                          .in(state_.language));
            dialog->SetTitle(title.c_str());
            ComPtr<IShellItem> start;
            if (game_folder_ && SUCCEEDED(SHCreateItemFromParsingName(
                                    game_folder_->c_str(), nullptr,
                                    IID_PPV_ARGS(start.GetAddressOf()))))
                dialog->SetFolder(start.Get());
            ComPtr<IShellItem> item;
            PWSTR path = nullptr;
            if (SUCCEEDED(dialog->Show(hwnd_)) &&
                SUCCEEDED(dialog->GetResult(item.GetAddressOf())) &&
                SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) &&
                path != nullptr) {
                chosen = std::filesystem::path(path).lexically_normal();
                CoTaskMemFree(path);
            }
        }
    }
    if (SUCCEEDED(initialized))
        CoUninitialize();
    if (!chosen)
        return std::nullopt;
    std::string_view fr;
    std::string_view en;
    std::string error;
    OtherProgram other;
    if (!is_game_folder_path(*chosen)) {
        fr = "n'est pas sur un disque local";
        en = "is not on a local disk";
    } else if (folders_overlap(*chosen, context_.root)) {
        fr = "est celui de Project Oʻahu, pas celui du jeu";
        en = "is Project Oʻahu's, not the game's";
    } else if (!holds_game(*chosen)) {
        fr = "ne contient pas Test Drive Unlimited";
        en = "does not hold Test Drive Unlimited";
    } else if (!holds_audited_game(*chosen)) {
        // The player mode would refuse it at the start: said now, with why.
        const auto size = game_program_size(*chosen);
        other = other_program_text(size);
        if (state_.language != Language::english)
            other.en = local_format(
                state_.language,
                "Modified program ({} bytes, original 1.66 A has {} bytes)",
                size, tdur::game::audited_executable_size);
        if (state_.can_install_disc) {
            other.fr += ". « Installer le jeu depuis ma copie » peut le "
                        "réparer";
            other.en +=
                ". " +
                std::string(translated(state_.language,
                                       "Repair from your copy in Gameplay."));
        }
        fr = other.fr;
        en = other.en;
    } else if (!keep_game_folder(context_.root, *chosen, true, error)) {
        fr = "n'a pas pu être gardé";
        en = "could not be kept";
    }
    if (!fr.empty()) {
        log("game folder refused: " + narrow(chosen->wstring()) + " (" +
            std::string(en) + (error.empty() ? "" : ", " + error) + ")");
        show_game_folder(fr, en);
        return std::nullopt;
    }
    game_folder_ = *chosen;
    game_folder_source_ = GameFolderSource::chosen;
    show_game_folder();
    return chosen;
}

// The main screen, read again when Play is pressed and when the displays
// change: its size stands for "the screen's resolution", its real modes are
// the choices. Which screen the game opens on is not measured (the test
// computer's two screens are alike); the mod keeps the game's window on the
// screen nearest to it, and the player mode cannot name a screen yet.
// Unreadable, the resolution is greyed and never passed.
void LauncherWindow::measure_screen() {
    auto& offered = capabilities_.choices["display.resolution"];
    offered.clear();
    capabilities_.screen_size.clear();
    const auto screen = screen_of_window(nullptr);
    if (!screen) {
        invalidate();
        return;
    }
    const auto usable = usable_modes(screen->modes, screen->desktop);
    const auto size = screen_size_of(screen->desktop, usable);
    if (!size) {
        invalidate();
        return;
    }
    capabilities_.screen_size = std::format("{}x{}", size->width, size->height);
    offered.push_back(
        {"desktop",
         std::format("Celle de l'écran ({} x {})", size->width, size->height),
         local_format(state_.language, "The screen's ({} x {})", size->width,
                      size->height)});
    for (const auto& mode : usable) {
        if (mode.width == size->width && mode.height == size->height)
            continue;
        const auto text = std::format("{} x {}", mode.width, mode.height);
        offered.push_back(
            {std::format("{}x{}", mode.width, mode.height), text, text});
    }
    invalidate();
}

void LauncherWindow::show_uninstall_result(UninstallPhase phase,
                                           OwnedText text) {
    uninstall_fr_ = std::move(text.fr);
    uninstall_en_ = std::move(text.en);
    state_.uninstall = phase;
    state_.uninstall_result = {uninstall_fr_, uninstall_en_};
    state_.focus = 1; // Close
    invalidate();
}

// Stage one: the player confirmed. A copy of the launcher outside the root
// takes the removal over in its own window, once this one has ended.
void LauncherWindow::start_uninstall() {
    if (state_.uninstall != UninstallPhase::confirm)
        return;
    const std::string root = narrow(context_.root.wstring());
    // A launcher window of this installation keeps its programs in use.
    const std::wstring lock_name = root_mutex_name(context_.root);
    const std::wstring launcher_class =
        std::wstring(kClassName) + L"-" +
        lock_name.substr(lock_name.rfind(L'-') + 1);
    UninstallOutcome refused;
    refused.stage = "busy";
    if (FindWindowW(launcher_class.c_str(), nullptr) != nullptr) {
        refused.code = "launcher-open";
        show_uninstall_result(UninstallPhase::stopped,
            uninstall_result_text(refused, root, state_.language));
        return;
    }
    if (session_running(context_.root)) {
        refused.code = "game-running";
        show_uninstall_result(UninstallPhase::stopped,
            uninstall_result_text(refused, root, state_.language));
        return;
    }
    std::string error;
    if (hand_over_uninstall(context_.root, state_.purge_progress, {}, false,
                            error)) {
        DestroyWindow(hwnd_);
        return;
    }
    refused.stage = "hand-over";
    refused.code = "hand-over";
    refused.detail = error;
    show_uninstall_result(UninstallPhase::stopped,
        uninstall_result_text(refused, root, state_.language));
}

// Stage two: the removal runs beside the window, which shows how it ended.
void LauncherWindow::start_removal() {
    if (!context_.removal || removal_worker_.joinable())
        return;
    const UninstallRequest request = *context_.removal;
    removal_worker_ = std::thread([this, request] {
        UninstallOutcome outcome;
        try {
            outcome = uninstall_installation(request);
        } catch (const std::exception& error) {
            outcome.stage = "launcher";
            outcome.code = "left";
            outcome.detail = error.what();
        }
        {
            const std::lock_guard lock(mutex_);
            removal_result_ = std::move(outcome);
        }
        PostMessageW(hwnd_, kUninstalled, 0, 0);
    });
}

void LauncherWindow::finish_removal() {
    if (removal_worker_.joinable())
        removal_worker_.join();
    std::optional<UninstallOutcome> outcome;
    {
        const std::lock_guard lock(mutex_);
        outcome = std::move(removal_result_);
        removal_result_.reset();
    }
    if (!outcome)
        return;
    show_uninstall_result(
        outcome->ok ? UninstallPhase::done : UninstallPhase::stopped,
        uninstall_result_text(*outcome, narrow(context_.root.wstring()),
                              state_.language));
}

void LauncherWindow::poll_pad() {
    if (GetForegroundWindow() != hwnd_) {
        pad_held_.reset();
        pad_buttons_ = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    XINPUT_STATE pad{};
    const auto available = [&](DWORD slot) {
        if ((state_.page == Page::wheel && wheel_.using_slot(slot)) ||
            XInputGetState(slot, &pad) != ERROR_SUCCESS)
            return false;
        XINPUT_CAPABILITIES caps{};
        return XInputGetCapabilities(slot, 0, &caps) == ERROR_SUCCESS &&
               caps.SubType != XINPUT_DEVSUBTYPE_WHEEL;
    };
    if (pad_index_ && !available(*pad_index_))
        pad_index_.reset();
    if (!pad_index_) {
        // Probing absent controllers is slow: once a second at most.
        if (now < pad_scan_at_)
            return;
        pad_scan_at_ = now + 1000;
        for (DWORD index = 0; index < XUSER_MAX_COUNT; ++index) {
            if (available(index)) {
                pad_index_ = index;
                break;
            }
        }
        if (!pad_index_)
            return;
    }
    const WORD buttons = pad.Gamepad.wButtons;
    const WORD pressed = static_cast<WORD>(buttons & ~pad_buttons_);
    pad_buttons_ = buttons;
    if (pressed & XINPUT_GAMEPAD_A)
        input(Input::activate);
    if (pressed & XINPUT_GAMEPAD_B)
        input(Input::back);
    if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
        input(Input::previous_page);
    if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
        input(Input::next_page);
    if (pressed & XINPUT_GAMEPAD_START)
        input(Input::play);
    constexpr int threshold = 16000;
    const int x = pad.Gamepad.sThumbLX;
    const int y = pad.Gamepad.sThumbLY;
    std::optional<Input> direction;
    if ((buttons & XINPUT_GAMEPAD_DPAD_UP) || y > threshold)
        direction = Input::up;
    else if ((buttons & XINPUT_GAMEPAD_DPAD_DOWN) || y < -threshold)
        direction = Input::down;
    else if ((buttons & XINPUT_GAMEPAD_DPAD_LEFT) || x < -threshold)
        direction = Input::left;
    else if ((buttons & XINPUT_GAMEPAD_DPAD_RIGHT) || x > threshold)
        direction = Input::right;
    if (direction != pad_held_) {
        pad_held_ = direction;
        if (direction) {
            input(*direction);
            pad_repeat_at_ = now + 400;
        }
    } else if (direction && now >= pad_repeat_at_) {
        input(*direction);
        pad_repeat_at_ = now + 120;
    }
}

// Written once the window has run for three seconds, or when the player
// closes it sooner after it was drawn: a window that worked never counts
// against its version. The version folder was checked before the window
// opened. The bootstrap then confirms the version.
void LauncherWindow::write_health() {
    if (!context_.health_file || health_written_)
        return;
    health_written_ = true;
    JsonObject content;
    content.text("version", to_string(context_.installed));
    content.number("pid", GetCurrentProcessId());
    std::string error;
    if (!write_file_atomically(*context_.health_file, content.str(), error)) {
        log("health not written: " + error);
        return;
    }
    // The bootstrap holds the root mutex until it has written its verdict.
    // Wait off the window thread, including the last few ms before it exits.
    refresh_worker_ = std::jthread(
        [this, config = context_.updater, version = context_.installed]() {
            std::string detail;
            for (int i = 0; i < 30; ++i) {
                Sleep(150);
                if (program_running_under(config.root))
                    continue;
                InstallState observed;
                if (load_state(config.root, observed, detail) &&
                    observed.state == SlotState::confirmed &&
                    refresh_starter(config, version, detail)) {
                    refreshed_ = true;
                    return;
                }
            }
            if (config.log)
                config.log->line("post-trial refresh deferred: " + detail);
        });
}

LRESULT CALLBACK LauncherWindow::procedure(HWND window, UINT message,
                                           WPARAM wparam, LPARAM lparam) {
    LauncherWindow* self = nullptr;
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<LauncherWindow*>(create->lpCreateParams);
        self->hwnd_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<LauncherWindow*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
    }
    if (self == nullptr)
        return DefWindowProcW(window, message, wparam, lparam);
    return self->handle(message, wparam, lparam);
}

LRESULT LauncherWindow::handle(UINT message, WPARAM wparam, LPARAM lparam) {
    // A nested message loop keeps paints and system notifications flowing.
    // It must not re-enter Play (including through controller polling).
    if (message == WM_TIMER && wparam == kPadTimer &&
        verify_worker_.joinable() && verification_done_)
        return SendMessageW(hwnd_, kPlayVerified, 0, 0);
    if (preparing_shaders_ || verify_worker_.joinable()) {
        if (message == WM_KEYDOWN || message == WM_LBUTTONDOWN ||
            message == WM_MOUSEWHEEL ||
            (message == WM_TIMER && wparam == kPadTimer))
            return 0;
    }
    switch (message) {
    case WM_SIZE:
        if (hwnd_target_)
            hwnd_target_->Resize(D2D1::SizeU(LOWORD(lparam), HIWORD(lparam)));
        invalidate();
        return 0;
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        RECT work = *suggested;
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!IsZoomed(hwnd_) && !IsIconic(hwnd_) &&
            GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST),
                            &info))
            work = info.rcWork;
        const auto x = fit_dpi_span(suggested->left, suggested->right,
                                    work.left, work.right);
        const auto y = fit_dpi_span(suggested->top, suggested->bottom, work.top,
                                    work.bottom);
        SetWindowPos(hwnd_, nullptr, x.origin, y.origin, x.extent, y.extent,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (target_) {
            const auto dpi = static_cast<float>(HIWORD(wparam));
            target_->SetDpi(dpi, dpi);
        }
        invalidate();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        const float factor = scale();
        const RECT work = work_area(hwnd_);
        info->ptMinTrackSize.x = std::min(
            static_cast<LONG>(kMinimumWidth * factor), work.right - work.left);
        info->ptMinTrackSize.y = std::min(
            static_cast<LONG>(kMinimumHeight * factor), work.bottom - work.top);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SHOWWINDOW:
        if (wparam)
            invalidate();
        break;
    case WM_POWERBROADCAST:
        if (wparam == PBT_APMRESUMEAUTOMATIC ||
            wparam == PBT_APMRESUMESUSPEND) {
            invalidate();
            return TRUE;
        }
        if (wparam == PBT_POWERSETTINGCHANGE && lparam) {
            const auto* change =
                reinterpret_cast<const POWERBROADCAST_SETTING*>(lparam);
            if (IsEqualGUID(change->PowerSetting,
                            GUID_SESSION_DISPLAY_STATUS) &&
                change->DataLength == sizeof(DWORD)) {
                DWORD status{};
                std::memcpy(&status, change->Data, sizeof(status));
                if (redraw_.display_returned(status))
                    invalidate();
                return TRUE;
            }
        }
        break;
    case WM_DISPLAYCHANGE:
        // A screen plugged, removed or set to another mode: the choices of
        // resolution follow.
        if (state_.page != Page::uninstall)
            measure_screen();
        invalidate();
        return 0;
    case WM_CLOSE:
        if (disc_worker_.joinable()) {
            close_after_disc_ = true;
            disc_cancel_ = true;
            disc_page_.cancelling = true;
            invalidate();
            return 0;
        }
        // The removal of stage two runs to its end, its window with it.
        if (state_.uninstall == UninstallPhase::running)
            return 0;
        break;
    case WM_PAINT: {
        PAINTSTRUCT paint_info{};
        BeginPaint(hwnd_, &paint_info);
        paint();
        EndPaint(hwnd_, &paint_info);
        return 0;
    }
    case WM_KEYDOWN:
        switch (wparam) {
        case VK_UP:
            input(Input::up);
            break;
        case VK_DOWN:
            input(Input::down);
            break;
        case VK_LEFT:
            input(Input::left);
            break;
        case VK_RIGHT:
            input(Input::right);
            break;
        case VK_RETURN:
        case VK_SPACE:
            input(Input::activate);
            break;
        case VK_ESCAPE:
        case VK_BACK:
            input(Input::back);
            break;
        case VK_PRIOR:
            input(Input::scroll_up);
            break;
        case VK_NEXT:
            input(Input::scroll_down);
            break;
        case VK_TAB:
            input(GetKeyState(VK_SHIFT) < 0 ? Input::previous_page
                                            : Input::next_page);
            break;
        case VK_F5:
            // The trial page looks for no update.
            if (state_.page != Page::uninstall && !state_.trials)
                start_update(false);
            break;
        default:
            break;
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const float factor = scale();
        const auto logical = [&](short pixel) {
            return page_fit_.logical(static_cast<float>(pixel) / factor);
        };
        click(logical(static_cast<short>(LOWORD(lparam))),
              logical(static_cast<short>(HIWORD(lparam))));
        return 0;
    }
    case WM_TIMER:
        if (wparam == kRedrawTimer) {
            if (!redraw_.pending())
                return 0;
            if (IsIconic(hwnd_) || !IsWindowVisible(hwnd_)) {
                // WM_SIZE / WM_SHOWWINDOW will invalidate on restore.
                KillTimer(hwnd_, kRedrawTimer);
                redraw_ = {};
            } else if (redraw_.poll(hwnd_target_ &&
                                    hwnd_target_->CheckWindowState() ==
                                        D2D1_WINDOW_STATE_OCCLUDED)) {
                KillTimer(hwnd_, kRedrawTimer);
                invalidate();
            }
        } else if (wparam == kPadTimer) {
            poll_disc();
            if (closing_)
                return 0;
            poll_pad();
            poll_wheel();
        } else if (wparam == kHealthTimer) {
            KillTimer(hwnd_, kHealthTimer);
            write_health();
            // On trial, the player and the updates are asked once the
            // version is confirmed.
            start_player_check();
            if (check_after_health_)
                start_update(false);
        } else if (wparam == kRestartTimer) {
            KillTimer(hwnd_, kRestartTimer);
            DestroyWindow(hwnd_);
        } else if (wparam == kSessionTimer) {
            poll_session();
        } else if (wparam == kTrialWatchTimer) {
            // A trial under way when the window opened: checked again until
            // it ends.
            start_player_check();
        }
        return 0;
    case kUpdateDownloading: {
        const std::lock_guard lock(mutex_);
        if (check_result_ && check_result_->manifest)
            state_.update.available =
                to_string(check_result_->manifest->version);
        state_.update.phase = UpdatePhase::downloading;
        state_.update.done_bytes = 0;
        state_.update.total_bytes = 0;
        invalidate();
        return 0;
    }
    case kUpdateProgress:
        if (state_.update.phase == UpdatePhase::downloading) {
            state_.update.done_bytes = progress_done_;
            state_.update.total_bytes = progress_total_;
            invalidate();
        }
        return 0;
    case kUpdateDone:
        finish_update();
        return 0;
    case kPlayVerified: {
        if (!pending_play_ ||
            (verify_worker_.joinable() && !verification_done_))
            return 0;
        if (verify_worker_.joinable())
            verify_worker_.join();
        state_.preparing = false;
        state_.play_available = true;
        auto launch = std::move(pending_play_);
        pending_play_ = nullptr;
        if (!closing_)
            launch();
        return 0;
    }
    case kPlayerChecked:
        finish_player_check();
        return 0;
    case kPrepared:
        finish_prepare();
        return 0;
    case kUninstalled:
        finish_removal();
        return 0;
    case kGameFolderSearched:
        finish_game_folder_search();
        return 0;
    case WM_ACTIVATE:
        // Back in the launcher: a player that did not answer is asked again.
        if (LOWORD(wparam) != WA_INACTIVE && player_retry_ &&
            !state_.game_running)
            start_player_check();
        return 0;
    case WM_MOUSEWHEEL:
        // Over an open log, the wheel always scrolls the log.
        if (!disc_page_.open && state_.page == Page::games &&
            state_.game_open) {
            state_.rail_focus = false;
            state_.focus = rows_of(state_).size() - 1;
        }
        input(GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? Input::up : Input::down);
        return 0;
    case WM_DESTROY:
        disc_cancel_ = true;
        if (painted_)
            write_health();
        closing_ = true;
        if (display_notice_)
            UnregisterPowerSettingNotification(display_notice_);
        KillTimer(hwnd_, kRedrawTimer);
        KillTimer(hwnd_, kPadTimer);
        KillTimer(hwnd_, kHealthTimer);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

std::optional<disc::Request>
LauncherWindow::first_page(const disc::Path& proposal,
                           const disc::Path& documents) {
    state_.language = system_language();
    disc_page_.open = true;
    disc_page_.first_install = true;
    disc_page_.select_language(state_.language);
    disc_page_.documents = documents;
    disc_page_.suggested = proposal;
    disc_page_.request.launcher = proposal;
    disc_page_.view = DiscPage::View::searching;
    if (!create_resources() ||
        !open_window(std::wstring(kClassName) + L"-setup")) {
        show_message(kDirect2dUnavailable);
        return {};
    }
    begin_discovery();
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    stop_disc();
    return first_choice_;
}

int LauncherWindow::run() {
    // One window per installation: its class is named after the root. A
    // version on trial always opens its own window, so that its health is
    // written. Each stage of an uninstallation has its own class, so that a
    // new one never only brings back the end page of the previous one.
    const bool uninstalling = context_.uninstall != UninstallPhase::none;
    const std::wstring lock_name = root_mutex_name(context_.root);
    const wchar_t* stage = L"-";
    if (context_.uninstall == UninstallPhase::confirm)
        stage = L"-desinstallation-";
    else if (uninstalling)
        stage = L"-retrait-";
    const std::wstring class_name = std::wstring(kClassName) + stage +
                                    lock_name.substr(lock_name.rfind(L'-') + 1);
    if (uninstalling)
        return run_uninstall(class_name);
    if (!context_.health_file) {
        if (const HWND existing = FindWindowW(class_name.c_str(), nullptr)) {
            // A window hidden during a trial comes back when asked for.
            if (IsIconic(existing))
                ShowWindow(existing, SW_RESTORE);
            else if (!IsWindowVisible(existing))
                ShowWindow(existing, SW_SHOW);
            SetForegroundWindow(existing);
            return 0;
        }
    }
    options_file_ = context_.root / L"etat" / L"options.json";
    if (std::string wheel; wheel_.load(context_.root, wheel), !wheel.empty())
        log("wheel setup not read: " + wheel);
    std::string text;
    std::string error;
    const auto attributes = GetFileAttributesW(options_file_.c_str());
    const auto failure =
        attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
    if (failure != ERROR_FILE_NOT_FOUND && failure != ERROR_PATH_NOT_FOUND) {
        if (read_small_file(options_file_, 64 * 1024, text, error, 20)) {
            std::string unreadable;
            values_ = OptionValues::read(text, unreadable);
            if (!unreadable.empty())
                keep_unreadable_options(unreadable);
        } else {
            if (held_by_another(options_file_)) {
                options_unread_ = true;
                options_writable_ = false;
                log("options left in place, not saved: " + error);
            } else {
                keep_unreadable_options(error);
            }
        }
    }
    state_.language = choose_language(
        values_.value(*find_option("launcher.language")), user_languages());
    declare_launcher_capabilities();
    automatic_updates_ =
        values_.value(*find_option("launcher.install_updates")) == "automatic";
    state_.ask_before_update = !automatic_updates_;
    // Play waits for the player's check, which starts with the window.
    state_.play_available = false;
    state_.play_reason = kChecking;
    load_history();
    if (!session_running(context_.root))
        take_game_choices();
    if (const auto last = last_session(context_.root))
        show_last_session(*last);
    state_.update.installed = to_string(context_.installed);
    state_.update.notes =
        notes_for(context_.installed_notes_en, context_.installed_notes_fr);
    if (context_.rolled_back_from) {
        state_.update.phase = UpdatePhase::rolled_back;
        state_.update.available = to_string(*context_.rolled_back_from);
    }
    if (!create_resources()) {
        const std::wstring message =
            widen(kDirect2dUnavailable.in(state_.language));
        report_dialog(message, state_.language, "OAHU-E2", context_.root);
        return 3;
    }
    // Progress of a download reaches the window ten times a second at most;
    // closing the window stops a download at its next block.
    context_.updater.cancel = &closing_;
    context_.updater.progress = [this](std::uint64_t done,
                                       std::uint64_t total) {
        progress_done_ = done;
        progress_total_ = total;
        const ULONGLONG now = GetTickCount64();
        if (done == total || now - progress_posted_at_.load() >= 100) {
            progress_posted_at_ = now;
            PostMessageW(hwnd_, kUpdateProgress, 0, 0);
        }
    };
    const auto start_window = GetTickCount64();
    const bool opened = open_window(class_name);
    report_stage(context_.updater.log, "window", opened, start_window);
    if (!opened) {
        report_dialog(widen(kDirect2dUnavailable.in(state_.language)),
                      state_.language, "OAHU-E2", context_.root);
        return 3;
    }
    find_local_choices();
    // Opened during a game of this installation: followed until it ends,
    // updates looked for afterwards (start_update defers them).
    if (session_running(context_.root))
        follow_running_session();
    const bool check =
        values_.value(*find_option("launcher.check_updates")) == "on";
    if (context_.health_file) {
        SetTimer(hwnd_, kHealthTimer, 3000, nullptr);
        check_after_health_ = check;
    } else {
        start_player_check();
        if (check)
            start_update(false);
    }
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    closing_ = true;
    if (verify_worker_.joinable())
        verify_worker_.join();
    pending_play_ = nullptr;
    if (worker_.joinable())
        worker_.join();
    if (player_worker_.joinable())
        player_worker_.join();
    if (prepare_worker_.joinable())
        prepare_worker_.join();
    if (search_worker_.joinable())
        search_worker_.join();
    end_session(true);
    if (refresh_worker_.joinable()) {
        refresh_worker_.join();
        if (!refreshed_) {
            std::string detail;
            if (!refresh_starter(context_.updater, context_.installed, detail))
                log("post-trial refresh on close: " + detail);
        }
    }
    if (restart_after_close_) {
        auto child = start_child(context_.bootstrap, {}, false, error);
        if (child)
            close_child(*child);
        else {
            if (context_.updater.log != nullptr)
                context_.updater.log->line("restart failed: " + error);
            report_dialog(
                widen(translated(state_.language,
                                 "This installation could not be opened.")),
                state_.language, error, context_.root);
        }
    }
    return 0;
}

// The title bar takes the colour of the page. Windows 10 only knows the dark
// bar and ignores the rest; a high-contrast theme keeps its own colours.
void dark_title(HWND window) {
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast,
                              0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0)
        return;
    const BOOL dark = TRUE;
    (void)DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                                sizeof(dark));
    const COLORREF colour =
        RGB(kBackground >> 16, (kBackground >> 8) & 0xFF, kBackground & 0xFF);
    (void)DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &colour,
                                sizeof(colour));
}

// The window itself, with the controller polled; false when it cannot open.
bool LauncherWindow::open_window(const std::wstring& class_name) {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &LauncherWindow::procedure;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hIcon = static_cast<HICON>(LoadImageW(
        instance, L"OAHU_ICON", IMAGE_ICON, GetSystemMetrics(SM_CXICON),
        GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    window_class.hIconSm = static_cast<HICON>(LoadImageW(
        instance, L"OAHU_ICON", IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    window_class.lpszClassName = class_name.c_str();
    if (RegisterClassExW(&window_class) == 0)
        return false;
    // The first size never exceeds the work area of the main monitor.
    const float factor = static_cast<float>(GetDpiForSystem()) / 96.0f;
    const RECT work = work_area(nullptr);
    const int width = std::min(static_cast<int>(kDefaultWidth * factor),
                               static_cast<int>(work.right - work.left));
    const int height = std::min(static_cast<int>(kDefaultHeight * factor),
                                static_cast<int>(work.bottom - work.top));
    CreateWindowExW(0, class_name.c_str(), kTitle, WS_OVERLAPPEDWINDOW,
                    CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr,
                    nullptr, instance, this);
    if (hwnd_ == nullptr)
        return false;
    display_notice_ = RegisterPowerSettingNotification(
        hwnd_, &GUID_SESSION_DISPLAY_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);
    dark_title(hwnd_);
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    UpdateWindow(hwnd_);
    SetTimer(hwnd_, kPadTimer, 16, nullptr);
    return true;
}

// The uninstall page alone: no option is written or set aside, and neither
// the player mode nor the updates are asked.
int LauncherWindow::run_uninstall(const std::wstring& class_name) {
    if (const HWND existing = FindWindowW(class_name.c_str(), nullptr)) {
        if (IsIconic(existing))
            ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return 0;
    }
    // The launcher's language when its options can be read as they are.
    std::string text;
    std::string error;
    if (read_small_file(context_.root / L"etat" / L"options.json", 64 * 1024,
                        text, error)) {
        std::string unreadable;
        auto stored = OptionValues::read(text, unreadable);
        if (unreadable.empty())
            values_ = std::move(stored);
    }
    state_.language = choose_language(
        values_.value(*find_option("launcher.language")), user_languages());
    state_.page = Page::uninstall;
    state_.uninstall = context_.uninstall;
    state_.focus = 0;
    if (!create_resources()) {
        const std::wstring message =
            widen(kDirect2dUnavailable.in(state_.language));
        report_dialog(message, state_.language, "OAHU-E2", context_.root);
        return 3;
    }
    if (!open_window(class_name))
        return 3;
    if (state_.uninstall == UninstallPhase::running)
        start_removal();
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    closing_ = true;
    if (removal_worker_.joinable())
        removal_worker_.join();
    return 0;
}

bool LauncherWindow::render_to_png(const PreviewRequest& request,
                                   std::string& error) {
    if (request.disc_setup) {
        disc_page_.open = true;
        disc_page_.select_language(request.language);
        disc_page_.request.source = L"D:\\";
        disc_page_.request.destination = L"G:\\Games\\New";
        disc_page_.cursor = 4;
        if (request.disc_refusal)
            disc_page_.finish(
                {disc::Issue::program_hash, std::string(64, 'a')});
    }
    state_.page = request.page;
    state_.language = request.language;
    values_.set("launcher.language",
                std::string(language_code(request.language)));
    state_.focus = request.focus;
    state_.rail_focus = request.rail_focus;
    state_.update = request.update;
    state_.play_available = context_.play_available;
    state_.play_reason = context_.play_reason;
    state_.uninstall = request.uninstall;
    state_.purge_progress = request.purge_progress;
    uninstall_fr_ = request.uninstall_result.fr;
    uninstall_en_ = request.uninstall_result.en;
    state_.uninstall_result = {uninstall_fr_, uninstall_en_};
    state_.trials = request.trials;
    state_.game_running = request.game_running;
    preview_welcome_ = request.trial_welcome;
    preview_stage_ = request.trial_stage;
    state_.trial_welcome = {preview_welcome_.fr, preview_welcome_.en};
    state_.trial_stage = {preview_stage_.fr, preview_stage_.en};
    history_ = request.history;
    now_ms_ = request.now_ms;
    if (request.controller)
        pad_index_ = 0;
    if (request.game_log) {
        game_log_ = parse_game_log(*request.game_log);
        state_.game_open = true;
        state_.trouble_only = request.trouble_only;
        filter_log();
    }
    state_.games = request.games;
    if (state_.page == Page::wheel)
        wheel_.preview(state_, request.wheel_devices, request.wheel_setup,
                       request.wheel_states, request.wheel_assistant);
    declare_launcher_capabilities();
    last_session_fr_ = request.last_session.fr;
    last_session_en_ = request.last_session.en;
    if (!request.game_folder.empty()) {
        game_folder_ = request.game_folder;
        show_game_folder();
    }
    if (!request.folder_refused.fr.empty())
        show_game_folder(request.folder_refused.fr, request.folder_refused.en);
    state_.last_session = {last_session_fr_, last_session_en_};
    if (!create_resources()) {
        error = "Direct2D or DirectWrite unavailable";
        return false;
    }
    ComPtr<IWICImagingFactory> wic;
    HRESULT result =
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(wic.GetAddressOf()));
    if (FAILED(result)) {
        error = hresult_text("WIC unavailable", result);
        return false;
    }
    ComPtr<IWICBitmap> bitmap;
    result = wic->CreateBitmap(request.width, request.height,
                               GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapCacheOnLoad, bitmap.GetAddressOf());
    if (FAILED(result)) {
        error = hresult_text("bitmap not created", result);
        return false;
    }
    const auto properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    result = d2d_->CreateWicBitmapRenderTarget(bitmap.Get(), properties,
                                               target_.GetAddressOf());
    if (FAILED(result) || !create_brush()) {
        error = hresult_text("render target not created", result);
        return false;
    }
    result = draw_frame();
    if (FAILED(result)) {
        error = hresult_text("drawing failed", result);
        return false;
    }
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppPBGRA;
    const bool written =
        SUCCEEDED(wic->CreateStream(stream.GetAddressOf())) &&
        SUCCEEDED(stream->InitializeFromFilename(request.file.c_str(),
                                                 GENERIC_WRITE)) &&
        SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr,
                                     encoder.GetAddressOf())) &&
        SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr)) &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(request.width, request.height)) &&
        SUCCEEDED(frame->SetPixelFormat(&format)) &&
        SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) &&
        SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    if (!written) {
        error = "PNG not written: " + narrow(request.file.wstring());
        return false;
    }
    return true;
}

} // namespace

std::optional<disc::Request> first_install_page(const disc::Path& proposal,
                                                const disc::Path& documents) {
    LauncherWindow window(WindowContext{});
    return window.first_page(proposal, documents);
}

int run_window(WindowContext context) {
    LauncherWindow window(std::move(context));
    return window.run();
}

bool render_preview(const WindowContext& context, const PreviewRequest& request,
                    std::string& error) {
    LauncherWindow window(context);
    return window.render_to_png(request, error);
}

Language system_language() { return choose_language("auto", user_languages()); }

void show_message(std::string_view french, std::string_view english) {
    const std::wstring message =
        widen(Text{french, english}.in(system_language()));
    report_dialog(message, system_language(), "OAHU-ERR");
}

void show_message(const Text& text) { show_message(text.fr, text.en); }

} // namespace tdur::launcher
