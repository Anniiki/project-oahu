#pragma once
#include "tdur/launcher/disc_search.hpp"
#include "tdur/launcher/install_root.hpp"
#include "tdur/launcher/ui_model.hpp"

namespace tdur::launcher {
struct DiscPage {
    enum class Action { none, install, cancel, prepare, preview };
    void previewed(const disc::CopyPreview& preview);
    std::string copy_note;
    bool checking_copy = false;
    enum class View {
        setup,
        source,
        patch,
        destination,
        running,
        finished,
        searching,
        parent
    };
    static constexpr std::size_t page_rows = 7;
    struct Item {
        disc::Path path;
        bool select;
        std::string label;
        bool create = false; // a new folder, made once chosen
    };
    struct Row {
        std::string label, value;
        std::string_view icon; // "Segoe MDL2 Assets"
        bool enabled = true, primary = false, choice = false;
    };
    bool open = false, cancelling = false;
    Language locale = Language::english;
    void select_language(Language ui, std::string_view game = {});
    View view = View::setup;
    disc::Request request;
    std::size_t cursor = 0, language = 0;
    disc::Path directory, installed;
    std::vector<Item> items;
    std::string message;
    unsigned progress = 0;

    bool first_install = false, direct_copy = false,
         proposed_destination = false;
    disc::Discovery found;
    disc::Path documents, suggested;
    bool automatic = false;
    std::uint64_t required = 0, available = 0;
    RootRefusal refusal = RootRefusal::none;
    void discovered(disc::Discovery result);
    void choose_source(const disc::Path& path);
    void choose_root(const disc::Path& path);
    Action input(Input button);
    void finish(const disc::Result& result);
    std::string hint() const;
    std::vector<Row> rows(std::size_t first, std::size_t limit) const;
    std::size_t count() const;

  private:
    void browse(const disc::Path& path);
    void setup(std::size_t row);
};
std::string disc_reason(disc::Issue problem, Language locale);
} // namespace tdur::launcher
