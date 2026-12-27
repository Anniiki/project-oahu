#pragma once

#include "tdur/launcher/disc_install.hpp"

namespace tdur::launcher::disc {
struct Candidate {
    Path source;
    Kind kind;
    std::vector<unsigned> available;
    bool needs_patch = false;
    bool installed = false;
};
struct Discovery {
    std::vector<Candidate> choices;
    Path patch;
    bool cancelled = false;
};
struct Sources {
    std::vector<Path> optical, folders, images, patches;
};
using Probe = std::function<Media(const Request&, const std::atomic<bool>&)>;
using CheckPatch = std::function<bool(const Path&)>;
Discovery select_sources(const Sources& sources,
                         const std::atomic<bool>& cancel, const Probe& probe,
                         const CheckPatch& valid);
Discovery discover(const Path& launcher, const std::atomic<bool>& cancel);
} // namespace tdur::launcher::disc
