#pragma once
#include "tdur/launcher/options.hpp"

#include <string>
#include <string_view>

namespace tdur::launcher {

// Same vocabulary for the window and the shareable test report.
// Never copy a path or a driver string from a session into either.
inline std::string renderer_status(std::string_view code, bool french,
                                   Language locale = Language::english) {
    if (code.empty())
        return {};
    if (code == "active")
        return std::string(
            french ? "Rendu direct actif."
                   : translated(locale, "Direct rendering active."));
    if (code == "doubt")
        return std::string(
            french ? "Rendu direct interrompu. Un nouvel essai est prévu."
                   : translated(
                         locale,
                         "Direct rendering interrupted. One retry remains."));
    if (code == "lost-once")
        return std::string(
            french ? "La carte graphique s'est bloquée. Le rendu direct reste "
                     "actif, avec un relevé."
                   : translated(locale,
                                "The graphics card stopped responding. Direct "
                                "rendering stays on, with a report."));
    if (code == "retry")
        return std::string(french
                               ? "Nouvel essai au prochain lancement."
                               : translated(locale, "Retry at next launch."));
    const bool next = code.starts_with("next-");
    const bool forced = code.starts_with("forced-");
    code.remove_prefix(next ? 5 : forced ? 7 : 0);
    struct Reason {
        std::string_view key;
        const char* fr;
        const char* en;
    };
    constexpr Reason reasons[] = {
        {"cache", "programmes indisponibles", "shaders unavailable"},
        {"runtime", "D3D12 indisponible", "D3D12 unavailable"},
        {"level", "niveau D3D12 insuffisant", "unsupported D3D12 level"},
        {"adapter", "carte non identifiée", "unknown adapter"},
        {"driver", "pilote non identifié", "unknown driver"},
        {"shader", "modèle de shader insuffisant", "unsupported shader model"},
        {"surface", "format de surface absent", "missing surface format"},
        {"texture", "texture non prise en charge", "unsupported texture"},
        {"heap", "limite de descripteurs", "descriptor limit"},
        {"queue", "file D3D12 indisponible", "D3D12 queue unavailable"},
        {"timeout", "contrôle trop long", "check timed out"},
        {"probe", "contrôle interrompu", "check interrupted"},
        {"damaged", "témoin illisible", "damaged session marker"},
        {"state", "témoin inaccessible", "session marker unavailable"},
        {"doubt", "interruption", "interruption"},
        {"twice", "deux interruptions", "two interruptions"},
        {"interrupted", "interruption précoce", "early interruption"},
        {"crash", "plantage", "crash"},
        {"hang", "blocage", "hang"},
        {"lost", "carte graphique bloquée", "graphics card stopped"},
        {"refused", "appel graphique refusé", "graphics call rejected"},
        {"no-frame", "aucune image directe", "no direct frame"},
        {"journal", "journal incomplet", "incomplete log"}};
    for (const auto& reason : reasons) {
        if (reason.key != code)
            continue;
        std::string line = french
                               ? (next ? "Prochaine partie en rendu habituel, "
                                  : forced ? "Rendu direct forcé, "
                                           : "Rendu habituel, ")
                               : (next     ? "Usual renderer next time, "
                                  : forced ? "Direct rendering forced, "
                                           : "Usual renderer, ");
        if (!french && locale != Language::english)
            line = translated(locale, line);
        line += french ? reason.fr : translated(locale, reason.en);
        if (forced)
            return line + ".";
        line += french
                    ? ". Resélectionnez Automatique pour réessayer."
                    : translated(locale, ". Select Automatic again to retry.");
        return line;
    }
    return {};
}
} // namespace tdur::launcher
