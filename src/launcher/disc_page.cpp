#include "disc_page.hpp"
#include "tdur/launcher/game_folder.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/system_preferences.hpp"
#include "tdur/launcher/update_patch.hpp"

#include <windows.h>

#include <algorithm>
#include <iterator>
#include <utility>

namespace tdur::launcher {
namespace {
constexpr wchar_t kNewFolder[] = L"TDU Oahu";

std::string shown(const disc::Path& path) { return narrow(path.wstring()); }
// An installed game, as opposed to a drive or an ISO file.
bool is_folder(const disc::Path& path) {
    return path != path.root_path() &&
           ascii_lower(shown(path.extension())) != ".iso";
}
} // namespace

void DiscPage::select_language(Language ui, std::string_view game) {
    locale = ui;
    const auto fallback = game_code_of(language_code(ui));
    if (game.empty() || game == "auto")
        game = fallback;
    language = 1;
    for (std::size_t i = 0; i < std::size(disc::languages); ++i)
        if (disc::languages[i].code == game) {
            language = i;
            break;
        }
}

std::string disc_reason(disc::Issue problem, Language locale) {
    using enum disc::Issue;
    switch (problem) {
    case none:
        return {};
    case mount:
        return std::string(translated(
            locale, "Cannot open this disc or image. If already mounted, "
                    "select its drive. Windows error"));
    case media:
        return std::string(translated(
            locale, "Not a Test Drive Unlimited PC disc. Missing file"));
    case version:
        return std::string(
            translated(locale, "This edition is not supported."));
    case missing:
        return std::string(translated(locale, "Incomplete disc. Missing file"));
    case layout:
        return std::string(translated(
            locale, "The contents of this disc are unreadable or unknown. Try "
                    "another copy of the game."));
    case program_read:
        return std::string(translated(
            locale, "Cannot read TestDriveUnlimited.exe. Check the disc and "
                    "file permissions."));
    case program_hash:
        return std::string(translated(
            locale, "Your program has the correct size but a different "
                    "fingerprint. Use the original Test Drive Unlimited PC "
                    "1.66 A program. Actual SHA-256"));
    case program_changed:
        return std::string(translated(
            locale, "The copied program differs from the disc. Installation "
                    "refused. Actual SHA-256"));
    case program_size:
        return std::string(translated(
            locale, "This program differs from the original PC 1.66 A file of "
                    "16,797,696 bytes. Actual size in bytes"));
    case language:
        return std::string(translated(
            locale, "Language unavailable on this disc. Choose another one."));
    case folder:
        return std::string(translated(
            locale, "Select a local folder with a short path and no links."));
    case system:
        return std::string(translated(
            locale, "System folder. Choose an empty personal folder."));
    case overlap:
        return std::string(translated(
            locale, "This folder overlaps the launcher, source or another game "
                    "copy."));
    case occupied:
        return std::string(translated(
            locale, "Choose an empty folder or resume an interrupted "
                    "installation in its original folder."));
    case launcher_space:
        return std::string(translated(
            locale, "Not enough room to prepare the game. Free MiB needed on "
                    "the launcher drive"));
    case space:
        return std::string(
            translated(locale, "Not enough space. Free MiB needed"));
    case write:
        return std::string(translated(
            locale, "Cannot write. Check the folder and its permissions."));
    case cabinet:
        return std::string(translated(
            locale, "Damaged or incomplete archive. Check the disc."));
    case integrity:
        return std::string(translated(
            locale, "The copied files differ from version 1.66 A. Use a new "
                    "folder."));
    case patch:
        return std::string(translated(
            locale, "The official 1.66A patch is needed too: add it on line 2, "
                    "then Install, or Resume if files are already copied. "
                    "Missing"));
    case patch_file:
        return std::string(translated(
            locale, "This is not the expected official patch. If it is in a "
                    "ZIP, extract it first. Expected file: "
                    "TestDriveUnlimited_USRetailandDigitalDistribution_Patch_"
                    "Ver1.66A.exe"));
    case incomplete:
        return std::string(translated(
            locale, "The good files are kept, but this copy lacks some "
                    "originals. Choose another copy on line 1, then Resume. "
                    "Missing"));
    case cancelled:
        return std::string(translated(
            locale, "Installation stopped. Select Resume to continue in the "
                    "same folder."));
    }
    return {};
}

namespace {
std::string rejection(RootRefusal why, Language locale) {
    using enum RootRefusal;
    switch (why) {
    case none:
        return {};
    case occupied:
        return std::string(translated(
            locale, "Folder already exists or its parent is inaccessible."));
    case system_folder:
        return std::string(
            translated(locale, "Choose a location outside system folders."));
    case not_enough_space:
        return std::string(
            translated(locale, "Not enough space. Choose another drive."));
    case contains_game:
    case inside_game:
        return std::string(translated(
            locale, "Choose a location separate from your original game."));
    case contains_documents:
    case inside_documents:
        return std::string(
            translated(locale, "Choose a location outside Documents."));
    case reparse_point:
        return std::string(
            translated(locale, "Links and junctions are not supported."));
    case not_fixed_volume:
        return std::string(translated(locale, "Choose a local fixed drive."));
    case too_long:
        return std::string(
            translated(locale, "Paths are limited to 120 characters."));
    case not_printable_ascii:
        return std::string(
            translated(locale, "Use a plain ASCII path without spaces."));
    default:
        return std::string(translated(locale, "Choose a valid local folder."));
    }
}

std::string space_text(std::uint64_t amount, bool roundUp) {
    constexpr auto mib = 1ULL << 20;
    return std::to_string(amount / mib +
                          (roundUp && amount % mib != 0 ? 1 : 0));
}
} // namespace

void DiscPage::choose_root(const disc::Path& path) {
    if ((proposed_destination || request.destination.empty()) &&
        request.launcher != path) {
        proposed_destination = true;
        request.destination = disc::suggest_extraction(path);
    }
    request.launcher = path;
    const auto candidate = root_facts(path);
    available = candidate.free_bytes;
    required = disc::bytes + (1ULL << 30);
    if (!direct_copy && !request.source.empty() &&
        !request.destination.empty() &&
        _wcsicmp(request.destination.root_name().c_str(),
                 path.root_name().c_str()) == 0)
        required += disc::bytes + disc::margin;
    refusal = check_new_root(candidate,
                             request.source == request.source.root_path()
                                 ? disc::Path{}
                                 : request.source,
                             documents, required);
    if (folders_overlap(path, request.known_game))
        refusal = RootRefusal::inside_game;
}

void DiscPage::choose_source(const disc::Path& path) {
    copy_note.clear();
    request.source = path;
    installed.clear();
    direct_copy = false;
    const auto choice =
        std::ranges::find(found.choices, path, &disc::Candidate::source);
    if (choice != found.choices.end()) {
        direct_copy = choice->installed;
        if (choice->kind == disc::Kind::recognized || direct_copy)
            request.patch.clear();
        else if (request.patch.empty())
            request.patch = found.patch;
        for (std::size_t i = 0; i < std::size(disc::languages); ++i) {
            if (std::ranges::find(choice->available,
                                  disc::languages[language].id) !=
                choice->available.end())
                break;
            language = (language + 1) % std::size(disc::languages);
        }
    }
    if (first_install)
        choose_root(request.launcher);
}

void DiscPage::previewed(const disc::CopyPreview& preview) {
    checking_copy = false;
    cancelling = false;
    setup(!direct_copy && request.destination.empty() ? 2 : 4);
    if (!preview.valid) {
        cursor = 0;
        request.source.clear();
        direct_copy = false;
        message = disc_reason(disc::Issue::media, locale);
        return;
    }
    copy_note = local_format(
        locale, "Quick size check: {} missing, {} different, {} unreadable.",
        preview.missing, preview.changed, preview.unreadable);
    if (preview.modified_program) {
        if (preview.program_bytes == 12'263'424) {
            copy_note += " ";
            copy_note += translated(
                locale, "Modified game, likely a mod pack or a repack. Use an "
                        "original copy "
                        "or try the official patch if the other files match.");
        }
        direct_copy = false;
        if (request.patch.empty()) {
            copy_note += " ";
            copy_note += translated(
                locale, "Select the extracted official 1.66 A patch.");
            cursor = 1;
        }
    }
    message.clear();
    if (first_install)
        choose_root(request.launcher);
}

void DiscPage::discovered(disc::Discovery result) {
    found = std::move(result);
    cancelling = false;
    message.clear();
    automatic = true;
    for (const auto& option : found.choices)
        if (option.installed) {
            request.known_game = option.source;
            break;
        }
    setup(0);
    if (!found.choices.empty()) {
        choose_source(found.choices.front().source);
        if (found.choices.front().needs_patch && request.patch.empty()) {
            cursor = 1;
            message = std::string(translated(
                locale, "Select the extracted official 1.66 A patch."));
        } else if (direct_copy || !request.destination.empty())
            cursor = 4;
        else
            cursor = 2;
    } else {
        request.patch = found.patch;
        message = std::string(translated(
            locale, "Select your DVD, ISO image or installed game. Add the "
                    "official 1.66 A patch if needed."));
    }
}

void DiscPage::setup(std::size_t row) {
    cursor = row;
    view = View::setup;
    items.clear();
    directory.clear();
}

void DiscPage::browse(const disc::Path& path) {
    namespace fs = std::filesystem;
    const bool source = view == View::source;
    const bool parent = view == View::parent;
    const bool target = view == View::destination || parent;
    std::vector<Item> next;
    next.push_back({{}, false, std::string(translated(locale, "Back"))});
    const bool given = view == View::patch && !request.patch.empty();
    if (given)
        next.push_back({{}, true, std::string(translated(locale, "No patch"))});
    try {
        if (path.empty()) {
            if (source)
                for (const auto& option : found.choices)
                    next.push_back({option.source, true, shown(option.source)});
            if (view == View::patch && !found.patch.empty())
                next.push_back({found.patch, true, shown(found.patch)});
            if (parent && !suggested.empty())
                next.push_back({suggested.parent_path(), true,
                     (std::string(translated(locale, "Suggested   "))) +
                                    shown(suggested)});
            const auto mask = GetLogicalDrives();
            for (unsigned i = 0; i < 26; ++i) {
                if (!(mask & (1u << i)))
                    continue;
                const fs::path drive =
                    std::wstring(1, static_cast<wchar_t>(L'A' + i)) + L":\\";
                const auto type = GetDriveTypeW(drive.c_str());
                if (source && type == DRIVE_CDROM)
                    next.push_back(
                        {drive, true,
                                    shown(drive) + (std::string(translated(
                                                       locale, "   Disc")))});
                else if (type == DRIVE_FIXED ||
                         (!parent && type == DRIVE_REMOVABLE))
                    next.push_back({drive, false, shown(drive)});
            }
        } else {
            if (!is_plain_directory(path)) {
                message = disc_reason(disc::Issue::folder, locale);
                return;
            }
            if (target && (parent || path != path.root_path()))
                next.push_back(
                    {path, true,
                     std::string(translated(locale, "Choose this folder"))});
            if (source && path != path.root_path() &&
                is_plain_directory(path / L"Euro" / L"Bnk"))
                next.push_back({path, true,
                                std::string(translated(
                                    locale, "Choose this installed game"))});
            if (target && !parent && !path_exists(path / kNewFolder))
                next.push_back({path / kNewFolder, true,
                                std::string(translated(
                                    locale, "Create a folder here:  ")) +
                                    narrow(kNewFolder),
                                true});
            const auto first = static_cast<std::ptrdiff_t>(next.size());
            for (const auto& item : fs::directory_iterator(path)) {
                const auto& file = item.path();
                if (ascii_lower(shown(file.filename())).find("securom") !=
                    std::string::npos)
                    continue;
                const auto attr = GetFileAttributesW(file.c_str());
                if (attr == INVALID_FILE_ATTRIBUTES ||
                    attr &
                        (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_SYSTEM))
                    continue;
                if (attr & FILE_ATTRIBUTE_DIRECTORY)
                    next.push_back({file, false, shown(file.filename())});
                else if (!target && ascii_lower(shown(file.extension())) ==
                                        (source ? ".iso" : ".exe"))
                    next.push_back({file, true, shown(file.filename())});
            }
            std::sort(
                next.begin() + first, next.end(),
                [](const auto& a, const auto& b) { return a.label < b.label; });
        }
        directory = path;
        items = std::move(next);
        cursor = std::min<std::size_t>(items.size() - 1, given ? 2 : 1);
        message.clear();
    } catch (const std::exception&) {
        message = std::string(translated(locale, "Cannot open this folder."));
    }
}

std::size_t DiscPage::count() const {
    switch (view) {
    case View::source:
    case View::patch:
    case View::destination:
    case View::parent:
        return items.size();
    case View::running:
    case View::searching:
        return 1;
    case View::finished:
        return 2;
    case View::setup:
        return 7;
    }
    return 0;
}
std::vector<DiscPage::Row> DiscPage::rows(std::size_t first,
                                          std::size_t limit) const {
    if (view == View::running || view == View::searching)
        return {{cancelling ? (std::string(translated(locale, "Stopping")))
                            : (std::string(translated(locale, "Cancel"))),
                 {},
                 "\uE711",
                 !cancelling}};
    if (view == View::finished)
        return {{std::string(translated(locale, "Prepare game")),
                 {},
                 {},
                 true,
                 true},
                {std::string(translated(locale, "Back")), {}, "\uE72B"}};
    if (view == View::setup) {
        const std::string empty =
            std::string(translated(locale, "Not chosen yet"));
        const std::string resume_label =
            std::string(translated(locale, "Resume a stopped installation"));
        const bool ready = (!first_install || refusal == RootRefusal::none) &&
                           ((first_install && request.source.empty()) ||
                            (!request.source.empty() &&
                             (direct_copy || !request.destination.empty())));
        return {
            {std::string(translated(locale, "1.  Disc, ISO or installed game")),
             request.source.empty() ? empty : shown(request.source), "\uE958"},
            {std::string(translated(locale, "2.  Official 1.66A patch")),
             !request.patch.empty() ? shown(request.patch.filename())
                 : std::string(
                       translated(locale, "Only if the copy is not 1.66 A")),
             "\uE896"},
            {std::string(
                 translated(locale, "3.  Empty folder to install the game to")),
             direct_copy
                 ? (std::string(translated(locale, "Already installed")))
             : request.destination.empty() ? empty
                                           : shown(request.destination),
             "\uE8B7"},
            {std::string(translated(locale, "4.  Game language")),
             std::string(disc::languages[language].name), "\uE774", true, false,
             true},
            {first_install && request.source.empty()
                 ? (std::string(translated(locale, "Install launcher only")))
                 : std::string(translated(locale, "Install")),
             {},
             {},
             ready,
             true},
            first_install
                ? Row{std::string(translated(locale, "Game copy and launcher")),
                      request.launcher.empty()
                          ? empty
                          : shown(request.launcher / L"jeu"),
                      "\uE8B7"}
                : Row{resume_label, {}, "\uE72C", ready},
            first_install && !direct_copy && !request.source.empty()
                ? Row{resume_label,
                      {},
                      "\uE72C",
                      ready || (refusal == RootRefusal::not_enough_space &&
                                !request.destination.empty() &&
                                available >= disc::bytes + (1ULL << 30))}
                : Row{std::string(translated(locale, "Back")), {}, "\uE72B"}};
    }
    std::vector<Row> result;
    for (std::size_t i = first; i < items.size() && i < first + limit; ++i) {
        const auto& item = items[i];
        std::string_view icon = "\uE8B7"; // a folder
        if (i == 0)
            icon = "\uE72B"; // back
        else if (item.create)
            icon = "\uE8F4"; // new folder
        else if (item.select)
            icon = item.path.empty()      ? "\uE711"
                   : view == View::patch  ? "\uE896"
                   : view != View::source ? "\uE73E"
                   : is_folder(item.path) ? "\uE73E"
                                          : "\uE958";
        else if (item.path == item.path.root_path())
            icon = "\uEDA2"; // a drive
        result.push_back({item.label, {}, icon});
    }
    return result;
}
std::string DiscPage::hint() const {
    if (checking_copy)
        return std::string(translated(locale, "Reading the copy…"));
    if (view == View::setup && message.empty() && !copy_note.empty() &&
        (!first_install || refusal == RootRefusal::none))
        return copy_note;
    if (view == View::searching)
        return std::string(translated(
            locale, "Looking for discs, ISO images and the 1.66 A patch…"));
    if (view == View::parent)
        return (std::string(translated(
                   locale, "Select the parent of the new folder   "))) +
               shown(directory / kRootFolderName);
    if (first_install && view == View::setup) {
        const auto info =
            refusal == RootRefusal::none ? message : rejection(refusal, locale);
        return (info.empty()
                    ? (std::string(translated(
                          locale, "Your original is kept. Install also "
                                  "prepares your playable copy.")))
                             : info) +
               "\n" + space_text(required, true) +
               (std::string(translated(locale, " MiB required   "))) +
               space_text(available, false) +
               (std::string(translated(locale, " MiB free")));
    }
    if (!message.empty())
        return message;
    if (view == View::running) {
        const auto step = static_cast<disc::Step>(progress / 101);
        if (step == disc::Step::reading)
            return std::string(translated(locale, "Reading the copy…"));
        if (step == disc::Step::planning)
            return std::string(translated(locale, "Checking folder…"));
        const bool verify = step == disc::Step::checking;
        return std::string(
                   verify
                       ? (std::string(translated(locale, "Verifying files   ")))
                       : (std::string(translated(locale, "Copying   ")))) +
               std::to_string(progress % 101) + " %";
    }
    if (view == View::finished)
        return (std::string(translated(locale, "Files extracted to "))) +
               shown(installed) +
               (std::string(translated(
                   locale,
                   ". Prepare checks the program and creates a playable copy "
                   "in "))) +
               shown(request.launcher);
    if (view == View::source)
        return (std::string(
                   translated(locale, "Disc, ISO file or game folder   "))) +
               shown(directory);
    if (view == View::patch)
        return (std::string(
                   translated(locale, "Official 1.66A patch, extracted   "))) +
               shown(directory);
    if (view == View::destination)
        return (std::string(translated(locale, "Installation folder   "))) +
               shown(directory);
    return std::string(translated(
        locale, "Your copy is never changed. The game files are compared with "
                "version 1.66 A. Allow 8 GiB in an empty folder and 9 GiB for "
                "the launcher copy. Enter your key in the game."));
}
DiscPage::Action DiscPage::input(Input button) {
    using enum Action;
    const bool back = button == Input::back;
    const bool accept = button == Input::activate;
    const bool browsing = view == View::source || view == View::patch ||
                          view == View::destination || view == View::parent;
    if (view == View::running || view == View::searching) {
        if (back || accept) {
            cancelling = true;
            return cancel;
        }
        return none;
    }
    const auto n = count();
    if (button == Input::up && cursor)
        --cursor;
    if (button == Input::down && cursor + 1 < n)
        ++cursor;
    if (browsing &&
        (button == Input::previous_page || button == Input::scroll_up))
        cursor = cursor > page_rows ? cursor - page_rows : 0;
    if (browsing && n &&
        (button == Input::next_page || button == Input::scroll_down))
        cursor = std::min(n - 1, cursor + page_rows);
    if (back || (accept && browsing && cursor == 0)) {
        if (!browsing)
            open = false;
        else if (directory.empty())
            setup(view == View::parent   ? 5
                  : view == View::source ? 0
                  : view == View::patch  ? 1
                                         : 2);
        else
            browse(directory == directory.root_path()
                       ? disc::Path{}
                       : directory.parent_path());
        return none;
    }
    if (view == View::setup && cursor == 3 &&
        (accept || button == Input::left || button == Input::right)) {
        constexpr auto total = std::size(disc::languages);
        language = (language + (button == Input::left ? total - 1 : 1)) % total;
        message.clear();
        return none;
    }
    if (!accept || cursor >= n)
        return none;
    message.clear();
    if (browsing) {
        const auto item = items[cursor];
        if (!item.select)
            browse(item.path);
        else if (view == View::source) {
            choose_source(item.path);
            setup(!direct_copy && request.destination.empty() ? 2 : 4);
            if (item.path != item.path.root_path() &&
                is_plain_directory(item.path)) {
                checking_copy = true;
                view = View::searching;
                return preview;
            }
        } else if (view == View::parent) {
            choose_root(item.path / kRootFolderName);
            setup(refusal == RootRefusal::none ? 4 : 5);
        } else if (view == View::patch) {
            if (!item.path.empty()) {
                const auto leaf = ascii_lower(shown(item.path.filename()));
                const bool game_file = leaf == "testdriveunlimited.exe" ||
                                       leaf == "testdriveunlimited.bak.exe";
                bool valid = false;
                try {
                    valid = !game_file && disc::UpdatePatch{}.open(item.path);
                } catch (...) {
                }
                if (!valid) {
                    request.patch.clear();
                    setup(1);
                    message =
                        game_file
                            ? std::string(translated(
                                  locale,
                                  "This is the game program, not the patch. "
                                  "Select the official 1.66 A patch."))
                            : disc_reason(disc::Issue::patch_file, locale);
                    return none;
                }
            }
            request.patch = item.path;
            if (!item.path.empty())
                direct_copy = false;
            if (first_install)
                choose_root(request.launcher);
            setup(request.destination.empty() ? 2 : 4);
        } else {
            // Refused before the folder is made: nothing is left in a game
            // folder. A disc or an ISO file overlaps nothing here.
            if (below_game_folder(item.path) ||
                folders_overlap(item.path, request.known_game) ||
                (is_plain_directory(request.source) &&
                 request.source != request.source.root_path() &&
                 folders_overlap(item.path, request.source))) {
                message = disc_reason(disc::Issue::overlap, locale);
                return none;
            }
            std::string error;
            if (item.create && !ensure_plain_directory(item.path, error)) {
                message = disc_reason(disc::Issue::write, locale);
                return none;
            }
            request.destination = item.path;
            proposed_destination = false;
            if (first_install)
                choose_root(request.launcher);
            setup(3);
        }
    } else if (view == View::finished) {
        if (!cursor)
            return prepare;
        open = false;
    } else if (first_install && cursor == 5) {
        view = View::parent;
        browse({});
    } else if (cursor < 3) {
        view = !cursor       ? View::source
               : cursor == 1 ? View::patch
                             : View::destination;
        browse({});
    } else if (cursor == 6 &&
               (!first_install || direct_copy || request.source.empty()))
        open = false;
    // On resume the installer subtracts files already verified.
    else if (first_install && refusal != RootRefusal::none &&
             !(cursor == 6 && refusal == RootRefusal::not_enough_space &&
               !request.destination.empty() &&
               available >= disc::bytes + (1ULL << 30))) {
        cursor = 5;
    } else if (first_install && request.source.empty()) {
        return prepare;
    } else if (direct_copy && cursor == 4) {
        installed = request.source;
        request.language = disc::languages[language].id;
        return prepare;
    } else if (request.source.empty() || request.destination.empty()) {
        message = std::string(
            translated(locale, "Choose your copy and an installation folder."));
    } else {
        request.resume = cursor == (first_install ? 6u : 5u);
        request.language = disc::languages[language].id;
        view = View::running;
        cancelling = false;
        progress = 0;
        cursor = 0;
        return install;
    }
    return none;
}
void DiscPage::finish(const disc::Result& result) {
    if (result.issue == disc::Issue::none && !result.installed.empty()) {
        installed = result.installed;
        view = View::finished;
        cursor = 0;
        message.clear();
    } else {
        using enum disc::Issue;
        setup(result.issue == cancelled ? (first_install ? 6 : 5)
              : result.issue == patch || result.issue == patch_file ? 1
                                                                    : 0);
        message = disc_reason(result.issue, locale);
        if (!result.detail.empty())
            message += "   " + result.detail;
    }
}
} // namespace tdur::launcher
