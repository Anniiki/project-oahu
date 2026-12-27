#pragma once
#include "tdur/launcher/options.hpp"
#include <filesystem>
namespace tdur::launcher {
bool pump_preparation_messages() noexcept;
bool prepare_direct_renderer(const std::filesystem::path& game, void* parent,
                             Language locale = Language::english) noexcept;
} // namespace tdur::launcher
