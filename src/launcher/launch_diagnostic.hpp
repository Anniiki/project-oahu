#pragma once

#include "tdur/launcher/options.hpp"
#include <filesystem>
#include <string>

namespace tdur::launcher {

class Logger;
void report_stage(const Logger* log, std::string_view step, bool ok,
                  std::uint64_t started) noexcept;

// Details stay local. Only identifiers from a closed vocabulary enter a report.
std::string_view suspect_program(std::string_view detail);
std::string antivirus_notice(Language language, std::string_view detail);
std::string classified_failure(std::string_view detail);
std::string diagnostic_summary(std::string_view code, std::string_view version);
std::string installation_facts(const std::filesystem::path& root);
std::string failure_report(std::string_view detail,
                           const std::filesystem::path& root);

// Returns IDRETRY only when offered and explicitly selected.
int report_dialog(std::wstring text, Language language, std::string_view detail,
                  const std::filesystem::path& root = {}, bool retry = false);
} // namespace tdur::launcher
