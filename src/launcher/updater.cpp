#include "tdur/launcher/updater.hpp"
#include "launch_diagnostic.hpp"

#include "tdur/launcher/game_folder.hpp"
#include "tdur/launcher/json.hpp"
#include "tdur/launcher/player.hpp"
#include "tdur/launcher/uninstall.hpp"
#include "tdur/render/d3d9sm2/program_index.hpp"
#include "tdur/render/d3d9sm2/sm2_hlsl.hpp"

#include <windows.h>

#include <algorithm>
#include <format>
#include <set>
#include <system_error>
#include <utility>

namespace tdur::launcher {
namespace fs = std::filesystem;
namespace {

void note(const UpdaterConfig& config, std::string_view text) {
    if (config.log != nullptr)
        config.log->line(text);
}

bool cancelled(const UpdaterConfig& config) {
    return config.cancel != nullptr && config.cancel->load();
}

// Sleeps in short steps; false when a stop was requested meanwhile.
bool wait_unless_cancelled(const UpdaterConfig& config, int milliseconds) {
    for (int waited = 0; waited < milliseconds; waited += 50) {
        if (cancelled(config))
            return false;
        Sleep(static_cast<DWORD>(std::min(50, milliseconds - waited)));
    }
    return !cancelled(config);
}

bool is_redirect(unsigned status) {
    return status == 301 || status == 302 || status == 303 || status == 307 ||
           status == 308;
}

fs::path child(const fs::path& folder, std::string_view relative) {
    // Manifest paths use '/', which std::filesystem accepts on Windows.
    return (folder / widen(relative)).make_preferred();
}

std::string marker_text(const Manifest& manifest, const Sha256& envelope) {
    return std::format(
        "{{\n  \"schema\": 1,\n  \"version\": \"{}\",\n"
        "  \"sequence\": {},\n  \"envelope_sha256\": \"{}\"\n}}\n",
        to_string(manifest.version), manifest.sequence, to_hex(envelope));
}

struct Marker {
    Version version;
    std::uint64_t sequence = 0;
    Sha256 envelope_sha256;
};

std::optional<Marker> read_marker(const fs::path& folder) {
    std::string text;
    std::string error;
    if (!read_small_file(child(folder, kMarkerFileName), 4096, text, error))
        return std::nullopt;
    const auto parsed = json::parse(text, {4096, 2});
    if (!parsed.value || parsed.value->kind != json::Value::Kind::object ||
        parsed.value->members.size() != 4)
        return std::nullopt;
    const auto& root = *parsed.value;
    const auto* schema = json::find(root, "schema");
    const auto* version = json::find(root, "version");
    const auto* sequence = json::find(root, "sequence");
    const auto* envelope = json::find(root, "envelope_sha256");
    if (!schema || !version || !sequence || !envelope ||
        json::as_unsigned(*schema) != std::optional<std::uint64_t>(1))
        return std::nullopt;
    const auto version_text = json::as_string(*version);
    const auto parsed_version =
        version_text ? parse_version(*version_text) : std::nullopt;
    const auto sequence_value = json::as_unsigned(*sequence);
    const auto envelope_text = json::as_string(*envelope);
    const auto digest =
        envelope_text ? parse_sha256(*envelope_text) : std::nullopt;
    if (!parsed_version || !sequence_value || !digest)
        return std::nullopt;
    return Marker{*parsed_version, *sequence_value, *digest};
}

// The folder holds exactly the expected files, their parent folders and
// nothing else; no reparse point anywhere.
bool tree_matches(const fs::path& folder,
                  const std::vector<std::string>& expected, std::string& error,
                  bool subset = false) {
    std::vector<TreeEntry> entries;
    if (!list_tree(folder, entries, error))
        return false;
    std::set<std::string> wanted;
    std::set<std::string> folders;
    for (const auto& path : expected) {
        const auto lowered = ascii_lower(path);
        wanted.insert(lowered);
        for (auto slash = lowered.find('/'); slash != std::string::npos;
             slash = lowered.find('/', slash + 1))
            folders.insert(lowered.substr(0, slash));
    }
    std::set<std::string> found;
    for (const auto& entry : entries) {
        const auto lowered = ascii_lower(entry.path);
        if (entry.reparse_point) {
            error = "link found: " + entry.path;
            return false;
        }
        if (entry.directory) {
            if (!folders.contains(lowered)) {
                error = "unexpected folder: " + entry.path;
                return false;
            }
            continue;
        }
        if (!wanted.contains(lowered)) {
#if defined(TDUR_LAUNCHER_FIXTURE)
            if (mutant_active("accept-extra-file"))
                continue;
#endif
            error = "unexpected file: " + entry.path;
            return false;
        }
        found.insert(lowered);
    }
    if (!subset && found != wanted) {
        for (const auto& path : expected) {
            if (!found.contains(ascii_lower(path))) {
                error =
                    "missing file: " + path + " in " + narrow(folder.wstring());
                break;
            }
        }
        return false;
    }
    return true;
}

// An unpacked package: every listed file present as a regular file and no
// link anywhere. Other files (desktop.ini...) are ignored: only the listed
// files are copied.
bool package_usable(const fs::path& package, const Manifest& manifest,
                    std::string& error) {
    std::vector<TreeEntry> entries;
    if (!list_tree(package, entries, error))
        return false;
    for (const auto& entry : entries) {
        if (entry.reparse_point) {
            error = "link found in the package: " + entry.path;
            return false;
        }
    }
    for (const auto& file : manifest.files) {
        if (!is_plain_file((package / widen(file.path)).make_preferred())) {
            error = "missing file in the package: " + file.path;
            return false;
        }
    }
    return true;
}

// Staging folders are named <version>-<sequence>-<process>.partiel; one
// whose process is still alive belongs to an update in progress.
bool staging_in_use(const fs::path& entry) {
    const std::wstring name = entry.filename().wstring();
    constexpr std::wstring_view suffix = L".partiel";
    if (!name.ends_with(suffix))
        return false;
    const auto stem = name.substr(0, name.size() - suffix.size());
    const auto dash = stem.rfind(L'-');
    if (dash == std::wstring::npos)
        return false;
    DWORD process = 0;
    for (const wchar_t c : stem.substr(dash + 1)) {
        if (c < L'0' || c > L'9' || process > 100000000)
            return false;
        process = process * 10 + static_cast<DWORD>(c - L'0');
    }
    if (process == 0 || process == GetCurrentProcessId())
        return false;
    const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, process);
    if (handle == nullptr)
        return false;
    const bool alive = WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
    CloseHandle(handle);
    return alive;
}

bool make_parents(const fs::path& base, std::string_view relative,
                  std::string& error) {
    fs::path folder = base;
    std::size_t start = 0;
    for (auto slash = relative.find('/'); slash != std::string_view::npos;
         slash = relative.find('/', start)) {
        folder /= widen(relative.substr(start, slash - start));
        if (!ensure_plain_directory(folder, error))
            return false;
        start = slash + 1;
    }
    return true;
}

struct Step {
    bool ok = true;
    ApplyStatus status = ApplyStatus::applied;
    std::string detail;
};

ApplyStatus status_of(FetchStatus status) {
    switch (status) {
    case FetchStatus::network_error:
    case FetchStatus::http_error:
        return ApplyStatus::network_error;
    case FetchStatus::aborted:
        return ApplyStatus::local_error;
    case FetchStatus::ok:
    case FetchStatus::refused:
    case FetchStatus::too_large:
        break;
    }
    return ApplyStatus::refused;
}

// on_bytes receives the bytes of this file kept so far; a retry starts it
// again from zero.
Step download_file(const UpdaterConfig& config, const Manifest& manifest,
                   const ManifestFile& file, const fs::path& destination,
                   const std::function<void(std::uint64_t)>& on_bytes) {
    const auto url =
        parse_url(manifest.base_url + file.asset, config.channel.url_mode);
    if (!url)
        return {false, ApplyStatus::refused,
                "invalid address for " + file.asset};
    FileWriter writer(destination);
    if (!writer.ok())
        return {false, ApplyStatus::local_error, writer.error()};
    std::optional<Sha256Hasher> hasher;
    hasher.emplace();
    std::uint64_t limit = file.size;
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (mutant_active("skip-size"))
        limit = kMaxFileBytes;
#endif
    // A retry restarts the file; if it cannot be emptied, the download stops
    // rather than checking a stream that is not the whole file on disk.
    bool truncate_failed = false;
    std::uint64_t kept = 0;
    const auto fetched = fetch(
        config, *url, limit,
        [&](std::span<const std::uint8_t> chunk) {
            if (truncate_failed || !writer.write(chunk))
                return false;
            hasher->update(chunk);
            kept += chunk.size();
            on_bytes(kept);
            return true;
        },
        [&] {
            if (!writer.truncate())
                truncate_failed = true;
            hasher.emplace();
            kept = 0;
            on_bytes(0);
        });
    if (fetched.status != FetchStatus::ok && cancelled(config))
        return {false, ApplyStatus::cancelled, file.asset + ": cancelled"};
    if (fetched.status != FetchStatus::ok && !writer.error().empty())
        return {false, ApplyStatus::local_error,
                file.path + " " + writer.error()};
    if (fetched.status != FetchStatus::ok)
        return {false, status_of(fetched.status),
                file.asset + ": " + fetched.detail};
    if (!writer.finish())
        return {false, ApplyStatus::local_error,
                file.path + " " + writer.error()};
    bool size_ok = fetched.bytes == file.size;
    bool hash_ok = hasher->finish() == file.sha256;
#if defined(TDUR_LAUNCHER_FIXTURE)
    if (mutant_active("skip-size"))
        size_ok = true;
    if (mutant_active("skip-hash"))
        hash_ok = true;
#endif
    if (!size_ok)
        return {false, ApplyStatus::refused,
                file.asset + ": size differs from the manifest"};
    if (!hash_ok)
        return {false, ApplyStatus::refused,
                file.asset + ": SHA-256 differs from the manifest"};
    return {};
}

} // namespace

VerifiedEnvelope open_envelope(const UpdaterConfig& config,
                               std::string_view text) {
    VerifiedEnvelope out;
    const auto parsed = parse_envelope(text);
    if (parsed.status != EnvelopeStatus::ok) {
        out.detail = std::string(describe(parsed.status));
        return out;
    }
    const auto verified = verify_envelope(
        parsed.envelope, config.keys, config.channel.name, *config.verifier);
    if (verified != EnvelopeStatus::ok) {
        out.detail = std::string(describe(verified));
        return out;
    }
    auto read = read_manifest(parsed.envelope.payload, config.channel);
    if (!read.manifest) {
        out.detail = read.error;
        return out;
    }
    out.manifest = std::move(read.manifest);
    return out;
}

fs::path state_file(const fs::path& root) {
    return root / L"etat" / L"courant.json";
}
fs::path programme_folder(const fs::path& root) { return root / L"programme"; }
fs::path version_folder(const fs::path& root, const Version& version) {
    return programme_folder(root) / widen(to_string(version));
}
fs::path staging_folder(const fs::path& root) {
    return root / L"etat" / L"attente";
}
fs::path health_folder(const fs::path& root) {
    return root / L"etat" / L"sante";
}
fs::path log_folder(const fs::path& root) {
    return root / L"etat" / L"journaux";
}

bool load_state(const fs::path& root, InstallState& state, std::string& error) {
    std::string text;
    if (!read_small_file(state_file(root), 64 * 1024, text, error))
        return false;
    auto read = read_state(text);
    if (!read.state) {
        error = read.error;
        return false;
    }
    state = std::move(*read.state);
    return true;
}

bool save_state(const fs::path& root, const InstallState& state,
                std::string& error) {
    const auto text = write_state(state);
    if (!write_file_atomically(state_file(root), text, error))
        return false;
    if (state.state == SlotState::confirmed) {
        std::string ignored;
        (void)write_file_atomically(root / L"etat/confirmed.json", text,
                                    ignored);
    }
    return true;
}

FetchOutcome fetch(const UpdaterConfig& config, const Url& start,
                   std::uint64_t max_bytes, const ByteSink& sink,
                   const std::function<void()>& reset) {
    FetchOutcome outcome;
    int delay = config.retry.first_delay_ms;
    long long waited_ms = 0;
    for (int attempt = 1; attempt <= config.retry.attempts; ++attempt) {
        Url url = start;
        bool retry = false;
        for (int hop = 0;; ++hop) {
            reset();
            std::uint64_t received = 0;
            bool too_large = false;
            const ByteSink counting = [&](std::span<const std::uint8_t> chunk) {
                if (cancelled(config))
                    return false;
                received += chunk.size();
                if (received > max_bytes) {
                    too_large = true;
                    return false;
                }
                return sink(chunk);
            };
            HttpResult http;
            std::string error;
            const bool ok = config.transport->get(url, counting, http, error);
            if (cancelled(config)) {
                outcome.status = FetchStatus::aborted;
                outcome.detail = "cancelled";
                return outcome;
            }
            if (too_large) {
                outcome.status = FetchStatus::too_large;
                outcome.detail = "too-large: more than " +
                                 std::to_string(max_bytes) + " bytes";
                return outcome;
            }
            if (!ok) {
                if (http.aborted) {
                    outcome.status = FetchStatus::aborted;
                    outcome.detail = error;
                    return outcome;
                }
                outcome.status = FetchStatus::network_error;
                outcome.detail = error;
                retry = true;
                break;
            }
            if (is_redirect(http.status)) {
                bool limited = hop >= config.max_redirects;
#if defined(TDUR_LAUNCHER_FIXTURE)
                if (mutant_active("unbounded-redirects"))
                    limited = false;
#endif
                if (limited) {
                    outcome.status = FetchStatus::refused;
                    outcome.detail = "redirect-refused: too many redirects";
                    return outcome;
                }
                const auto next = resolve_redirect(url, http.location,
                                                   config.channel.url_mode);
                if (!next) {
                    outcome.status = FetchStatus::refused;
                    outcome.detail = "redirect-refused: " + http.location;
                    return outcome;
                }
                note(config, "redirect to " + next->host);
                url = *next;
                continue;
            }
            outcome.http_status = http.status;
            if (http.status == 200) {
                outcome.status = FetchStatus::ok;
                outcome.bytes = received;
                outcome.detail.clear();
                return outcome;
            }
            outcome.status = FetchStatus::http_error;
            outcome.detail = "http " + std::to_string(http.status);
            if (http.status == 429 ||
                (http.status >= 500 && http.status <= 599)) {
                if (http.retry_after_seconds >
                    config.retry.max_retry_after_seconds)
                    return outcome;
                if (http.retry_after_seconds > 0)
                    delay = std::max(
                        delay,
                        static_cast<int>(http.retry_after_seconds) * 1000);
                retry = true;
                break;
            }
            return outcome;
        }
        if (!retry || attempt == config.retry.attempts ||
            waited_ms + delay > config.retry.max_total_wait_ms)
            return outcome;
        note(config, "retrying after " + outcome.detail);
        if (!wait_unless_cancelled(config, delay)) {
            outcome.status = FetchStatus::aborted;
            outcome.detail = "cancelled";
            return outcome;
        }
        waited_ms += delay;
        delay *= 3;
    }
    return outcome;
}

std::string_view describe(CheckStatus status) {
    switch (status) {
    case CheckStatus::up_to_date:
        return "up-to-date";
    case CheckStatus::update_available:
        return "update-available";
    case CheckStatus::revoked_downgrade:
        return "revoked-downgrade";
    case CheckStatus::refused_previously:
        return "refused-previously";
    case CheckStatus::older_ignored:
        return "older-ignored";
    case CheckStatus::network_error:
        return "network-error";
    case CheckStatus::refused:
        return "refused";
    case CheckStatus::local_error:
        return "local-error";
    }
    return "unknown";
}

std::string_view describe(ApplyStatus status) {
    switch (status) {
    case ApplyStatus::applied:
        return "applied";
    case ApplyStatus::nothing_to_apply:
        return "nothing-to-apply";
    case ApplyStatus::network_error:
        return "network-error";
    case ApplyStatus::refused:
        return "refused";
    case ApplyStatus::local_error:
        return "local-error";
    case ApplyStatus::cancelled:
        return "cancelled";
    }
    return "unknown";
}

CheckOutcome check_for_update(const UpdaterConfig& config) {
    CheckOutcome out;
    if (!load_state(config.root, out.state, out.detail)) {
        out.status = CheckStatus::local_error;
        return out;
    }
    if (out.state.channel != config.channel.name) {
        out.status = CheckStatus::local_error;
        out.detail = "installation follows channel " + out.state.channel;
        return out;
    }
    const auto url =
        parse_url(config.channel.envelope_url, config.channel.url_mode);
    if (!url) {
        out.status = CheckStatus::local_error;
        out.detail = "invalid channel address";
        return out;
    }
    std::string text;
    const auto fetched = fetch(
        config, *url, kMaxEnvelopeBytes,
        [&](std::span<const std::uint8_t> chunk) {
            text.append(reinterpret_cast<const char*>(chunk.data()),
                        chunk.size());
            return true;
        },
        [&] { text.clear(); });
    if (fetched.status != FetchStatus::ok) {
        out.status = fetched.status == FetchStatus::network_error ||
                             fetched.status == FetchStatus::http_error
                         ? CheckStatus::network_error
                         : CheckStatus::refused;
        out.detail = fetched.detail;
        note(config, "check failed: " + out.detail);
        return out;
    }
    auto opened = open_envelope(config, text);
    if (!opened.manifest) {
        out.status = CheckStatus::refused;
        out.detail = opened.detail;
        note(config, "check refused: " + out.detail);
        return out;
    }
    const Manifest& manifest = *opened.manifest;
    const auto offer = classify_offer(manifest, out.state);
    if (offer != Offer::older_ignored &&
        manifest.sequence > out.state.highest_sequence) {
        // Remember the newest verified sequence: older ones become replays.
        std::string error;
        const auto lock = RootMutex::acquire(config.root, 5000, error);
        if (lock) {
            InstallState fresh;
            if (load_state(config.root, fresh, error) &&
                manifest.sequence > fresh.highest_sequence) {
                fresh.highest_sequence = manifest.sequence;
                fresh.highest_version = manifest.version;
                if (save_state(config.root, fresh, error))
                    out.state = fresh;
            }
        }
        if (!error.empty())
            note(config, "highest sequence not recorded: " + error);
    }
    switch (offer) {
    case Offer::up_to_date:
        out.status = CheckStatus::up_to_date;
        break;
    case Offer::update:
        out.status = CheckStatus::update_available;
        break;
    case Offer::revoked_downgrade:
        out.status = CheckStatus::revoked_downgrade;
        break;
    case Offer::refused_previously:
        out.status = CheckStatus::refused_previously;
        break;
    case Offer::older_ignored:
        out.status = CheckStatus::older_ignored;
        break;
    }
    out.detail = std::string(describe(offer));
    note(config, std::format("check: {} {} (sequence {})", out.detail,
                             to_string(manifest.version), manifest.sequence));
    out.manifest = std::move(opened.manifest);
    out.envelope_text = std::move(text);
    return out;
}

FolderCheck verify_version_folder(const UpdaterConfig& config,
                                  const Version& version,
                                  std::uint64_t expected_sequence) {
    FolderCheck out;
    const fs::path folder = version_folder(config.root, version);
    if (!is_plain_directory(programme_folder(config.root)) ||
        !is_plain_directory(folder)) {
        out.detail = "missing version folder " + to_string(version);
        return out;
    }
    std::string text;
    std::string error;
    if (!read_small_file(child(folder, kEnvelopeFileName), kMaxEnvelopeBytes,
                         text, error)) {
        out.detail = error;
        return out;
    }
    auto opened = open_envelope(config, text);
    if (!opened.manifest) {
        out.detail = opened.detail;
        return out;
    }
    const Manifest& manifest = *opened.manifest;
    if (manifest.version != version ||
        (expected_sequence != 0 && manifest.sequence != expected_sequence)) {
        out.detail = "envelope does not describe version " + to_string(version);
        return out;
    }
    const auto marker = read_marker(folder);
    if (!marker || marker->version != version ||
        marker->sequence != manifest.sequence ||
        marker->envelope_sha256 != sha256_of(text)) {
        out.detail = "marker does not match version " + to_string(version);
        return out;
    }
    std::vector<std::string> expected;
    for (const auto& file : manifest.files)
        expected.push_back(file.path);
    expected.emplace_back(kEnvelopeFileName);
    expected.emplace_back(kMarkerFileName);
    if (!tree_matches(folder, expected, error)) {
        out.detail = error;
        return out;
    }
    for (const auto& file : manifest.files) {
        FileDigest digest;
        if (!hash_file(child(folder, file.path), digest, error)) {
            out.detail = error;
            return out;
        }
        if (digest.size != file.size || digest.sha256 != file.sha256) {
            out.detail = "file differs from its manifest: " + file.path;
            return out;
        }
    }
    out.ok = true;
    out.manifest = std::move(opened.manifest);
    return out;
}

static bool mark_stage(const fs::path& stage, const Manifest& manifest,
                       const std::string& text, std::string& error) {
    return write_new_file(child(stage, kEnvelopeFileName), text, error) &&
           write_new_file(child(stage, kMarkerFileName),
                          marker_text(manifest, sha256_of(text)), error);
}

static ApplyOutcome apply_release(const UpdaterConfig& config,
                                  const CheckOutcome& check,
                                  const fs::path& package) {
    ApplyOutcome out;
    if ((check.status != CheckStatus::update_available &&
         check.status != CheckStatus::revoked_downgrade) ||
        !check.manifest) {
        out.status = ApplyStatus::nothing_to_apply;
        out.detail = std::string(describe(check.status));
        return out;
    }
    const Manifest& next = *check.manifest;
    out.version = next.version;
    std::string error;
    const auto stop = [&](ApplyStatus status, std::string detail) {
        out.status = status;
        out.detail = std::move(detail);
        return out;
    };
    // The download runs without the installation lock: the bootstrap and the
    // game stay usable. Only the final check, the rename and the switch of
    // the pointer hold it.
    InstallState state;
    if (!ensure_private_root(config.root, error) ||
        !load_state(config.root, state, error))
        return stop(ApplyStatus::local_error, error);
    // A version on trial is confirmed or rolled back by the bootstrap first:
    // otherwise an unconfirmed version would become the previous one.
    if (state.state == SlotState::trial)
        return stop(ApplyStatus::nothing_to_apply, "a version is on trial");
    const auto offer = classify_offer(next, state);
    if (offer != Offer::update && offer != Offer::revoked_downgrade)
        return stop(ApplyStatus::nothing_to_apply,
                    "installation changed: " + std::string(describe(offer)));
    const bool revokes_current = offer == Offer::revoked_downgrade;
    if (!ensure_plain_directory(config.root / L"etat", error) ||
        !ensure_plain_directory(staging_folder(config.root), error) ||
        !ensure_plain_directory(programme_folder(config.root), error))
        return stop(ApplyStatus::local_error, error);
    // Local copies come only from a current version that verifies entirely.
    std::vector<InstalledFile> installed;
    const auto current =
        verify_version_folder(config, state.current, state.current_sequence);
    if (current.ok) {
        for (const auto& file : current.manifest->files)
            installed.push_back({file.path, file.size, file.sha256});
    } else {
        note(config, "current version does not verify, nothing copied "
                     "locally: " +
                         current.detail);
    }
    const auto plan = make_plan(next, installed);
    const fs::path stage =
        staging_folder(config.root) /
        widen(std::format("{}-{}-{}.partiel", to_string(next.version),
                          next.sequence, GetCurrentProcessId()));
    if (!create_private_directory(stage, error))
        return stop(ApplyStatus::local_error, error);
    const auto fail = [&](ApplyStatus status, std::string detail) {
        std::string ignored;
        remove_tree(stage, ignored);
#if defined(TDUR_LAUNCHER_FIXTURE)
        // Test weakness: the pointer switched although the files did not
        // verify.
        if (mutant_active("flip-before-verify"))
            save_state(config.root,
                       state_after_apply(state, next.version, next.sequence,
                                         revokes_current),
                       ignored);
#endif
        note(config, "update not applied: " + detail);
        return stop(status, std::move(detail));
    };
    const fs::path current_folder = version_folder(config.root, state.current);
    // Progress counts every file of the new version, downloaded or copied.
    std::uint64_t total = 0;
    for (const auto& file : next.files)
        total += file.size;
    std::uint64_t done = 0;
    const auto report = [&](std::uint64_t now_done) {
        if (config.progress)
            config.progress(now_done, total);
    };
    if (!mark_stage(stage, next, check.envelope_text, error))
        return fail(ApplyStatus::local_error, error);
    report(0);
    for (const auto& entry : plan.entries) {
        if (cancelled(config))
            return fail(ApplyStatus::cancelled, "cancelled");
        const auto& file = next.files[entry.manifest_index];
        if (!make_parents(stage, file.path, error))
            return fail(ApplyStatus::local_error, error);
        const fs::path target = child(stage, file.path);
        fs::path partial = target;
        partial += L".part";
        if (!package.empty()) {
            if (!copy_verified(child(package, file.path), partial,
                               {file.size, file.sha256}, error))
                return fail(ApplyStatus::refused, error);
            ++out.local_copies;
        } else if (entry.download) {
            const auto step =
                download_file(config, next, file, partial,
                              [&](std::uint64_t kept) { report(done + kept); });
            if (!step.ok)
                return fail(step.status, step.detail);
            out.downloaded_bytes += file.size;
        } else {
            if (!copy_verified(child(current_folder, entry.local_path), partial,
                               {file.size, file.sha256}, error))
                return fail(ApplyStatus::local_error, error);
            ++out.local_copies;
        }
        if (!rename_new(partial, target, error))
            return fail(ApplyStatus::local_error, error);
        done += file.size;
        report(done);
    }
    std::vector<std::string> expected;
    for (const auto& file : next.files)
        expected.push_back(file.path);
    expected.emplace_back(kEnvelopeFileName);
    expected.emplace_back(kMarkerFileName);
    if (!tree_matches(stage, expected, error))
        return fail(ApplyStatus::refused, error);
    const Sha256 envelope_digest = sha256_of(check.envelope_text);
    const auto lock = RootMutex::acquire(config.root, 30000, error);
    if (!lock)
        return fail(ApplyStatus::local_error, error);
    InstallState fresh;
    if (!load_state(config.root, fresh, error))
        return fail(ApplyStatus::local_error, error);
    if (fresh.state != state.state || fresh.current != state.current ||
        fresh.current_sequence != state.current_sequence ||
        classify_offer(next, fresh) != offer)
        return fail(ApplyStatus::nothing_to_apply,
                    "installation changed during the download");
    const fs::path destination = version_folder(config.root, next.version);
    if (path_exists(destination)) {
        const auto marker = read_marker(destination);
        const bool same_release =
            marker && marker->envelope_sha256 == envelope_digest &&
            verify_version_folder(config, next.version, next.sequence).ok;
        if (same_release) {
            std::string ignored;
            remove_tree(stage, ignored);
        } else if (marker && next.version != fresh.current &&
                   is_plain_directory(destination)) {
            // Another release of this version, ours by its marker and not
            // running: the previous version that a withdrawal brings back,
            // or an earlier refused trial. It is put aside, then replaced.
            if (!retire_folder(destination, error) ||
                !rename_new(stage, destination, error))
                return fail(ApplyStatus::local_error, error);
        } else {
            return fail(ApplyStatus::refused,
                        "version folder " + to_string(next.version) +
                            " exists and is not this release");
        }
    } else if (!rename_new(stage, destination, error)) {
        return fail(ApplyStatus::local_error, error);
    }
    auto next_state =
        state_after_apply(fresh, next.version, next.sequence, revokes_current);
    if (!package.empty() && !current.ok) {
        note(config,
             "damaged version excluded from rollback: " + current.detail);
        next_state.previous.reset();
        next_state.previous_sequence = 0;
        if (fresh.previous && fresh.previous_sequence &&
            verify_version_folder(config, *fresh.previous,
                                  fresh.previous_sequence)
                .ok) {
            next_state.previous = fresh.previous;
            next_state.previous_sequence = fresh.previous_sequence;
        }
    }
    if (!save_state(config.root, next_state, error))
        return stop(ApplyStatus::local_error, error);
    note(config, std::format("update applied: {} on trial, {} bytes "
                             "downloaded, {} local copies",
                             to_string(next.version), out.downloaded_bytes,
                             out.local_copies));
    // Only the already confirmed baseline and its new trial are needed.
    if (package.empty())
        apply_retention(config, next_state);
    return stop(ApplyStatus::applied, "on-trial");
}

ApplyOutcome apply_update(const UpdaterConfig& config,
                          const CheckOutcome& check) {
    return apply_release(config, check, {});
}

namespace {

bool stage_package(const fs::path& package, const fs::path& stage,
                   const Manifest& manifest, const std::string& text,
                   std::string& error) {
    if (!mark_stage(stage, manifest, text, error))
        return false;
    for (const auto& file : manifest.files) {
        if (!make_parents(stage, file.path, error))
            return false;
        const fs::path target = child(stage, file.path);
        fs::path partial = target;
        partial += L".part";
        if (!copy_verified(child(package, file.path), partial,
                           {file.size, file.sha256}, error) ||
            !rename_new(partial, target, error))
            return false;
    }
    return true;
}

// Keep unrecognised files, including any local changes, outside programme.
// Never take over a different release, a trial, or a tree containing links.
fs::path repair_receipt(const UpdaterConfig& config, const InstallState& state,
                        std::string_view program) {
    return config.root / L"etat" /
           widen(std::format("repair-{}-{}-{}.once", to_string(state.current),
                             state.current_sequence, program));
}

bool repair_folder(const UpdaterConfig& config, const InstallState& state,
                   const fs::path& package,
                   const std::function<bool()>& consent, std::string& error,
                   bool retry_repair) {
    const auto destination = version_folder(config.root, state.current);
    const bool present = path_exists(destination);
    std::vector<TreeEntry> entries;
    if (present && (!is_plain_directory(destination) ||
                    !list_tree(destination, entries, error) ||
                    std::ranges::any_of(entries, [](const auto& e) {
                        return e.reparse_point;
                    })))
        return false;
    std::string text;
    if (!is_plain_directory(package) ||
        !read_small_file(child(package, kEnvelopeFileName), kMaxEnvelopeBytes,
                         text, error))
        return false;
    const auto opened = open_envelope(config, text);
    if (!opened.manifest || opened.manifest->version != state.current ||
        opened.manifest->sequence != state.current_sequence) {
        error = "package not signed for this exact release";
        return false;
    }
    const auto& manifest = *opened.manifest;
    // Never use a path from a diagnostic as an installation path. The
    // identifier is a fixed program name, scoped to this signed release.
    auto cause =
        verify_version_folder(config, state.current, state.current_sequence)
            .detail;
    const auto program = suspect_program(cause);
    fs::path attempt;
    if (!program.empty()) {
        attempt = repair_receipt(config, state, program);
        std::string receipt, ignored;
        if (!retry_repair && read_small_file(attempt, 32, receipt, ignored) &&
            receipt == "verified-v1") {
            error = "OAHU-AVR " + std::string(program);
            return false;
        }
    }
    error = cause;
    if (!package_usable(package, manifest, error) || !consent())
        return false;
    error.clear();
    const auto work =
        config.root / L"etat" /
        widen(std::format("reprise-{}-{}-{}", to_string(state.current),
                          GetCurrentProcessId(), GetTickCount64()));
    if (!create_private_directory(work, error))
        return false;
    const auto stage = work / L"neuf";
    const auto backup = work / L"ancien";
    if (!ensure_plain_directory(stage, error) ||
        !stage_package(package, stage, manifest, text, error)) {
        std::string ignored;
        remove_tree(stage, ignored);
        return false;
    }
    if (present) {
        if (!rename_new(destination, backup, error))
            return false;
        note(config, "previous files saved in " + narrow(backup.wstring()));
    }
    if (rename_new(stage, destination, error)) {
        const auto verified = verify_version_folder(config, state.current,
                                                    state.current_sequence);
        if (!verified.ok) {
            error =
                (suspect_program(verified.detail).empty() ? "" : "OAHU-AVR ") +
                verified.detail;
            return false;
        }
        // Only a published, reverified release gets a receipt. Recovery
        // does not depend on being able to persist this advisory file.
        if (!attempt.empty()) {
            std::string ignored;
            if (!write_file_atomically(attempt, "verified-v1", ignored))
                note(config, "repair receipt unavailable");
        }
        return true;
    }
    std::string rollback;
    if (present && !rename_new(backup, destination, rollback))
        note(config, "restore failed: " + rollback);
    return false;
}

bool matches_bootstrap(const Manifest& manifest, const fs::path& path) {
    std::string ignored;
    FileDigest actual;
    return is_plain_file(path) && hash_file(path, actual, ignored) &&
           std::ranges::any_of(manifest.files, [&](const auto& file) {
               return file.role == "bootstrap" && actual.size == file.size &&
                      actual.sha256 == file.sha256;
           });
}

// The bootstrap at the top of the root, target of the shortcuts: a copy of
// the installed version's, checked against its manifest, put in place in
// one rename.
bool place_root_bootstrap(const fs::path& root, const Manifest& manifest,
                          std::string& error) {
    const auto entry = std::find_if(
        manifest.files.begin(), manifest.files.end(),
        [](const ManifestFile& file) { return file.role == "bootstrap"; });
    if (entry == manifest.files.end()) {
        error = "no bootstrap in the release";
        return false;
    }
    const FileDigest wanted{entry->size, entry->sha256};
    const fs::path target = root / widen(kBootstrapFileName);
    if (is_plain_file(target)) {
        FileDigest found;
        std::string ignored;
        if (hash_file(target, found, ignored) && found.size == wanted.size &&
            found.sha256 == wanted.sha256)
            return true;
    }
    // Staged in the state folder: the top of the root only ever holds the
    // state folder, the program folder and the bootstrap, the entries the
    // player mode admits there.
    const fs::path partial =
        root / L"etat" /
        widen(std::format("bootstrap-{}-{}.part", GetCurrentProcessId(),
                          GetTickCount64()));
    if (!copy_verified(
            child(version_folder(root, manifest.version), entry->path), partial,
            wanted, error))
        return false;
    if (!MoveFileExW(partial.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        error =
            std::format("cannot place {} (error {})", kBootstrapFileName, code);
        DeleteFileW(partial.c_str());
        return false;
    }
    return true;
}

} // namespace

bool refresh_starter(const UpdaterConfig& config, const Version& installed,
                     std::string& error) {
    const auto lock = RootMutex::acquire(config.root, 3000, error);
    InstallState state;
    if (!lock || !load_state(config.root, state, error))
        return false;
    if (state.state != SlotState::confirmed || state.current != installed ||
        state.channel != config.channel.name)
        return true;
    bool shared = true;
    if (!is_plain_directory(config.root) ||
        !is_plain_directory(config.root / L"etat") ||
        !is_plain_directory(programme_folder(config.root)) ||
        !others_may_write(config.root, shared, error) || shared) {
        error = "unsafe installation root";
        return false;
    }
    const auto checked =
        verify_version_folder(config, installed, state.current_sequence);
    if (!checked.ok || !checked.manifest) {
        error = checked.detail;
        return false;
    }

    const auto path = config.root / widen(kBootstrapFileName);
    if (matches_bootstrap(*checked.manifest, path))
        return true;
    if ((path_exists(path) && !is_plain_file(path)) ||
        root_use(config.root) != RootUse::idle) {
        error = "bootstrap in use or not a plain file";
        return false;
    }
    return place_root_bootstrap(config.root, *checked.manifest, error);
}

namespace {} // namespace

std::optional<InstallState> verified_recovery(const UpdaterConfig& config) {
    const auto parent = programme_folder(config.root);
    if (!is_plain_directory(config.root) || !is_plain_directory(parent) ||
        !is_plain_directory(config.root / L"etat"))
        return {};
    std::error_code ec;
    // A shadow of the last confirmed state keeps the refusal history.
    // It never authorises any code without independent signature checks.
    std::string text, ignored;
    if (read_small_file(config.root / L"etat/confirmed.json", 64 * 1024, text,
                        ignored)) {
        auto saved = read_state(text);
        if (saved.state && saved.state->state == SlotState::confirmed &&
            saved.state->channel == config.channel.name &&
            !is_refused(*saved.state, saved.state->current,
                        saved.state->current_sequence) &&
            verify_version_folder(config, saved.state->current,
                                  saved.state->current_sequence)
                .ok) {
            if (saved.state->previous &&
                !verify_version_folder(config, *saved.state->previous,
                                       saved.state->previous_sequence)
                     .ok) {
                saved.state->previous.reset();
                saved.state->previous_sequence = 0;
            }
            return saved.state;
        }
    }
    InstallState best;
    best.channel = config.channel.name;
    best.state = SlotState::confirmed;
    for (fs::directory_iterator it(parent, ec), end; !ec && it != end;
         it.increment(ec)) {
        const auto version =
            parse_version(narrow(it->path().filename().wstring()));
        if (!version || !is_plain_directory(it->path()) ||
            it->path() != version_folder(config.root, *version))
            continue;
        const auto checked = verify_version_folder(config, *version, 0);
        if (!checked.ok || !checked.manifest || !checked.manifest->sequence)
            continue;
        if (!best.current_sequence || *version > best.current) {
            if (best.current_sequence) {
                best.previous = best.current;
                best.previous_sequence = best.current_sequence;
            }
            best.current = best.highest_version = *version;
            best.current_sequence = best.highest_sequence =
                checked.manifest->sequence;
        } else if (!best.previous || *version > *best.previous) {
            best.previous = *version;
            best.previous_sequence = checked.manifest->sequence;
        }
    }
    if (ec || !best.current_sequence ||
        best.previous_sequence >= best.current_sequence)
        return {};
    if (best.previous)
        best.state = SlotState::trial;
    return best;
}

namespace {
bool recover_pointer(const UpdaterConfig& config, const fs::path& package,
                     const std::function<bool()>& consent, std::string& error,
                     bool retry_repair) {
    auto restored = verified_recovery(config);
    if (!restored && !package.empty() && is_plain_directory(package) &&
        is_plain_directory(programme_folder(config.root))) {
        std::string envelope;
        if (!read_small_file(child(package, kEnvelopeFileName),
                             kMaxEnvelopeBytes, envelope, error))
            return false;
        const auto opened = open_envelope(config, envelope);
        if (!opened.manifest)
            return false;
        const auto& release = *opened.manifest;
        const auto folder = version_folder(config.root, release.version);
        if (!is_plain_directory(folder))
            return false;
        const auto mark = read_marker(folder);
        if (!mark || mark->version != release.version ||
            mark->sequence != release.sequence ||
            mark->envelope_sha256 != sha256_of(envelope)) {
            error = "no matching signed version for recovery";
            return false;
        }
        InstallState target;
        target.current = release.version;
        target.current_sequence = release.sequence;
        if (!repair_folder(config, target, package, consent, error,
                           retry_repair))
            return false;
        restored = verified_recovery(config);
    } else if (restored && !consent())
        return false;
    if (!restored) {
        error = "no complete signed version";
        return false;
    }
    const auto pointer = state_file(config.root);
    if (path_exists(pointer)) {
        if (!is_plain_file(pointer))
            return false;
        const auto backup =
            pointer.parent_path() /
            widen(std::format("courant-{}-{}.bak", GetCurrentProcessId(),
                              GetTickCount64()));
        if (!CopyFileW(pointer.c_str(), backup.c_str(), TRUE)) {
            error = "cannot back up pointer";
            return false;
        }
    }
    note(config, "restoring verified version: " + to_string(restored->current));
    return save_state(config.root, *restored, error);
}
} // namespace

RootUse root_use(const fs::path& root) {
    if (session_running(root))
        return RootUse::game;
    return program_running_under(root) ? RootUse::launcher : RootUse::idle;
}

bool reopen_installation(const UpdaterConfig& config, const OpenBootstrap& open,
                         std::string& error, const fs::path& package,
                         const std::function<bool()>& consent,
                         RootUse (*usage)(const fs::path&),
                         const std::function<bool(const Version&)>& offer,
                         bool retry_repair) {
    error.clear();
    bool shared = true;
    if (!is_plain_directory(config.root) ||
        !is_plain_directory(config.root / L"etat") ||
        !others_may_write(config.root, shared, error) || shared) {
        error = "state: unsafe root or state directory " + error;
        note(config,
             "reopen refused: " + error + " " + narrow(config.root.wstring()));
        return false;
    }
    LaunchReads reads(config.log);
    note(config, "reopen root: " + narrow(config.root.wstring()));
    const auto refuse = [&](std::string reason) {
        error = std::move(reason);
        note(config, "reopen refused: " + error);
        return false;
    };
    const auto lock = RootMutex::acquire(config.root, 30000, error);
    InstallState current;
    if (!lock)
        return refuse("state: " + error);
    const auto busy = [&] {
        const auto active = usage(config.root);
        if (active == RootUse::idle)
            return false;
        const auto program = program_running_under(config.root);
        refuse("busy: " + (program ? narrow(program->filename().wstring())
                           : active == RootUse::game
                               ? std::string("game")
                               : std::string("launcher")));
        return true;
    };
    if (!load_state(config.root, current, error)) {
        note(config, "invalid state: " + error);
        if (busy())
            return false;
        if (!consent ||
            !recover_pointer(config, package, consent, error, retry_repair) ||
            !load_state(config.root, current, error))
            return refuse("state: " + error);
    }
    if (current.channel != config.channel.name || !current.current_sequence ||
        !is_plain_directory(programme_folder(config.root)))
        return refuse("folder: channel, sequence or programme invalid");
    const auto verify = [&] {
        return verify_version_folder(config, current.current,
                                     current.current_sequence);
    };
    auto checked = verify();
    if (checked.ok && checked.manifest &&
        current.state == SlotState::confirmed) {
        // A later independent healthy launch clears the immediate relapse.
        for (const auto& file : checked.manifest->files) {
            const auto key = suspect_program("missing file: " + file.path);
            if (key.empty() || key != file.path)
                continue;
            const auto path = repair_receipt(config, current, key);
            std::string text, ignored;
            if (read_small_file(path, 32, text, ignored) &&
                (text == "verified-v1" || text == "attempted" ||
                 text == "blocked"))
                DeleteFileW(path.c_str());
        }
    }
    if ((!checked.ok || !checked.manifest) &&
        current.state == SlotState::trial && current.previous &&
        current.previous_sequence) {
        note(config, "invalid trial: " + checked.detail);
        if (busy())
            return false;
        const auto prior = verify_version_folder(config, *current.previous,
                                                 current.previous_sequence);
        if (prior.ok && prior.manifest) {
            current = state_after_rollback(current, "invalid-trial");
            if (!save_state(config.root, current, error))
                return refuse("state: " + error);
            checked = prior;
            note(config,
                 "rolled back invalid trial to " + to_string(current.current));
        }
    }
    bool replacing_broken = false;
    // A newer package over a launcher still open: showing the old window
    // would look like an update that did nothing. A closing one gets 3 s.
    bool held = false;
    const auto newer_can_start = [&] {
        for (int attempt = 0; attempt < 30; ++attempt) {
            if (usage(config.root) == RootUse::idle)
                return true;
            Sleep(100);
        }
        held = usage(config.root) != RootUse::idle;
        return !held;
    };
    if (offer && current.state == SlotState::confirmed && !package.empty() &&
        is_plain_directory(package)) {
        CheckOutcome local;
        std::string why;
        if (read_small_file(child(package, kEnvelopeFileName),
                            kMaxEnvelopeBytes, local.envelope_text, why)) {
            auto opened = open_envelope(config, local.envelope_text);
            if (!opened.manifest)
                why = opened.detail;
            else if (classify_offer(*opened.manifest, current) ==
                         Offer::update &&
                     package_usable(package, *opened.manifest, why) &&
                     newer_can_start() && offer(opened.manifest->version)) {
                if (busy())
                    return false;
                const auto starter = config.root / widen(kBootstrapFileName);
                if (checked.ok && checked.manifest &&
                    ((path_exists(starter) && !is_plain_file(starter)) ||
                     !place_root_bootstrap(config.root, *checked.manifest,
                                           error)))
                    return refuse("bootstrap: " + error);
                local.status = CheckStatus::update_available;
                local.manifest = std::move(opened.manifest);
                local.state = current;
                const auto applied = apply_release(config, local, package);
                if (applied.status == ApplyStatus::applied) {
                    if (!load_state(config.root, current, error))
                        return refuse("state: " + error);
                    replacing_broken = !checked.ok;
                    checked = verify();
                } else
                    why = applied.detail;
            }
        }
        if (held)
            return refuse(usage(config.root) == RootUse::game
                              ? "busy-update: game"
                              : "busy-update: launcher");
        if (!why.empty())
            note(config, "offline update skipped: " + why);
    }
    if (!checked.ok || !checked.manifest) {
        note(config, "version refused: " + checked.detail);
        if (busy())
            return false;
        if (current.state != SlotState::confirmed || package.empty() ||
            !consent ||
            !repair_folder(config, current, package, consent, error,
                           retry_repair))
            return refuse("folder: " + checked.detail + " " + error);
        checked = verify();
        if (!checked.ok || !checked.manifest)
            return refuse((suspect_program(checked.detail).empty()
                               ? "folder: "
                               : "folder: OAHU-AVR ") +
                          checked.detail);
        note(config, "verified after repair");
    }
    const auto bootstrap = config.root / widen(kBootstrapFileName);
    const auto& manifest = *checked.manifest;
    const bool trial = current.state == SlotState::trial;
    if (!matches_bootstrap(manifest, bootstrap)) {
        note(config, "root bootstrap missing or different");
        // A recovered trial may have lost its starter along with the
        // pointer. Restore the rollback version, including on a retry.
        FolderCheck prior;
        if (trial && !replacing_broken && current.previous &&
            current.previous_sequence) {
            prior = verify_version_folder(config, *current.previous,
                                          current.previous_sequence);
            if (!prior.ok || !prior.manifest)
                return refuse("bootstrap: trial mismatch " + prior.detail);
        }
        if (!prior.manifest || !matches_bootstrap(*prior.manifest, bootstrap)) {
            if (busy())
                return false;
            const auto& source = prior.manifest ? *prior.manifest : manifest;
            if ((path_exists(bootstrap) && !is_plain_file(bootstrap)) ||
                !place_root_bootstrap(config.root, source, error))
                return refuse("bootstrap: " + error);
        }
    }
    // Keep the checked file open without write or delete sharing until
    // CreateProcess returns. During a trial the previous starter stays put.
    HANDLE handle;
    DWORD failure = 0;
    do {
        handle = CreateFileW(bootstrap.c_str(), GENERIC_READ, FILE_SHARE_READ,
                             nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            failure = GetLastError();
    } while (handle == INVALID_HANDLE_VALUE &&
             LaunchReads::retry(bootstrap, failure));
    if (handle == INVALID_HANDLE_VALUE)
        return refuse(std::format("bootstrap: {} (error {})",
                                  kBootstrapFileName, failure));
    struct Pin {
        HANDLE file;
        ~Pin() { CloseHandle(file); }
    } pin{handle};
    if (!matches_bootstrap(manifest, bootstrap)) {
        if (!trial || !current.previous || !current.previous_sequence)
            return refuse("bootstrap: digest mismatch");
        const auto prior = verify_version_folder(config, *current.previous,
                                                 current.previous_sequence);
        if (!prior.ok || !prior.manifest ||
            !matches_bootstrap(*prior.manifest, bootstrap))
            return refuse("bootstrap: trial mismatch " + prior.detail);
    }
    if (!open(bootstrap))
        return refuse("start: " + error);
    return true;
}

InstallOutcome install_from_folder(const UpdaterConfig& config,
                                   const fs::path& package) {
    InstallOutcome out;
    std::string error;
    const auto stop = [&](std::string detail) {
        out.detail = std::move(detail);
        return out;
    };
    if (!ensure_private_root(config.root, error))
        return stop(error);
    const auto lock = RootMutex::acquire(config.root, 30000, error);
    if (!lock)
        return stop(error);
    if (path_exists(state_file(config.root)))
        return stop("already installed");
    std::string text;
    if (!read_small_file(child(package, kEnvelopeFileName), kMaxEnvelopeBytes,
                         text, error))
        return stop(error);
    auto opened = open_envelope(config, text);
    if (!opened.manifest)
        return stop(opened.detail);
    const Manifest& manifest = *opened.manifest;
    if (!package_usable(package, manifest, error))
        return stop(error);
    if (!ensure_plain_directory(config.root / L"etat", error))
        return stop(error);
    const auto pending = config.root / L"etat/.oahu-installing";
    constexpr auto identity = "Project Oahu setup v1";
    if (path_exists(pending)) {
        std::string prior;
        if (!read_small_file(pending, 64, prior, error) || prior != identity)
            return stop("unknown setup marker");
    } else if (!write_new_file(pending, identity, error))
        return stop(error);
    if (!ensure_plain_directory(staging_folder(config.root), error) ||
        !ensure_plain_directory(programme_folder(config.root), error))
        return stop(error);
    const fs::path destination = version_folder(config.root, manifest.version);
    const Sha256 envelope_digest = sha256_of(text);
    if (path_exists(destination)) {
        // An installation interrupted between the rename and the pointer:
        // the folder is taken back when it is exactly this release.
        const auto marker = read_marker(destination);
        if (!marker || marker->envelope_sha256 != envelope_digest ||
            !verify_version_folder(config, manifest.version, manifest.sequence)
                 .ok)
            return stop("unexpected version folder " +
                        to_string(manifest.version));
    } else {
        const fs::path stage =
            staging_folder(config.root) /
            widen(std::format("{}-{}-{}.partiel", to_string(manifest.version),
                              manifest.sequence, GetCurrentProcessId()));
        if (!create_private_directory(stage, error))
            return stop(error);
        const auto fail = [&](std::string detail) {
            std::string ignored;
            remove_tree(stage, ignored);
            return stop(std::move(detail));
        };
        if (!stage_package(package, stage, manifest, text, error) ||
            !rename_new(stage, destination, error))
            return fail(error);
    }
    // Before the pointer: an installation interrupted here is taken back.
    if (!place_root_bootstrap(config.root, manifest, error))
        return stop(error);
    InstallState state;
    state.channel = config.channel.name;
    state.current = manifest.version;
    state.current_sequence = manifest.sequence;
    state.highest_sequence = manifest.sequence;
    state.highest_version = manifest.version;
    state.state = SlotState::confirmed;
    if (!save_state(config.root, state, error))
        return stop(error);
    if (is_plain_file(pending))
        DeleteFileW(pending.c_str());
    note(config, "installed " + to_string(manifest.version));
    out.ok = true;
    return out;
}

namespace {

std::vector<fs::path> children_of(const fs::path& folder) {
    std::vector<fs::path> out;
    std::error_code code;
    fs::directory_iterator it(folder, code);
    const fs::directory_iterator end;
    while (!code && it != end) {
        out.push_back(it->path());
        it.increment(code);
    }
    return out;
}

} // namespace

namespace {
bool plain_tree(const fs::path& dir) {
    std::vector<TreeEntry> entries;
    std::string error;
    return is_plain_directory(dir) && list_tree(dir, entries, error) &&
           std::ranges::none_of(
               entries, [](const auto& entry) { return entry.reparse_point; });
}

bool numeric_pair(std::wstring_view id) {
    auto dash = id.find(L'-');
    return dash != std::wstring_view::npos && dash > 0 &&
           dash + 1 < id.size() &&
           id.substr(0, dash).find_first_not_of(L"0123456789") ==
               std::wstring_view::npos &&
           id.substr(dash + 1).find_first_not_of(L"0123456789") ==
               std::wstring_view::npos;
}

// Accept only an entire signed tree, possibly under its retired name.
bool unlinked_file(const fs::path& path);

bool owned_version(const UpdaterConfig& config, const fs::path& dir,
                   const Version& version, bool subset = false) {
    if (!plain_tree(dir))
        return false;
    auto marker = read_marker(dir);
    std::string error, text;
    if (!marker || marker->version != version ||
        !read_small_file(child(dir, kEnvelopeFileName), kMaxEnvelopeBytes, text,
                         error) ||
        marker->envelope_sha256 != sha256_of(text))
        return false;
    auto opened = open_envelope(config, text);
    if (!opened.manifest || opened.manifest->version != version ||
        opened.manifest->sequence != marker->sequence)
        return false;
    std::vector<std::string> files{std::string(kEnvelopeFileName),
                                   std::string(kMarkerFileName)};
    for (const auto& item : opened.manifest->files) {
        files.push_back(item.path);
        if (subset && !path_exists(child(dir, item.path))) {
            if (dir.parent_path() == staging_folder(config.root)) {
                const auto part = item.path + ".part";
                const auto path = child(dir, part);
                if (path_exists(path)) {
                    std::error_code ec;
                    if (!unlinked_file(path) ||
                        fs::file_size(path, ec) > item.size || ec)
                        return false;
                    files.push_back(part);
                }
            }
            continue;
        }
        FileDigest actual;
        if (!hash_file(child(dir, item.path), actual, error) ||
            actual.size != item.size || actual.sha256 != item.sha256)
            return false;
    }
    return tree_matches(dir, files, error, subset);
}

bool unlinked_file(const fs::path& path) {
    if (!is_plain_file(path))
        return false;
    auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) &&
                    info.nNumberOfLinks == 1 &&
                    !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    CloseHandle(handle);
    return ok;
}

void prune_cache(const UpdaterConfig& config) {
    namespace sm = tdur::render::d3d9sm2;
    const auto cache = config.root / L"programs";
    if (!is_plain_directory(cache))
        return;
    const auto lease = CreateFileW(
        (cache / L".prepare.lock").c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (lease == INVALID_HANDLE_VALUE)
        return;
    struct Close {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{lease};
    for (std::uint32_t i = 1; i < sm::kTranslatorVersion; ++i) {
        const auto dir = cache / widen("sm2-t" + std::to_string(i));
        if (!plain_tree(dir))
            continue;
        std::string marker, error;
        if (!read_small_file(dir / L"drive-v1.ready", 16, marker, error) ||
            marker != "A5c-v1")
            continue;
        sm::ProgramIndex index;
        if (!index.open(dir / L"programs.bin", i))
            continue;
        for (auto name : {L"programs.bin", L"verified.txt", L"compiler.txt",
                          L"drive-v1.ready"}) {
            auto path = dir / name;
            if (unlinked_file(path) && !DeleteFileW(path.c_str()))
                note(config, "cache held: " + narrow(path.wstring()));
        }
        RemoveDirectoryW(dir.c_str());
    }
}

} // namespace

bool installed_release(const UpdaterConfig& config, bool cleanup) {
    bool shared = true;
    std::string error;
    InstallState state;
    if (!is_plain_directory(config.root) ||
        !is_plain_directory(config.root / L"etat") ||
        !others_may_write(config.root, shared, error) || shared ||
        !load_state(config.root, state, error) ||
        state.channel != config.channel.name)
        return false;
    const auto checked =
        verify_version_folder(config, state.current, state.current_sequence);
    if (!checked.ok || !checked.manifest)
        return false;
    if (!cleanup)
        return true;
    if (state.state != SlotState::confirmed ||
        root_use(config.root) != RootUse::idle)
        return false;
    const auto programs = programme_folder(config.root);
    if (!plain_tree(programs) || !plain_tree(config.root / L"etat"))
        return false;
    const auto state_dir = config.root / L"etat";
    for (const auto& item : children_of(state_dir)) {
        if (is_plain_file(item)) {
            if (!unlinked_file(item))
                return false;
            continue;
        }
        if (item != staging_folder(config.root) &&
            item != health_folder(config.root) &&
            item != log_folder(config.root) && item.filename() != L"rapports")
            return false;
        for (const auto& child_path : children_of(item))
            if (!unlinked_file(child_path))
                return false;
    }
    for (const auto& dir : children_of(programs)) {
        const auto version = parse_version(narrow(dir.filename().wstring()));
        if (!version || !owned_version(config, dir, *version))
            return false;
    }
    const auto bootstrap = config.root / widen(kBootstrapFileName);
    if (!matches_bootstrap(*checked.manifest, bootstrap))
        return false;
    for (const auto& entry : children_of(config.root)) {
        if (entry == programs || entry == bootstrap || entry == state_dir)
            continue;
        if (entry.filename() == L"joueur" && is_plain_directory(entry))
            continue;
        if (entry.filename() == L"jeu" && plain_tree(entry) &&
            unlinked_file(config.root / L"jeu.inventaire") &&
            unlinked_file(config.root / L"installation.json"))
            continue;
        if ((entry.filename() == L"jeu.inventaire" ||
             entry.filename() == L"installation.json") &&
            unlinked_file(entry))
            continue;
#if defined(TDUR_LAUNCHER_FIXTURE)
        if ((entry.filename() == L"fake-prepared" ||
             entry.filename() == L"fake-player.log") &&
            unlinked_file(entry))
            continue;
#endif
        // A directory name, even one used for retirement, proves nothing.
        return false;
    }
    return true;
}
bool duplicate_cleanup_safe(const UpdaterConfig& config, const fs::path& keep,
                            const fs::path& package) {
    return !keep.empty() && !package.empty() &&
           !folders_overlap(config.root, keep) &&
           !folders_overlap(config.root, package) &&
           installed_release(config, true);
}

namespace {
bool completed_uninstall_log(const fs::path& path, const fs::path& root) {
    constexpr std::wstring_view prefix = L"ProjetOahu-desinstallation-";
    const auto name = path.filename().wstring();
    if (name.size() != prefix.size() + 12 || !name.starts_with(prefix) ||
        !name.ends_with(L".log") ||
        name.substr(prefix.size(), 8).find_first_not_of(L"0123456789") !=
            std::wstring::npos ||
        !unlinked_file(path))
        return false;
    std::string log, error;
    if (!read_small_file(path, 65536, log, error))
        return false;
    const auto first = " uninstall " + narrow(root.wstring()) + ", progress ";
    const auto date = narrow(name.substr(prefix.size(), 8));
    return log.size() > 21 && log[4] == '-' && log[7] == '-' &&
           log[10] == 'T' && log[19] == 'Z' &&
           log.substr(0, 4) + log.substr(5, 2) + log.substr(8, 2) == date &&
           log.find(first) == 20 &&
           log.find(" uninstall ", 21) == std::string::npos &&
           (log.ends_with("Z uninstalled, progress kept\n") ||
            log.ends_with("Z uninstalled, nothing left\n"));
}
} // namespace

void clean_installation(const UpdaterConfig& config, const fs::path& temp) {
    std::string error;
    const auto lock = RootMutex::acquire(config.root, 0, error);
    InstallState state;
    if (!lock || !installed_release(config) ||
        !load_state(config.root, state, error) ||
        state.state != SlotState::confirmed ||
        root_use(config.root) != RootUse::idle)
        return;
    const auto current =
        verify_version_folder(config, state.current, state.current_sequence);
    if (!current.manifest)
        return;
    if (is_plain_directory(temp) && !folders_overlap(temp, config.root)) {
        for (const auto& path : children_of(temp)) {
            if (completed_uninstall_log(path, config.root)) {
                DeleteFileW(path.c_str());
                continue;
            }
            const auto name = path.filename().wstring();
            constexpr std::wstring_view prefix =
                L"ProjetOahu-lanceur-desinstallation-";
            if (name.starts_with(prefix) && name.ends_with(L".exe") &&
                name.size() > prefix.size() + 4 &&
                name.substr(prefix.size(), name.size() - prefix.size() - 4)
                        .find_first_not_of(L"0123456789") ==
                    std::wstring::npos &&
                unlinked_file(path)) {
                FileDigest found;
                if (hash_file(path, found, error) &&
                    std::ranges::any_of(current.manifest->files,
                                        [&](const auto& file) {
                                            return file.role == "launcher" &&
                                                   file.size == found.size &&
                                                   file.sha256 == found.sha256;
                                        }))
                    DeleteFileW(path.c_str());
            }
        }
    }
    apply_retention(config, state);
}

void apply_retention(const UpdaterConfig& config, const InstallState& state) {
    std::string error;
    if (!is_plain_directory(config.root) ||
        !is_plain_directory(config.root / L"etat") ||
        !is_plain_directory(programme_folder(config.root)))
        return;
    const auto checked =
        verify_version_folder(config, state.current, state.current_sequence);
    if (!checked.ok || !checked.manifest)
        return;
    const auto discard = [&](const fs::path& dir, bool moved) {
        if (!(moved ? remove_tree(dir, error) : retire_folder(dir, error)))
            note(config, "version kept: " + error);
        else
            note(config,
                 "removed old version " + narrow(dir.filename().wstring()));
    };
    for (const auto& path : children_of(programme_folder(config.root))) {
        auto name = path.filename().wstring();
        const auto mark = name.find(kRetiredMark);
        if (mark != std::wstring::npos) {
            if (!numeric_pair(name.substr(mark + kRetiredMark.size())))
                continue;
            name.resize(mark);
        }
        const auto version = parse_version(narrow(name));
        if (!version || *version == state.current || state.previous == version)
            continue;
        if (owned_version(config, path, *version, mark != std::wstring::npos))
            discard(path, mark != std::wstring::npos);
    }
    const auto pending = staging_folder(config.root);
    if (is_plain_directory(pending))
        for (const auto& path : children_of(pending)) {
            const auto name = path.filename().wstring();
            if (!name.ends_with(L".partiel") || staging_in_use(path) ||
                !is_plain_directory(path))
                continue;
            const auto marker = read_marker(path);
            if (!marker)
                continue;
            const auto versionPrefix = widen(to_string(marker->version) + "-");
            const auto prefix =
                versionPrefix + std::to_wstring(marker->sequence) + L"-";
            constexpr std::wstring_view suffix = L".partiel";
            if (name.starts_with(prefix) &&
                numeric_pair(std::wstring_view(name).substr(
                    versionPrefix.size(),
                    name.size() - versionPrefix.size() - suffix.size())) &&
                owned_version(config, path, marker->version, true))
                discard(path, true);
        }
    if (state.state != SlotState::confirmed)
        return;
    for (const auto& path : children_of(config.root / L"etat")) {
        const auto name = path.filename().wstring();
        if ((name == L"ProjetOahu.exe.part" ||
             (name.starts_with(L"bootstrap-") && name.ends_with(L".part") &&
              name.size() > 15 &&
              numeric_pair(name.substr(10, name.size() - 15)))) &&
            unlinked_file(path) && matches_bootstrap(*checked.manifest, path))
            DeleteFileW(path.c_str());
    }
    prune_cache(config);
}

} // namespace tdur::launcher
