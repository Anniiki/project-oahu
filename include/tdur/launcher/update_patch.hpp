#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace tdur::launcher::disc {

// The publisher's own 1.66 A update, brought by the player. The launcher
// recognizes that one file by its digest and reads the game files it carries.
// It never runs it.
struct PatchFile {
    std::string_view path; // key of the game file, lower case
    std::uint32_t offset, packed;
};
std::span<const PatchFile> patch_files();

// Raw deflate as written by the installer of the update: a stored block has
// its length only, without the complement of RFC 1951. False unless the
// stream ends after exactly `size` bytes.
bool inflate_update(std::span<const std::uint8_t> packed, std::size_t size,
                    std::vector<std::uint8_t>& out);

class UpdatePatch {
  public:
    static constexpr std::size_t file_size = 17'319'903;
    // False when the file is not that update, or cannot be read.
    bool open(const std::filesystem::path& file);
    bool ready() const { return !bytes_.empty(); }
    static bool holds(std::string_view path);
    bool unpack(std::string_view path, std::size_t size,
                std::vector<std::uint8_t>& out) const;

  private:
    std::vector<std::uint8_t> bytes_;
};
} // namespace tdur::launcher::disc
