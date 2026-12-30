#include "disc_page.hpp"
#include "tdur/game/installation.hpp"
#include "tdur/launcher/disc_install.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/update_patch.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace tdur::launcher::disc;

namespace {
int errors = 0;
void check(bool value, const char* name) {
    if (!value) {
        ++errors;
        std::cerr << name << '\n';
    }
}
Catalog valid() {
    return {true,
            true,
            {},
            16797696,
            bytes,
            count,
            "c9de349cf62178f9250ceab6c3932b4cc6aaf64f746a347c8fc3803784013882",
            tdur::game::audited_executable_sha256,
            {1033, 1036}};
}
struct Fake final : Port {
    std::string calls;
    Catalog catalog = valid();
    Destination target{true, false, false, true, false, bytes + margin, 0};
    std::atomic<bool> stop = false;
    Issue fail = Issue::none;
    char interrupt = ' ';
    Issue refusal = Issue::none;
    bool other = false;
    Media inspect(const Request&, const std::atomic<bool>&) override {
        calls += "I";
        if (interrupt == 'I')
            stop = true;
        if (other)
            return {Kind::repairable, {refusal}, {1033, 1036}};
        return classify(catalog);
    }
    Destination destination(const Request&) override {
        calls += "D";
        return target;
    }
    Result extract(const Request&, const std::atomic<bool>&,
                   const Report& report) override {
        calls += "E";
        report({Step::extracting, 15});
        if (interrupt == 'E')
            stop = true;
        if (fail == Issue::write)
            throw std::runtime_error("disk");
        return {fail == Issue::cabinet || fail == Issue::incomplete
                    ? fail
                    : Issue::none};
    }
    Result verify(const Request&, const std::atomic<bool>&,
                  const Report&) override {
        calls += "V";
        if (interrupt == 'V')
            stop = true;
        return {fail == Issue::integrity ? fail : Issue::none};
    }
    Result publish(const Request& r) override {
        calls += "P";
        return {Issue::none, {}, r.destination / folder};
    }
    Result run(const Request& r = {}) {
        calls.clear();
        return install(*this, r, stop,
                       [](Progress p) { check(p.percent <= 100, "percent"); });
    }
};
} // namespace
int main() {
    check(classify({}).kind == Kind::not_game, "unrelated");
    auto c = valid();
    c.edition = false;
    check(classify(c).kind == Kind::other_version, "edition");
    c = valid();
    c.missing = "Data2.cab";
    check(classify(c).result.detail == c.missing, "missing");
    c = valid();
    c.layout[0] = '0';
    check(classify(c).kind == Kind::modified, "substitution");
    c = valid();
    --c.files;
    check(classify(c).result.issue == Issue::layout, "incomplete");
    Fake f;
    {
        using tdur::launcher::sha256_of;
        using tdur::launcher::to_hex;
        std::string program(tdur::game::audited_executable_size, 'x');
        const auto original = to_hex(sha256_of(program));
        program[program.size() / 2] = 'y';
        f.catalog.program_sha256 = to_hex(sha256_of(program));
        check(f.catalog.program_size == program.size() &&
                  f.catalog.program_sha256 != original,
              "one byte changed at constant length");
        const auto changed = classify(f.catalog);
        check(changed.kind == Kind::modified &&
                  changed.result.issue == Issue::program_hash &&
                  changed.result.detail == f.catalog.program_sha256,
              "wrong digest");
        check(f.run().issue == Issue::program_hash && f.calls == "I",
              "no destination, extract, verify or publish");
    }
    f.catalog = valid();
    --f.catalog.program_size;
    check(f.run().issue == Issue::program_size && f.calls == "I", "program");
    f.catalog = valid();
    Request r;
    r.language = 1031;
    check(f.run(r).issue == Issue::language && f.calls == "ID", "language");
    r.language = 1036;
    for (const auto problem : {Issue::folder, Issue::system, Issue::overlap,
                               Issue::occupied, Issue::space}) {
        f.target = {problem != Issue::folder,
                    problem == Issue::system,
                    problem == Issue::overlap,
                    problem != Issue::occupied,
                    false,
                    bytes + margin - (problem == Issue::space ? 1ULL : 0ULL),
                    0};
        check(f.run(r).issue == problem && f.calls == "ID",
              "refuse before copy");
    }
    f.target = {true,  false,          false, true,
                false, bytes + margin, 0,     bytes + (1ULL << 30),
                true};
    r.launcher = L"X:\\Launcher";
    check(f.run(r).issue == Issue::launcher_space && f.calls == "ID",
          "two copies on one drive");
    f.target.same_volume = false;
    check(f.run(r).issue == Issue::none, "space on separate drives");
    r.launcher.clear();
    f.target = {true, false, false, false, true, margin, bytes};
    check(f.run(r).issue == Issue::occupied, "resume requires consent");
    r.resume = true;
    check(f.run(r).installed == r.destination / folder && f.calls == "IDEVP",
          "verified resume");
    for (char step : {'I', 'E', 'V'}) {
        Fake cancel;
        cancel.interrupt = step;
        check(cancel.run().issue == Issue::cancelled &&
                  cancel.calls.back() == step,
              "stop before commit");
    }
    for (auto reason : {Issue::write, Issue::cabinet, Issue::integrity}) {
        Fake refusal;
        refusal.fail = reason;
        check(refusal.run().issue == reason && !refusal.calls.contains('P'),
              "no publish on error");
    }
    {
        // Another copy: the update first, then every file, or nothing.
        Fake copy;
        copy.other = true;
        copy.refusal = Issue::patch;
        check(copy.run().issue == Issue::patch && copy.calls == "I",
              "ask for the update before anything");
        copy.refusal = Issue::none;
        copy.fail = Issue::incomplete;
        check(copy.run().issue == Issue::incomplete && copy.calls == "IDE",
              "no publish while files are missing");
        copy.fail = Issue::none;
        check(copy.run().issue == Issue::none && copy.calls == "IDEVP",
              "completed copy");
    }
    {
        // Stored without the complement, fixed and dynamic codes.
        using Bytes = std::vector<std::uint8_t>;
        Bytes out;
        const Bytes stored{0x01, 0x03, 0x00, 'T', 'D', 'U'};
        check(inflate_update(stored, 3, out) && out == Bytes{'T', 'D', 'U'},
              "stored block");
        check(!inflate_update(stored, 2, out) &&
                  !inflate_update(stored, 4, out) &&
                  !inflate_update(std::span(stored).first(5), 3, out),
              "stored block limits");
        const Bytes fixed{0x4b, 0x4c, 0x4a, 0x4e, 0x4c, 0x4a, 0x06, 0x00};
        check(inflate_update(fixed, 6, out) &&
                  std::string(out.begin(), out.end()) == "abcabc",
              "fixed codes");
        check(!inflate_update({}, 0, out) &&
                  !inflate_update(Bytes{0x07}, 0, out),
              "refused stream");
        for (const auto& file : patch_files())
            check(UpdatePatch::holds(file.path), "update table");
        check(original_list_ready(), "embedded list of the 1.66 A files");
        UpdatePatch update;
        check(patch_files().size() == 28 && !update.open(L"Z:\\none.exe") &&
                  !update.unpack("euro\\bnk\\bnk1.map", 165845, out),
              "no update given");
    }
    Fake success;
    std::vector<Step> seen;
    auto done = install(success, {}, success.stop,
                        [&](Progress p) { seen.push_back(p.step); });
    check(done.issue == Issue::none &&
              seen == std::vector{Step::reading, Step::planning,
                                  Step::extracting, Step::extracting,
                                  Step::checking, Step::ready},
          "complete");
    using tdur::launcher::DiscPage;
    using tdur::launcher::Input;
    using Action = DiscPage::Action;
    {
        Sources sources;
        std::atomic<bool> cancel = false;
        unsigned reads = 0;
        const auto inspect = [&](const Request& request,
                                 const std::atomic<bool>&) {
            ++reads;
            if (request.source == L"old.iso")
                return Media{Kind::repairable, {Issue::patch}, {1033}};
            auto media = valid();
            if (request.source == L"wrong.iso")
                media.program_sha256 = "bad";
            if (request.source == L"stop.iso")
                cancel = true;
            return classify(media);
        };
        const auto discover_local = [&] {
            return select_sources(
                sources, cancel, inspect,
                [](const Path& file) { return file == L"verified.exe"; });
        };
        check(discover_local().choices.empty() && reads == 0,
              "no local source");
        sources.images = {L"wrong.iso", L"old.iso"};
        sources.patches = {L"TestDriveUnlimited.bak.exe", L"wrong.exe"};
        check(discover_local().choices.empty(),
              "bad image and missing verified patch");
        sources.images.push_back(L"current.iso");
        sources.patches.push_back(L"verified.exe");
        const auto found = discover_local();
        check(found.choices.size() == 2 &&
                  found.choices.front().source == L"current.iso" &&
                  found.choices.back().needs_patch &&
                  found.patch == L"verified.exe",
              "exact disc before repairable disc");
        DiscPage page;
        page.open = true;
        page.request.destination = L"empty";
        page.discovered(found);
        check(page.request.source == L"current.iso" &&
                  page.request.patch.empty() &&
                  page.input(Input::activate) == Action::install,
              "one confirmation");
        page.finish({Issue::cancelled});
        page.choose_source(L"old.iso");
        check(page.request.patch == L"verified.exe" &&
                  languages[page.language].id == 1033,
              "alternate source, language and patch");
        reads = 0;
        sources.images = {L"current.iso", L"stop.iso", L"last.iso"};
        const auto stopped = discover_local();
        check(stopped.cancelled && stopped.choices.empty() && reads == 2,
              "cancel discards prefill and stops probes");
        DiscPage first;
        first.open = true;
        first.first_install = true;
        first.cursor = 4;
        first.refusal = tdur::launcher::RootRefusal::not_enough_space;
        check(first.input(Input::activate) == Action::none && first.cursor == 5,
              "full drive returns to the location choice");
        first.refusal = tdur::launcher::RootRefusal::occupied;
        first.cursor = 4;
        check(first.input(Input::activate) == Action::none && first.cursor == 5,
              "existing folder refused");
        first.refusal = tdur::launcher::RootRefusal::none;
        first.request.source = L"current.iso";
        first.request.destination = L"new";
        first.finish({Issue::cancelled});
        check(first.input(Input::activate) == Action::install &&
                  first.request.resume,
              "resume from initial setup");
    }
    for (auto locale : tdur::launcher::kLanguages) {
        DiscPage picked;
        picked.select_language(locale);
        picked.open = true;
        picked.view = DiscPage::View::patch;
        picked.items = {{}, {L"TestDriveUnlimited.bak.exe", true, "program"}};
        picked.cursor = 1;
        picked.input(Input::activate);
        check(picked.request.patch.empty() && !picked.message.empty(),
              "A6 game program offered as patch");
        picked.view = DiscPage::View::source;
        picked.items = {{},
                        {std::filesystem::temp_directory_path(), true, "copy"}};
        picked.cursor = 1;
        check(picked.input(Input::activate) != Action::none,
              "A6 no check before copying");
        picked.previewed({3, 5, 0, true, true});
        const auto hint = picked.hint();
        const auto modified = tdur::launcher::translated(
            locale, "Modified game, likely a mod pack or a repack. Use an "
                    "original copy "
                    "or try the official patch if the other files match.");
        check(!hint.contains(modified) && hint.contains("1.66") &&
                  picked.cursor == 1,
              "A6 unknown version requests patch");
        check(hint.contains("3") && hint.contains("5") && !picked.direct_copy,
              "A6 count and remedy");
        picked.previewed({3, 5, 0, true, true, 12'263'424});
        check(picked.hint().contains(modified) && picked.cursor == 1,
              "A6 known size");
        picked.view = DiscPage::View::patch;
        picked.items = {{}, {L"other.exe", true, "other"}};
        picked.cursor = 1;
        picked.input(Input::activate);
        check(picked.request.patch.empty() && !picked.message.empty(),
              "A6 other invalid patch");
        DiscPage page;
        page.select_language(locale, "fr");
        page.open = true;
        page.cursor = 4;
        check(page.input(Input::activate) == Action::none &&
                  !page.message.empty(),
              "require both paths");
        page.request.source = L"X:\\";
        page.request.destination = L"Y:\\New";
        page.input(Input::up);
        page.input(Input::right);
        page.input(Input::down);
        check(page.input(Input::activate) == Action::install &&
                  page.request.language == 1033 && !page.request.resume,
              "start with language");
        check(page.input(Input::back) == Action::cancel && page.cancelling,
              "cancel from pad");
        page.finish({Issue::cancelled});
        check(page.input(Input::activate) == Action::install &&
                  page.request.resume,
              "explicit restart");
        page.finish({Issue::patch});
        check(page.cursor == 1 && !page.message.empty(), "show the patch row");
        page.finish({Issue::none, {}, page.request.destination / folder});
        check(page.open && page.view == DiscPage::View::finished &&
                  !page.hint().empty(),
              "ask before preparation");
        check(page.input(Input::activate) == Action::prepare,
              "consent to prepare");
        page.input(Input::back);
        check(!page.open, "leave page");
        for (unsigned i = 1; i <= static_cast<unsigned>(Issue::cancelled); ++i)
            check(!tdur::launcher::disc_reason(static_cast<Issue>(i), locale)
                       .empty(),
                  "translated refusal");
    }
    {
        // The browser makes the empty folder once chosen, never before.
        namespace fs = std::filesystem;
        const auto base =
            fs::canonical(fs::temp_directory_path()) /
            ("tdur-disc-page-" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(base / L"child");
        DiscPage page;
        page.open = true;
        page.view = DiscPage::View::destination;
        page.directory = base / L"child";
        page.input(Input::back);
        const auto made = base / L"TDU Oahu";
        check(page.items.size() == 4 && page.cursor == 1 &&
                  page.items[2].path == made && !fs::exists(made),
              "offer a new folder");
        page.input(Input::down);
        page.input(Input::activate);
        check(page.view == DiscPage::View::setup &&
                  page.request.destination == made && fs::is_empty(made),
              "make the folder");
        page.view = DiscPage::View::destination;
        page.directory = base / L"child";
        page.input(Input::back);
        check(page.items.size() == 4 && !page.items[2].create,
              "existing folder listed once");
        // Inside the source, a known game or a game the launcher does not
        // know yet: refused, and nothing is made.
        for (const int where : {0, 1, 2}) {
            DiscPage inner;
            inner.open = true;
            inner.view = DiscPage::View::destination;
            if (where == 0)
                inner.request.source = base;
            else if (where == 1)
                inner.request.known_game = base;
            else
                fs::create_directories(base / L"Euro" / L"Bnk");
            inner.directory = base / L"child" / L"below";
            inner.input(Input::back);
            const auto refused = base / L"child" / L"TDU Oahu";
            check(inner.items.size() == 3 && inner.items[2].path == refused,
                  "offer below the game");
            inner.input(Input::down);
            inner.input(Input::activate);
            check(inner.view == DiscPage::View::destination &&
                      !inner.message.empty() &&
                      inner.request.destination.empty() && !fs::exists(refused),
                  "nothing made inside a game folder");
        }
        std::string error;
        const auto program = base / "TestDriveUnlimited.exe";
        check(tdur::launcher::write_new_file(program, "synthetic", error),
              "fake program");
        std::atomic<bool> stop = false;
        const auto report = preview_copy(base, stop);
        check(report.valid && report.modified_program && report.changed == 1 &&
                  report.missing > 6000,
              "A6 absent and different");
        stop = true;
        check(!preview_copy(base, stop).valid, "A6 cancel");
        fs::remove(program);
        fs::remove_all(base / L"Euro");
        // Beside the source and the known game: accepted.
        DiscPage beside;
        beside.open = true;
        beside.view = DiscPage::View::destination;
        beside.request.source = base / L"TDU";
        beside.request.known_game = base / L"child" / L"TDU Oah";
        fs::create_directories(beside.request.source);
        beside.directory = base / L"child" / L"below";
        beside.input(Input::back);
        beside.input(Input::down);
        beside.input(Input::activate);
        check(beside.view == DiscPage::View::setup &&
                  beside.request.destination == base / L"child" / L"TDU Oahu" &&
                  fs::is_empty(beside.request.destination),
              "folder beside a game accepted");
        std::error_code ignored;
        fs::remove_all(base, ignored);
    }
    return errors ? 1 : 0;
}
