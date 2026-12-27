#include "tdur/launcher/disc_install.hpp"
#include "tdur/game/installation.hpp"
#include <algorithm>
#include <exception>

namespace tdur::launcher::disc {
namespace {
bool usable(const Media& media) {
    return media.result.issue == Issue::none &&
           (media.kind == Kind::recognized || media.kind == Kind::repairable);
}
} // namespace

Media classify(const Catalog& c) {
    if (!c.title)
        return {Kind::not_game, {Issue::media, c.missing}, {}};
    if (!c.edition)
        return {Kind::other_version, {Issue::version}, {}};
    if (!c.missing.empty())
        return {Kind::modified, {Issue::missing, c.missing}, {}};
    if (c.program_size != game::audited_executable_size)
        return {Kind::modified,
                {Issue::program_size, std::to_string(c.program_size)},
                {}};
    if (c.program_sha256 != game::audited_executable_sha256)
        return {Kind::modified, {Issue::program_hash, c.program_sha256}, {}};
    if (c.files != count || c.total != bytes ||
        c.layout !=
            "c9de349cf62178f9250ceab6c3932b4cc6aaf64f746a347c8fc3803784013882")
        return {Kind::modified, {Issue::layout}, {}};
    return {Kind::recognized, {}, c.available};
}

Plan plan(const Media& media, const Destination& d, const Request& r) {
    if (!usable(media))
        return {media.result};
    if (std::ranges::find(media.languages, r.language) ==
            media.languages.end() ||
        !std::ranges::any_of(languages,
                             [&](const auto& l) { return l.id == r.language; }))
        return {{Issue::language, std::to_string(r.language)}};
    if (!d.plain)
        return {{Issue::folder}};
    if (d.system)
        return {{Issue::system}};
    if (d.overlap)
        return {{Issue::overlap}};
    if (r.resume ? !d.resumable : !d.empty)
        return {{Issue::occupied}};
    const auto needed =
        bytes + margin - (r.resume ? std::min(bytes, d.reusable) : 0);
    if (d.available < needed)
        return {{Issue::space, std::to_string((needed + 1048575) / 1048576)},
                needed};
    // The existing preparation makes its own copy and keeps a GiB free.
    if (!r.launcher.empty()) {
        const auto copy = bytes + (1ULL << 30);
        const auto total = copy + (d.same_volume ? needed : 0);
        if (d.launcher_free < total)
            return {{Issue::launcher_space,
                     std::to_string((total + 1048575) / 1048576)},
                    total};
    }
    return {{}, needed};
}

Result install(Port& port, const Request& r, const std::atomic<bool>& cancel,
               const Report& report) {
    try {
        if (cancel)
            return {Issue::cancelled};
        report({Step::reading, 0});
        const auto media = port.inspect(r, cancel);
        if (cancel)
            return {Issue::cancelled};
        if (!usable(media))
            return media.result;
        report({Step::planning, 0});
        const auto prepared = plan(media, port.destination(r), r);
        if (prepared.result.issue != Issue::none)
            return prepared.result;
        if (cancel)
            return {Issue::cancelled};
        report({Step::extracting, 0});
        auto result = port.extract(r, cancel, report);
        if (result.issue != Issue::none)
            return result;
        if (cancel)
            return {Issue::cancelled};
        report({Step::checking, 0});
        result = port.verify(r, cancel, report);
        if (result.issue != Issue::none)
            return result;
        if (cancel)
            return {Issue::cancelled};
        result = port.publish(r);
        if (result.issue == Issue::none)
            report({Step::ready, 100});
        return result;
    } catch (const std::exception&) {
        return {cancel ? Issue::cancelled : Issue::write};
    }
}
} // namespace tdur::launcher::disc
