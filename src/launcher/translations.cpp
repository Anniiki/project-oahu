#include "tdur/launcher/options.hpp"

#include <algorithm>
#include <iterator>

namespace tdur::launcher {
namespace {
constexpr Translation catalogue[] = {
#include "translations.inc"
};
constexpr std::string_view codes[] = {"fr", "en", "de", "pt", "es", "it", "ru"};
static_assert(std::size(codes) == std::size(kLanguages));
} // namespace

std::span<const Translation> translations() { return catalogue; }

std::string_view language_code(Language language) {
    const auto index = static_cast<std::size_t>(language);
    return index < std::size(codes) ? codes[index] : "en";
}

Language choose_language(std::string_view preference,
                         const std::vector<std::string>& preferred) {
    for (auto language : kLanguages)
        if (preference == language_code(language))
            return language;
    for (const auto& tag : preferred) {
        if (tag.size() < 2 || (tag.size() > 2 && tag[2] != '-'))
            continue;
        for (auto language : kLanguages) {
            const auto code = language_code(language);
            if ((tag[0] == code[0] || tag[0] == code[0] - 32) &&
                (tag[1] == code[1] || tag[1] == code[1] - 32))
                return language;
        }
    }
    return Language::english;
}

std::string_view translated(Language language, std::string_view key) {
    const auto index = static_cast<std::size_t>(language);
    if (key.empty() || language == Language::english ||
        index >= std::size(codes))
        return key;
    const auto it =
        std::lower_bound(std::begin(catalogue), std::end(catalogue), key,
                         [](const Translation& entry, std::string_view name) {
                             return entry.words[1] < name;
                         });
    if (it == std::end(catalogue) || it->words[1] != key)
        return key;
    return it->words[index];
}
} // namespace tdur::launcher
