#include "tdur/mod/observation_hooks.hpp"
#include "tdur/mod/data_write_area.hpp"
#include "tdur/mod/native_input_path.hpp"
#include "tdur/mod/native_service_path.hpp"
#include "tdur/mod/save_path.hpp"

#include <detours.h>
#include <intrin.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winternl.h>

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace {
constexpr size_t Capacity = 1024;
using NativeCreateFile = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK,
                                          POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
                                          PLARGE_INTEGER, ULONG, ULONG, ULONG,
                                          ULONG, PVOID, ULONG);
auto realFolderA = &SHGetFolderPathA;
auto realFolderW = &SHGetFolderPathW;
auto realKnownFolder = &SHGetKnownFolderPath;
auto realShellA = &ShellExecuteA;
auto realShellW = &ShellExecuteW;
auto realShellExA = &ShellExecuteExA;
auto realShellExW = &ShellExecuteExW;
auto realProcessA = &CreateProcessA;
auto realProcessW = &CreateProcessW;
auto realAsUserA = &CreateProcessAsUserA;
auto realAsUserW = &CreateProcessAsUserW;
auto realWithLogon = &CreateProcessWithLogonW;
auto realWithToken = &CreateProcessWithTokenW;
auto realWinExec = &WinExec;
NativeCreateFile realNativeCreateFile = nullptr;
std::array<wchar_t, Capacity> privateRoot{};
std::array<char, MAX_PATH> privateAnsi{};
std::array<wchar_t, Capacity> sourceRoot{};
std::array<wchar_t, Capacity> sourceInstallation{};
bool frameTimesEnabled = false;
std::array<std::array<wchar_t, Capacity>, 26> nativeVolumes{};
HANDLE logFile = INVALID_HANDLE_VALUE;
SRWLOCK logLock = SRWLOCK_INIT;
thread_local bool internalOperation = false;

// Documents decisions (accepted and refused, D3) and NT name-form refusals (D1)
// are written one line per call up to this count per event name and process,
// then counted exactly in the periodic summaries, which keeps the flood
// witness log bounded.
constexpr uint64_t DecisionLines = 512;

// Write-intent opens of a save path are written one line per
// call up to this count per event name and process, then counted in the
// periodic summaries. The eight-line sample of file-write-observed and of
// unconfined-write-refused is spent at startup, and a summary names only the
// path of the call that triggers it: neither can tell which save entry a
// session created, replaced or was refused.
constexpr uint64_t SaveLines = 4096;

struct FrequentEvent {
    const char* name;
    uint64_t individualLimit = 8;
    std::atomic<uint64_t> total{};
    std::atomic<uint64_t> nonzero{};
    std::atomic<uint64_t> emptyPaths{};
    std::atomic<uint64_t> reported{};
    std::atomic<uint64_t> lastTick{};
    std::atomic_flag summaryLock{};
};
constinit std::array<FrequentEvent, 16> frequentEvents{
    {{"native-input-open-forwarded"},
     {"file-write-observed"},
     {"file-write-reopened"},
     {"game-data-write-failed", 64},
     {"folder-a-redirected", DecisionLines},
     {"folder-a-refused", DecisionLines},
     {"folder-w-redirected", DecisionLines},
     {"folder-w-refused", DecisionLines},
     {"known-folder-redirected", DecisionLines},
     {"known-folder-refused", DecisionLines},
     {"DirectInput8Create-forwarded"},
     {"unconfined-write-refused"},
     {"nt-name-form-refused", DecisionLines},
     {"native-service-open-forwarded"},
     {"save-write-observed", SaveLines},
     {"save-write-refused", SaveLines}}};

struct InternalCall {
    bool previous = internalOperation;
    InternalCall() { internalOperation = true; }
    ~InternalCall() { internalOperation = previous; }
};

bool Prefix(const wchar_t* path, const wchar_t* root) noexcept {
    const auto length = std::wcslen(root);
    return length > 0 && std::wcslen(path) >= length &&
           CompareStringOrdinal(path, int(length), root, int(length), TRUE) ==
               CSTR_EQUAL &&
           (path[length] == L'\0' || path[length] == L'\\');
}

void StripWin32Prefix(wchar_t* path) noexcept {
    if (std::wcsncmp(path, L"\\\\?\\", 4) == 0 ||
        std::wcsncmp(path, L"\\??\\", 4) == 0) {
        std::memmove(path, path + 4,
                     (std::wcslen(path + 4) + 1) * sizeof(wchar_t));
    }
}

// Replaces the first link of `path` (a component that ends at `end`) by the
// folder it leads to, as Windows itself follows it. False when the link leads
// nowhere, out of the drive letters, or too far for the buffer.
bool FollowLink(std::array<wchar_t, Capacity>& path, size_t end) noexcept {
    const wchar_t saved = path[end];
    path[end] = L'\0';
    const HANDLE folder = CreateFileW(
        path.data(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    path[end] = saved;
    if (folder == INVALID_HANDLE_VALUE)
        return false;
    std::array<wchar_t, Capacity> target{};
    const DWORD size =
        GetFinalPathNameByHandleW(folder, target.data(), DWORD(target.size()),
                                  FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(folder);
    if (size == 0 || size >= target.size())
        return false;
    StripWin32Prefix(target.data());
    if (std::wcslen(target.data()) < 3 || target[1] != L':' ||
        target[2] != L'\\' ||
        std::wcslen(target.data()) + std::wcslen(path.data() + end) >=
            target.size())
        return false;
    // "D:\" already ends with the separator the rest begins with.
    auto used = std::wcslen(target.data());
    if (target[used - 1] == L'\\' && path[end] == L'\\')
        target[--used] = L'\0';
    std::wcscat(target.data(), path.data() + end);
    path = target;
    return true;
}

constexpr auto ReparseMet = static_cast<NTSTATUS>(0xC000050BUL);
constexpr ULONG DontReparse = 0x1000u; // OBJ_DONT_REPARSE

NTSTATUS OpenNative(PHANDLE handle, ACCESS_MASK access,
                    POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK status,
                    PLARGE_INTEGER allocation, ULONG fileAttributes,
                    ULONG sharing, ULONG disposition, ULONG options, PVOID ea,
                    ULONG eaBytes) noexcept {
#ifdef TDUR_TEST_REPARSE_EVERYWHERE
    // A tester's computer: every absolute name meets a reparse.
    if ((attributes->Attributes & DontReparse) != 0 &&
        attributes->RootDirectory == nullptr)
        return ReparseMet;
#endif
    return realNativeCreateFile(handle, access, attributes, status, allocation,
                                fileAttributes, sharing, disposition, options,
                                ea, eaBytes);
}

// The name of the device and folder an existing path really leads to: no
// drive letter, so a letter that stands for a folder cannot hide it.
bool DevicePath(const wchar_t* path,
                std::array<wchar_t, Capacity>& real) noexcept {
    const HANDLE file = CreateFileW(
        path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD size =
        GetFinalPathNameByHandleW(file, real.data(), DWORD(real.size()),
                                  FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    // A folder above that cannot be listed refuses the normalized name only.
    if (size == 0)
        size = GetFinalPathNameByHandleW(file, real.data(), DWORD(real.size()),
                                         FILE_NAME_OPENED | VOLUME_NAME_NT);
    CloseHandle(file);
    if (size == 0 || size >= real.size())
        return false;
    if (real[size - 1] == L'\\')
        real[size - 1] = L'\0';
    return true;
}

// Same, for a path whose last names may not exist yet.
bool FutureDevicePath(const wchar_t* path,
                      std::array<wchar_t, Capacity>& real) noexcept {
    std::array<wchar_t, Capacity> known{};
    if (std::wcslen(path) >= known.size())
        return false;
    std::wcscpy(known.data(), path);
    for (;;) {
        if (DevicePath(known.data(), real)) {
            const wchar_t* rest = path + std::wcslen(known.data());
            while (*rest == L'\\')
                ++rest;
            const auto used = std::wcslen(real.data());
            if (*rest == L'\0')
                return true;
            if (used + 1 + std::wcslen(rest) >= real.size())
                return false;
            real[used] = L'\\';
            std::wcscpy(real.data() + used + 1, rest);
            return true;
        }
        auto* cut = std::wcsrchr(known.data(), L'\\');
        if (!cut || cut == known.data())
            return false;
        if (cut[1] == L'\0')
            return false; // The root of the drive itself does not open.
        cut[cut > known.data() && cut[-1] == L':' ? 1 : 0] = L'\0';
    }
}

constexpr wchar_t NetworkDevice[] = L"\\Device\\Mup";

// Whether a path starts with the letter of a volume, not of a folder (SUBST)
// nor of a share.
bool VolumeLetter(const wchar_t* path) noexcept {
    std::array<wchar_t, Capacity> device{};
    const wchar_t letter[] = {path[0], path[0] ? path[1] : L'\0', L'\0'};
    return letter[1] == L':' &&
           QueryDosDeviceW(letter, device.data(), DWORD(device.size())) != 0 &&
           Prefix(device.data(), L"\\Device") &&
           !Prefix(device.data(), NetworkDevice) &&
           !Prefix(device.data(), L"\\Device\\LanmanRedirector");
}

// Before a write is opened again without OBJ_DONT_REPARSE: the rules once
// more, on the place it really leads to. A drive letter can stand for a
// folder of the source, and no attribute of a folder shows it. Returns why the
// write stays refused, or nullptr.
const char* ProtectedPlace(const wchar_t* path, bool destructive) noexcept {
    constexpr auto Behind = "source-behind-a-drive";
    constexpr auto Unknown = "real-place-unknown";
    std::array<wchar_t, Capacity> folder{}, real{}, own{}, root{};
    if (std::wcslen(path) >= folder.size())
        return Unknown;
    std::wcscpy(folder.data(), path);
    // The folder, not the file: the file may itself be the redirected copy.
    auto* leaf = std::wcsrchr(folder.data(), L'\\');
    if (!leaf)
        return Unknown;
    const bool drive = leaf > folder.data() && leaf[-1] == L':';
    leaf[drive ? 1 : 0] = L'\0';
    const wchar_t* name = path + (leaf - folder.data()) + 1;
    const bool known = FutureDevicePath(folder.data(), real);
    // A share can lead back to this computer: its name does not show it.
    if (known && Prefix(real.data(), NetworkDevice))
        return "network-share";
    if (known && *name != L'\0') {
        const auto used = std::wcslen(real.data());
        if (used + 1 + std::wcslen(name) >= real.size())
            return Unknown;
        real[used] = L'\\';
        std::wcscpy(real.data() + used + 1, name);
    }
    for (const auto* place : {&sourceRoot, &sourceInstallation}) {
        // A source that is a whole drive is not protected by the names either.
        if (std::wcslen(place->data()) <= 3)
            continue;
        if (!known || !FutureDevicePath(place->data(), root)) {
            // The names were already compared: between volumes, they decide.
            if (VolumeLetter(path) && VolumeLetter(place->data()))
                continue;
            return Unknown;
        }
        if (destructive && Prefix(root.data(), real.data()))
            return Behind;
        if (Prefix(real.data(), root.data()) &&
            !(place == &sourceRoot && DevicePath(privateRoot.data(), own) &&
              Prefix(real.data(), own.data())))
            return Behind;
    }
    return nullptr;
}

// Once per game, when Windows reports a link on a write: which step does it.
// The folder is opened with the flag by its letter, by the name of its volume,
// then the drive alone. No path, no name: only the kind of letter and statuses.
void RecordLinkCause(const wchar_t* path) noexcept {
    static std::atomic_flag done;
    if (done.test_and_set())
        return;
    std::array<wchar_t, Capacity> name{}, real{}, device{};
    const auto open = [](const wchar_t* native) {
        UNICODE_STRING text{};
        const auto bytes = std::wcslen(native) * sizeof(wchar_t);
        if (bytes == 0 || bytes > 0xFFF0)
            return static_cast<NTSTATUS>(0xC0000033UL);
        text.Buffer = const_cast<wchar_t*>(native);
        text.Length = text.MaximumLength = USHORT(bytes);
        OBJECT_ATTRIBUTES attributes{};
        InitializeObjectAttributes(&attributes, &text,
                                   OBJ_CASE_INSENSITIVE | DontReparse, nullptr,
                                   nullptr);
        IO_STATUS_BLOCK status{};
        HANDLE handle = nullptr;
        const auto result = OpenNative(
            &handle, SYNCHRONIZE | FILE_READ_ATTRIBUTES, &attributes, &status,
            nullptr, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
        if (result >= 0)
            CloseHandle(handle);
        return result;
    };
    if (std::wcslen(path) + 5 >= name.size() || path[0] == L'\0' ||
        path[1] != L':')
        return;
    std::wcscpy(name.data(), L"\\??\\");
    std::wcscat(name.data(), path);
    if (auto* leaf = std::wcsrchr(name.data() + 6, L'\\'))
        leaf[leaf == name.data() + 6 ? 1 : 0] = L'\0';
    const auto byLetter = open(name.data());
    const bool resolved = FutureDevicePath(name.data() + 4, real);
    const auto byVolume = open(real.data());
    name[7] = L'\0';
    const auto drive = open(name.data());
    const wchar_t letter[] = {path[0], L':', L'\0'};
    const char* kind =
        QueryDosDeviceW(letter, device.data(), DWORD(device.size())) == 0
            ? "unknown"
        : VolumeLetter(path)                 ? "volume"
        : Prefix(device.data(), L"\\??")     ? "folder"
        : Prefix(device.data(), L"\\Device") ? "share"
                                             : "other";
    char text[192]{};
    std::snprintf(text, sizeof(text),
                  "letter=%s by_letter=0x%08lX by_volume=0x%08lX "
                  "drive=0x%08lX resolved=%d",
                  kind, static_cast<unsigned long>(byLetter),
                  static_cast<unsigned long>(byVolume),
                  static_cast<unsigned long>(drive), resolved ? 1 : 0);
    TdurObservationRecord("file-link-cause", ERROR_SUCCESS, nullptr, text);
}

// `follow_links` is for the write requests of the game: Windows gives old
// names of its own folders as links ("All Users", "Documents and Settings"),
// and a player may have moved a folder. The rules are then applied to the
// place the link leads to. Everything else keeps refusing a link.
bool CanonicalPath(const wchar_t* input, std::array<wchar_t, Capacity>& result,
                   bool* missing_parent = nullptr,
                   bool* trailing_separator = nullptr,
                   bool follow_links = false,
                   bool follow_leaf = false) noexcept {
    if (missing_parent)
        *missing_parent = false;
    if (trailing_separator)
        *trailing_separator = false;
    const DWORD length =
        GetFullPathNameW(input, DWORD(result.size()), result.data(), nullptr);
    if (length == 0 || length >= result.size()) {
        return false;
    }
    StripWin32Prefix(result.data());
    if (std::wcslen(result.data()) < 3 || result[1] != L':' ||
        result[2] != L'\\') {
        return false;
    }
    for (auto& character : result) {
        if (character == L'/') {
            character = L'\\';
        }
    }
    // A trailing separator names the leaf itself, never one of its parents:
    // only the components before the leaf must exist. The caller restores the
    // separator so the system keeps the last word on file versus directory
    // semantics (D2).
    auto used = std::wcslen(result.data());
    while (used > 3 && result[used - 1] == L'\\') {
        result[--used] = L'\0';
        if (trailing_separator)
            *trailing_separator = true;
    }
    int links = 0;
    for (size_t index = 3; index <= used; ++index) {
        if (result[index] != L'\\' && result[index] != L'\0') {
            continue;
        }
        const wchar_t saved = result[index];
        result[index] = L'\0';
        const DWORD attributes = GetFileAttributesW(result.data());
        const DWORD error = attributes == INVALID_FILE_ATTRIBUTES
                                ? GetLastError()
                                : ERROR_SUCCESS;
        result[index] = saved;
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            // A cloud folder keeps the attribute but leads to itself.
            if (!follow_links || (index == used && !follow_leaf) ||
                ++links > 16 || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
                return false;
            const std::array<wchar_t, Capacity> before = result;
            if (!FollowLink(result, index))
                return false;
            used = std::wcslen(result.data());
            if (_wcsicmp(before.data(), result.data()) != 0)
                index = 2; // from the start, on the place it leads to
            continue;
        }
        if (attributes == INVALID_FILE_ATTRIBUTES && index != used) {
            if (missing_parent && (error == ERROR_FILE_NOT_FOUND ||
                                   error == ERROR_PATH_NOT_FOUND))
                *missing_parent = true;
            return false;
        }
    }
    std::array<wchar_t, Capacity> expanded{};
    const DWORD expandedLength = GetLongPathNameW(
        result.data(), expanded.data(), DWORD(expanded.size()));
    if (expandedLength > 0 && expandedLength < expanded.size()) {
        result = expanded;
    } else {
        auto* separator = std::wcsrchr(result.data(), L'\\');
        if (separator == nullptr) {
            return false;
        }
        const size_t offset = size_t(separator - result.data());
        std::array<wchar_t, Capacity> leaf{};
        std::wcscpy(leaf.data(), separator);
        result[offset] = L'\0';
        const DWORD parentLength = GetLongPathNameW(
            result.data(), expanded.data(), DWORD(expanded.size()));
        result[offset] = L'\\';
        if (parentLength == 0 ||
            parentLength + std::wcslen(leaf.data()) >= expanded.size()) {
            return false;
        }
        std::wcscat(expanded.data(), leaf.data());
        result = expanded;
    }
    auto finalLength = std::wcslen(result.data());
    while (finalLength > 3 && result[finalLength - 1] == L'\\') {
        result[--finalLength] = L'\0';
    }
    return true;
}

// Category of the NT object name, decided before any canonicalization
// (D1). Only file_path may reach CanonicalPath.
enum class NameForm {
    file_path,
    relative_without_root,
    absolute_with_root,
    dos_device,
    dos_unc,
    dos_volume,
    dos_drive_relative,
};

bool DriveLetter(wchar_t character) noexcept {
    return (character >= L'A' && character <= L'Z') ||
           (character >= L'a' && character <= L'z');
}

struct Refusal {
    DWORD error;
    NTSTATUS status;
};

// Missing parents and the two NT syntax forms reproduce the status the system
// returns for the same request (measured locally); every other refusal is
// confinement and returns access denied.
Refusal RefusalStatus(NameForm form, bool missing_parent) noexcept {
    if (missing_parent)
        return {ERROR_PATH_NOT_FOUND, static_cast<NTSTATUS>(0xC000003AUL)};
    if (form == NameForm::relative_without_root)
        return {ERROR_BAD_PATHNAME, static_cast<NTSTATUS>(0xC000003BUL)};
    if (form == NameForm::absolute_with_root)
        return {ERROR_INVALID_PARAMETER, static_cast<NTSTATUS>(0xC000000DUL)};
    return {ERROR_ACCESS_DENIED, static_cast<NTSTATUS>(0xC0000022UL)};
}

bool NativePath(const OBJECT_ATTRIBUTES& attributes,
                std::array<wchar_t, Capacity>& result, const char*& reason,
                NameForm& form) noexcept {
    form = NameForm::file_path;
    if (attributes.ObjectName == nullptr) {
        reason = "object-name-missing";
        return false;
    }
    if (attributes.ObjectName->Buffer == nullptr) {
        reason = "object-name-buffer-null";
        return false;
    }
    if (attributes.ObjectName->Length % sizeof(wchar_t) != 0) {
        reason = "object-name-odd-length";
        return false;
    }
    const size_t count = attributes.ObjectName->Length / sizeof(wchar_t);
    if (count == 0) {
        reason = "object-name-empty";
        return false;
    }
    if (count >= result.size()) {
        reason = "object-name-too-long";
        return false;
    }
    std::array<wchar_t, Capacity> name{};
    std::memcpy(name.data(), attributes.ObjectName->Buffer,
                count * sizeof(wchar_t));
    if (attributes.RootDirectory != nullptr && name[0] == L'\\') {
        // The system rejects an absolute name relative to a root handle with
        // STATUS_INVALID_PARAMETER; never ignore the root to open the name.
        form = NameForm::absolute_with_root;
        reason = "absolute-name-with-root";
        return false;
    }
    if (attributes.RootDirectory != nullptr) {
        const DWORD size = GetFinalPathNameByHandleW(
            attributes.RootDirectory, result.data(), DWORD(result.size()),
            FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (size == 0) {
            reason = "relative-root-not-file-handle";
            return false;
        }
        if (size + count + 1 >= result.size()) {
            reason = "relative-path-too-long";
            return false;
        }
        StripWin32Prefix(result.data());
        std::wcscat(result.data(), L"\\");
        std::wcscat(result.data(), name.data());
        return true;
    }
    if (name[0] != L'\\') {
        // Without a root handle the system requires a fully qualified name
        // (STATUS_OBJECT_PATH_SYNTAX_BAD). Never resolve a bare name against
        // the current directory.
        form = NameForm::relative_without_root;
        reason = "relative-name-without-root";
        return false;
    }
    // \DosDevices is the older name of \??: the same files, the same rules.
    constexpr std::wstring_view older = L"\\DosDevices\\";
    if (count > older.size() &&
        CompareStringOrdinal(name.data(), int(older.size()), older.data(),
                             int(older.size()), TRUE) == CSTR_EQUAL) {
        std::wmemmove(name.data() + 4, name.data() + older.size(),
                      count - older.size() + 1);
        std::wmemcpy(name.data(), L"\\??\\", 4);
    }
    if (std::wcsncmp(name.data(), L"\\??\\", 4) == 0) {
        // Only \??\X:\ designates a file path. Any other DOS device form
        // (device, Global\, pipe\, UNC\, Volume{...}, GLOBALROOT, bare X: or
        // X:relative) is refused for confinement, never turned into a file.
        const wchar_t* dos = name.data() + 4;
        if (DriveLetter(dos[0]) && dos[1] == L':') {
            if (dos[2] == L'\\') {
                std::wcscpy(result.data(), dos);
                return true;
            }
            form = dos[2] == L'\0' ? NameForm::dos_volume
                                   : NameForm::dos_drive_relative;
            reason =
                dos[2] == L'\0' ? "dos-volume-device" : "dos-drive-relative";
            return false;
        }
        const bool unc =
            CompareStringOrdinal(dos, 4, L"UNC\\", 4, TRUE) == CSTR_EQUAL;
        form = unc ? NameForm::dos_unc : NameForm::dos_device;
        reason = unc ? "dos-unc-path" : "dos-device-namespace";
        return false;
    }
    for (size_t index = 0; index < nativeVolumes.size(); ++index) {
        const auto& volume = nativeVolumes[index];
        const auto length = std::wcslen(volume.data());
        if (length > 0 && Prefix(name.data(), volume.data())) {
            result[0] = wchar_t(L'A' + index);
            result[1] = L':';
            std::wcscpy(result.data() + 2, name.data() + length);
            return true;
        }
    }
    reason = "native-object-not-file-volume";
    return false;
}

bool IsNativeInputOpen(const OBJECT_ATTRIBUTES* attributes,
                       std::array<wchar_t, Capacity>& path) noexcept {
    if (!attributes || !attributes->ObjectName ||
        !attributes->ObjectName->Buffer ||
        attributes->ObjectName->Length % sizeof(wchar_t) != 0) {
        return false;
    }
    const size_t length = attributes->ObjectName->Length / sizeof(wchar_t);
    if (length == 0 || length >= path.size()) {
        return false;
    }
    std::memcpy(path.data(), attributes->ObjectName->Buffer,
                length * sizeof(wchar_t));
    if (attributes->RootDirectory) {
        return false;
    }
    const auto input = tdur::mod::ClassifyNativeInputPath(
        std::wstring_view(path.data(), length));
    if (!input) {
        return false;
    }
    if (input->kind != tdur::mod::NativeInputKind::hid_interface) {
        return true;
    }
    std::array<wchar_t, Capacity> alias{};
    std::array<wchar_t, Capacity> target{};
    std::memcpy(alias.data(), input->alias.data(),
                input->alias.size() * sizeof(wchar_t));
    return QueryDosDeviceW(alias.data(), target.data(), DWORD(target.size())) !=
               0 &&
           tdur::mod::IsSimpleInputDeviceTarget(target.data());
}

// Dedicated line of a write-intent open whose path has a
// "savegame" component, beside the generic event of the same call. `decision`
// is "admitted", the refusal reason or the refusal event; the request's
// access, disposition and options follow it. No caller address: the return of
// this hook lies in the system libraries, and the game's frames are not read.
void RecordSaveWrite(const char* event, DWORD error, const wchar_t* path,
                     const char* decision, ACCESS_MASK access,
                     ULONG disposition, ULONG options) noexcept {
    char reason[160]{};
    std::snprintf(reason, sizeof(reason),
                  "%s access=0x%08lx disposition=0x%08lx options=0x%08lx",
                  decision, static_cast<unsigned long>(access),
                  static_cast<unsigned long>(disposition),
                  static_cast<unsigned long>(options));
    TdurObservationRecord(event, error, path, reason);
}

std::wstring_view GameFolder() noexcept {
    static std::array<wchar_t, Capacity> folder{};
    static const size_t size = [] {
        const DWORD used =
            GetModuleFileNameW(nullptr, folder.data(), DWORD(folder.size()));
        if (used == 0 || used >= folder.size())
            return size_t{0};
        const auto* end = std::wcsrchr(folder.data(), L'\\');
        return end ? size_t(end - folder.data()) + 1 : size_t{0};
    }();
    return {folder.data(), size};
}

// One line per write of the game that did not go through, with what a tester's
// report needs to tell why: who refused, the kind of place, the status, and
// the state of the file. The report cuts the path, so none is given.
void RecordFailedWrite(const char* by, NTSTATUS status, const wchar_t* path,
                       const char* why, ACCESS_MASK access, ULONG disposition,
                       ULONG options, bool canonical) noexcept {
    // Ordinary answers: absent, no such folder, already there, a folder.
    switch (static_cast<DWORD>(status)) {
    case 0xC0000034UL:
    case 0xC000003AUL:
    case 0xC0000035UL:
    case 0xC00000BAUL:
        return;
    default:
        break;
    }
    try {
        const char* area = tdur::mod::DataWriteArea(path, GameFolder());
        if (!area)
            return;
        const DWORD file =
            canonical ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
        char text[320]{};
        std::snprintf(
            text, sizeof(text),
            "by=%s area=%s why=%s access=0x%08lx disposition=%lu "
            "options=0x%08lx exists=%d read_only=%d hidden=%d system=%d",
            by, area, why ? why : "none", static_cast<unsigned long>(access),
            static_cast<unsigned long>(disposition),
            static_cast<unsigned long>(options),
            file != INVALID_FILE_ATTRIBUTES,
            file != INVALID_FILE_ATTRIBUTES &&
                (file & FILE_ATTRIBUTE_READONLY) != 0,
            file != INVALID_FILE_ATTRIBUTES &&
                (file & FILE_ATTRIBUTE_HIDDEN) != 0,
            file != INVALID_FILE_ATTRIBUTES &&
                (file & FILE_ATTRIBUTE_SYSTEM) != 0);
        TdurObservationRecord("game-data-write-failed", DWORD(status), nullptr,
                              text);
    } catch (...) {
        // The generic event below still counts the refusal.
    }
}

NTSTATUS NTAPI ObserveNativeCreateFile(
    PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
    PIO_STATUS_BLOCK status, PLARGE_INTEGER allocation, ULONG fileAttributes,
    ULONG sharing, ULONG disposition, ULONG options, PVOID ea, ULONG eaBytes) {
    constexpr ACCESS_MASK Writes = GENERIC_WRITE | GENERIC_ALL |
                                   FILE_WRITE_DATA | FILE_APPEND_DATA |
                                   FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                                   DELETE | WRITE_DAC | WRITE_OWNER;
    const bool writing =
        (access & Writes) != 0 || disposition != 1 || (options & 0x1000u) != 0;
    if (internalOperation || !writing) {
        return realNativeCreateFile(handle, access, attributes, status,
                                    allocation, fileAttributes, sharing,
                                    disposition, options, ea, eaBytes);
    }
    InternalCall internal;
    std::array<wchar_t, Capacity> inputPath{};
    if (IsNativeInputOpen(attributes, inputPath)) {
        // Preserve the native device name and every original argument. Never
        // route an input-device symbolic link through DOS/CWD normalization.
        const auto result = realNativeCreateFile(
            handle, access, attributes, status, allocation, fileAttributes,
            sharing, disposition, options, ea, eaBytes);
        TdurObservationRecord("native-input-open-forwarded", DWORD(result),
                              inputPath.data());
        return result;
    }
    if (attributes && attributes->ObjectName &&
        attributes->ObjectName->Buffer &&
        attributes->ObjectName->Length % sizeof(wchar_t) == 0) {
        const auto length = attributes->ObjectName->Length / sizeof(wchar_t);
        if (length > 0 && length < inputPath.size()) {
            const auto service = tdur::mod::ClassifyNativeServicePath(
                std::wstring_view(inputPath.data(), length),
                attributes->RootDirectory != nullptr);
            bool forward = service.has_value();
            if (forward) {
                const auto result = realNativeCreateFile(
                    handle, access, attributes, status, allocation,
                    fileAttributes, sharing, disposition, options, ea, eaBytes);
                TdurObservationRecord("native-service-open-forwarded",
                                      DWORD(result), inputPath.data());
                return result;
            }
        }
    }
    std::array<wchar_t, Capacity> windowsPath{};
    std::array<wchar_t, Capacity> canonical{};
    const char* reason = "attributes-missing";
    NameForm form = NameForm::file_path;
    bool missing_parent = false;
    bool trailing_separator = false;
    const bool resolved = attributes != nullptr &&
                          NativePath(*attributes, windowsPath, reason, form);
    bool allowed = resolved;
    if (allowed) {
        reason = "noncanonical-or-reparse-file-path";
        // A request on the link itself (its deletion, its target) is refused.
        // A creation is not one: Windows answers that the folder exists.
        constexpr ULONG OpenLink = 0x00200000u; // FILE_OPEN_REPARSE_POINT
        constexpr ULONG Create = 2u;            // FILE_CREATE
        const bool leaf =
            disposition == Create ||
            ((options & (OpenLink | 0x1000u)) == 0 && (access & DELETE) == 0);
        allowed = CanonicalPath(windowsPath.data(), canonical, &missing_parent,
                                &trailing_separator, true, leaf);
        if (missing_parent)
            reason = "parent-directory-missing";
    }
    const bool protectedSource = allowed &&
                                 Prefix(canonical.data(), sourceRoot.data()) &&
                                 !Prefix(canonical.data(), privateRoot.data());
    const bool protectedInstallation =
        allowed && sourceInstallation[0] != L'\0' &&
        Prefix(canonical.data(), sourceInstallation.data());
    const bool destructiveAncestor =
        allowed && (access & (DELETE | WRITE_DAC | WRITE_OWNER)) != 0 &&
        (Prefix(sourceRoot.data(), canonical.data()) ||
         (sourceInstallation[0] != L'\0' &&
          Prefix(sourceInstallation.data(), canonical.data())));
#ifdef TDUR_MUTANT_ALLOW_SOURCE_WRITE
    const bool denySource = false;
#else
    const bool denySource = protectedSource;
#endif
    if (!allowed || denySource || protectedInstallation ||
        destructiveAncestor) {
        const bool nameForm = !allowed && form != NameForm::file_path;
        const auto* event =
            nameForm                ? "nt-name-form-refused"
            : !allowed              ? "unconfined-write-refused"
            : protectedInstallation ? "source-installation-write-refused"
            : destructiveAncestor   ? "source-ancestor-change-refused"
                                    : "source-write-refused";
        const auto [error, denied] = RefusalStatus(form, missing_parent);
        TdurObservationRecord(event, error,
                              allowed ? canonical.data()
                                      : (inputPath[0] != L'\0'
                                             ? inputPath.data()
                                             : windowsPath.data()),
                              allowed ? nullptr : reason);
        // The save line names the most resolved form of the request: the
        // canonical path, else the absolute path NativePath built (a name
        // relative to a root handle included), else the name as requested.
        RecordFailedWrite("oahu", denied,
                          allowed    ? canonical.data()
                          : resolved ? windowsPath.data()
                                     : inputPath.data(),
                          allowed ? event : reason, access, disposition,
                          options, allowed);
        const wchar_t* savePath = allowed    ? canonical.data()
                                  : resolved ? windowsPath.data()
                                             : inputPath.data();
        if (tdur::mod::HasSaveComponent(savePath)) {
            RecordSaveWrite("save-write-refused", error, savePath,
                            allowed ? event : reason, access, disposition,
                            options);
        }
        // Do not issue an open/create through an unresolved path. Preserve
        // missing-parent semantics so the caller can create its directories
        // and retry. Reparse/unknown paths and DOS device forms still return
        // access denied; the two NT syntax forms return the system status.
        if (handle) {
            *handle = nullptr;
        }
        if (status) {
            status->Status = denied;
            status->Information = 0;
        }
        return denied;
    }
    // Absolute DOS path plus OBJ_DONT_REPARSE prevents CWD and reparse
    // traversal changes between the guard and the actual kernel open. A
    // trailing separator of the request is restored after the checks, so the
    // system itself decides file versus directory (D2).
    std::array<wchar_t, Capacity + 8> absolute{};
    std::wcscpy(absolute.data(), L"\\??\\");
    std::wcscat(absolute.data(), canonical.data());
    if (trailing_separator) {
        // A link may lead to the root of a drive, which already has it.
        if (absolute[std::wcslen(absolute.data()) - 1] != L'\\')
            std::wcscat(absolute.data(), L"\\");
    } else {
        // Win32 drops the spaces and dots that end a name, the native open
        // keeps them: another file would be opened without them.
        const std::wstring_view asked(windowsPath.data());
        const auto end = asked.find_last_not_of(L" .");
        const auto used = std::wcslen(absolute.data());
        if (end != std::wstring_view::npos && asked[end] != L'\\' &&
            asked[end] != L'/' && end + 1 < asked.size()) {
            // Never the shortened name when the one asked for does not fit.
            if (used + asked.size() - end > absolute.size()) {
                constexpr auto invalid = static_cast<NTSTATUS>(0xC0000033UL);
                if (handle)
                    *handle = nullptr;
                if (status) {
                    status->Status = invalid;
                    status->Information = 0;
                }
                return invalid;
            }
            std::wcscat(absolute.data(), windowsPath.data() + end + 1);
        }
    }
    UNICODE_STRING name{};
    name.Buffer = absolute.data();
    name.Length = USHORT(std::wcslen(name.Buffer) * sizeof(wchar_t));
    name.MaximumLength = USHORT(name.Length + sizeof(wchar_t));
    OBJECT_ATTRIBUTES confined = *attributes;
    confined.RootDirectory = nullptr;
    confined.ObjectName = &name;
    confined.Attributes |= DontReparse;
    auto result =
        OpenNative(handle, access, &confined, status, allocation,
                   fileAttributes, sharing, disposition, options, ea, eaBytes);
    // Without us this write succeeds. The game has no manifest, so Windows
    // redirects what it writes in a protected folder (Program Files,
    // ProgramData) to the player's VirtualStore, by a reparse; and on a
    // tester's computer every name met one. Nothing was opened: the rules are
    // applied to the real place, then the same request goes without the flag.
    if (result == ReparseMet && (attributes->Attributes & DontReparse) == 0) {
        RecordLinkCause(canonical.data());
        if (const char* why = ProtectedPlace(
                canonical.data(),
                (access & (DELETE | WRITE_DAC | WRITE_OWNER)) != 0)) {
            constexpr auto Denied = static_cast<NTSTATUS>(0xC0000022UL);
            if (handle)
                *handle = nullptr;
            if (status) {
                status->Status = Denied;
                status->Information = 0;
            }
            RecordFailedWrite("oahu", Denied, canonical.data(), why, access,
                              disposition, options, true);
            TdurObservationRecord("source-write-refused", ERROR_ACCESS_DENIED,
                                  canonical.data(), why);
            if (tdur::mod::HasSaveComponent(canonical.data()))
                RecordSaveWrite("save-write-refused", ERROR_ACCESS_DENIED,
                                canonical.data(), why, access, disposition,
                                options);
            return Denied;
        }
        confined.Attributes &= ~DontReparse;
        result = OpenNative(handle, access, &confined, status, allocation,
                            fileAttributes, sharing, disposition, options, ea,
                            eaBytes);
        TdurObservationRecord("file-write-reopened",
                              result >= 0 ? ERROR_SUCCESS : DWORD(result),
                              canonical.data());
    }
    if (result < 0)
        RecordFailedWrite("windows", result, canonical.data(), nullptr, access,
                          disposition, options, true);
    TdurObservationRecord(
        protectedSource ? "mutant-source-write" : "file-write-observed",
        result >= 0 ? ERROR_SUCCESS : DWORD(result), canonical.data());
    if (tdur::mod::HasSaveComponent(canonical.data())) {
        RecordSaveWrite(
            "save-write-observed", result >= 0 ? ERROR_SUCCESS : DWORD(result),
            canonical.data(), "admitted", access, disposition, options);
    }
    return result;
}

// Returns nullptr when the token designates the current user (or is null),
// otherwise one bounded refusal reason. Never logs or returns a SID, a handle
// value or a path; preserves the caller's last error (D3).
const char* FolderTokenRefusal(HANDLE token) noexcept {
    if (token == nullptr)
        return nullptr;
    if (token == INVALID_HANDLE_VALUE)
        return "default-user-token"; // Default User is a different scope.
    const DWORD saved = GetLastError();
    constexpr DWORD bytes = sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE;
    alignas(TOKEN_USER) std::array<unsigned char, bytes> supplied{};
    alignas(TOKEN_USER) std::array<unsigned char, bytes> current{};
    const char* refusal = "token-not-queryable";
    DWORD supplied_size{};
    if (GetTokenInformation(token, TokenUser, supplied.data(), bytes,
                            &supplied_size)) {
        refusal = "process-token-unavailable";
        HANDLE process_token = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY,
                             &process_token)) {
            DWORD current_size{};
            if (GetTokenInformation(process_token, TokenUser, current.data(),
                                    bytes, &current_size)) {
                const auto a =
                    reinterpret_cast<const TOKEN_USER*>(supplied.data());
                const auto b =
                    reinterpret_cast<const TOKEN_USER*>(current.data());
                if (!IsValidSid(a->User.Sid) || !IsValidSid(b->User.Sid))
                    refusal = "token-sid-invalid";
                else if (EqualSid(a->User.Sid, b->User.Sid))
                    refusal = nullptr;
                else
                    refusal = "token-other-user";
            }
            CloseHandle(process_token);
        }
    }
    SetLastError(saved);
    return refusal;
}

void RecordFolderRefusal(const char* event, HRESULT result, const char* reason,
                         const void* caller) noexcept {
    TdurObservationRecord(event, static_cast<DWORD>(result), nullptr, reason,
                          caller);
}

HRESULT WINAPI ObserveFolderA(HWND window, int folder, HANDLE token,
                              DWORD flags, LPSTR path) {
    const void* caller = _ReturnAddress();
    if ((folder & 0xff) != CSIDL_PERSONAL) {
        return realFolderA(window, folder, token, flags, path);
    }
    if (path == nullptr) {
        RecordFolderRefusal("folder-a-refused", E_POINTER, "null-output",
                            caller);
        return E_POINTER;
    }
    path[0] = '\0';
    if (const char* refusal = FolderTokenRefusal(token)) {
        RecordFolderRefusal("folder-a-refused", E_ACCESSDENIED, refusal,
                            caller);
        return E_ACCESSDENIED;
    }
    std::strcpy(path, privateAnsi.data());
    TdurObservationRecord("folder-a-redirected", ERROR_SUCCESS, nullptr,
                          token ? "current-user-token" : "null-token", caller);
    return S_OK;
}
HRESULT WINAPI ObserveFolderW(HWND window, int folder, HANDLE token,
                              DWORD flags, LPWSTR path) {
    const void* caller = _ReturnAddress();
    if ((folder & 0xff) != CSIDL_PERSONAL) {
        return realFolderW(window, folder, token, flags, path);
    }
    if (path == nullptr) {
        RecordFolderRefusal("folder-w-refused", E_POINTER, "null-output",
                            caller);
        return E_POINTER;
    }
    path[0] = L'\0';
    if (const char* refusal = FolderTokenRefusal(token)) {
        RecordFolderRefusal("folder-w-refused", E_ACCESSDENIED, refusal,
                            caller);
        return E_ACCESSDENIED;
    }
    std::wcscpy(path, privateRoot.data());
    TdurObservationRecord("folder-w-redirected", ERROR_SUCCESS, nullptr,
                          token ? "current-user-token" : "null-token", caller);
    return S_OK;
}
HRESULT WINAPI ObserveKnownFolder(REFKNOWNFOLDERID folder, DWORD flags,
                                  HANDLE token, PWSTR* path) {
    const void* caller = _ReturnAddress();
    if (!IsEqualGUID(folder, FOLDERID_Documents)) {
        return realKnownFolder(folder, flags, token, path);
    }
    if (path == nullptr) {
        RecordFolderRefusal("known-folder-refused", E_POINTER, "null-output",
                            caller);
        return E_POINTER;
    }
    *path = nullptr;
    if (const char* refusal = FolderTokenRefusal(token)) {
        RecordFolderRefusal("known-folder-refused", E_ACCESSDENIED, refusal,
                            caller);
        return E_ACCESSDENIED;
    }
    const size_t bytes =
        (std::wcslen(privateRoot.data()) + 1) * sizeof(wchar_t);
    auto* copy = static_cast<wchar_t*>(CoTaskMemAlloc(bytes));
    if (copy == nullptr) {
        RecordFolderRefusal("known-folder-refused", E_OUTOFMEMORY,
                            "allocation-failed", caller);
        return E_OUTOFMEMORY;
    }
    std::memcpy(copy, privateRoot.data(), bytes);
    *path = copy;
    TdurObservationRecord("known-folder-redirected", ERROR_SUCCESS, nullptr,
                          token ? "current-user-token" : "null-token", caller);
    return S_OK;
}

HINSTANCE WINAPI RefuseShellA(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT) {
    TdurObservationRecord("shell-execute-refused", ERROR_ACCESS_DENIED);
    SetLastError(ERROR_ACCESS_DENIED);
    return reinterpret_cast<HINSTANCE>(INT_PTR(SE_ERR_ACCESSDENIED));
}
HINSTANCE WINAPI RefuseShellW(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) {
    TdurObservationRecord("shell-execute-refused", ERROR_ACCESS_DENIED);
    SetLastError(ERROR_ACCESS_DENIED);
    return reinterpret_cast<HINSTANCE>(INT_PTR(SE_ERR_ACCESSDENIED));
}
BOOL WINAPI RefuseShellExA(SHELLEXECUTEINFOA* info) {
    if (info) {
        info->hProcess = nullptr;
        info->hInstApp =
            reinterpret_cast<HINSTANCE>(INT_PTR(SE_ERR_ACCESSDENIED));
    }
    TdurObservationRecord("shell-execute-ex-refused", ERROR_ACCESS_DENIED);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
BOOL WINAPI RefuseShellExW(SHELLEXECUTEINFOW* info) {
    if (info) {
        info->hProcess = nullptr;
        info->hInstApp =
            reinterpret_cast<HINSTANCE>(INT_PTR(SE_ERR_ACCESSDENIED));
    }
    TdurObservationRecord("shell-execute-ex-refused", ERROR_ACCESS_DENIED);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL RefuseChild(PROCESS_INFORMATION* information) noexcept {
    if (information != nullptr) {
        *information = {};
    }
    TdurObservationRecord("child-process-refused", ERROR_ACCESS_DENIED);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
BOOL WINAPI RefuseProcessA(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES,
                           LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCSTR,
                           LPSTARTUPINFOA, LPPROCESS_INFORMATION information) {
    return RefuseChild(information);
}
BOOL WINAPI RefuseProcessW(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES,
                           LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR,
                           LPSTARTUPINFOW, LPPROCESS_INFORMATION information) {
    return RefuseChild(information);
}
BOOL WINAPI RefuseAsUserA(HANDLE, LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES,
                          LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCSTR,
                          LPSTARTUPINFOA, LPPROCESS_INFORMATION information) {
    return RefuseChild(information);
}
BOOL WINAPI RefuseAsUserW(HANDLE, LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES,
                          LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR,
                          LPSTARTUPINFOW, LPPROCESS_INFORMATION information) {
    return RefuseChild(information);
}
BOOL WINAPI RefuseWithLogon(LPCWSTR, LPCWSTR, LPCWSTR, DWORD, LPCWSTR, LPWSTR,
                            DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW,
                            LPPROCESS_INFORMATION information) {
    return RefuseChild(information);
}
BOOL WINAPI RefuseWithToken(HANDLE, DWORD, LPCWSTR, LPWSTR, DWORD, LPVOID,
                            LPCWSTR, LPSTARTUPINFOW,
                            LPPROCESS_INFORMATION information) {
    return RefuseChild(information);
}
UINT WINAPI RefuseWinExec(LPCSTR, UINT) {
    RefuseChild(nullptr);
    return ERROR_ACCESS_DENIED;
}

bool ReadRoot(const wchar_t* variable,
              std::array<wchar_t, Capacity>& output) noexcept {
    std::array<wchar_t, Capacity> value{};
    const DWORD size =
        GetEnvironmentVariableW(variable, value.data(), DWORD(value.size()));
    if (size == 0 || size >= value.size() ||
        !CanonicalPath(value.data(), output)) {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(output.data());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}
} // namespace

void TdurObservationRecord(const char* event, DWORD error, const wchar_t* path,
                           const char* reason, const void* caller) noexcept {
    const DWORD saved = GetLastError();
    const char* recordedEvent = event;
    char statistics[256]{};
    for (auto& counter : frequentEvents) {
        if (std::strcmp(event, counter.name) != 0) {
            continue;
        }
        const auto count =
            counter.total.fetch_add(1, std::memory_order_relaxed) + 1;
        if (error != ERROR_SUCCESS) {
            counter.nonzero.fetch_add(1, std::memory_order_relaxed);
        }
        if (path == nullptr || path[0] == L'\0') {
            counter.emptyPaths.fetch_add(1, std::memory_order_relaxed);
        }
        const auto tick = GetTickCount64();
        uint64_t initialTick = 0;
        counter.lastTick.compare_exchange_strong(initialTick, tick,
                                                 std::memory_order_relaxed);
        if (count <= counter.individualLimit) {
            std::snprintf(statistics, sizeof(statistics),
                          " sample=%llu count_total=%llu",
                          static_cast<unsigned long long>(count),
                          static_cast<unsigned long long>(count));
        } else {
            if (tick - counter.lastTick.load(std::memory_order_relaxed) <
                    5000 ||
                counter.summaryLock.test_and_set(std::memory_order_acquire)) {
                SetLastError(saved);
                return;
            }
            if (tick - counter.lastTick.load(std::memory_order_relaxed) <
                5000) {
                counter.summaryLock.clear(std::memory_order_release);
                SetLastError(saved);
                return;
            }
            counter.lastTick.store(tick, std::memory_order_relaxed);
            const auto total = counter.total.load(std::memory_order_relaxed);
            const auto previousCount =
                counter.reported.exchange(total, std::memory_order_relaxed);
            recordedEvent = "observation-summary";
            std::snprintf(
                statistics, sizeof(statistics),
                " source_event=%s count_total=%llu count_since_last=%llu "
                "nonzero_results=%llu empty_paths_total=%llu",
                event, static_cast<unsigned long long>(total),
                static_cast<unsigned long long>(total - previousCount),
                static_cast<unsigned long long>(
                    counter.nonzero.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(
                    counter.emptyPaths.load(std::memory_order_relaxed)));
            counter.summaryLock.clear(std::memory_order_release);
        }
        break;
    }
    char utf8[2048]{};
    if (path != nullptr) {
        WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, int(sizeof(utf8)),
                            nullptr, nullptr);
    }
    char callsite[80]{};
    if (caller && std::strcmp(recordedEvent, "observation-summary") != 0) {
        // Record only a main-image RVA, never an absolute address, external
        // module name, stack, or caller memory. The borrowed module handle is
        // compared only; it is neither dereferenced nor passed to FreeLibrary.
        HMODULE owner = nullptr;
        const auto main = GetModuleHandleW(nullptr);
        const char* kind = "unresolved";
        char relative[11] = "none";
        if (main &&
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(caller), &owner)) {
            if (owner != main) {
                kind = "other";
            } else {
                const auto address = reinterpret_cast<std::uintptr_t>(caller);
                const auto base = reinterpret_cast<std::uintptr_t>(main);
                if (address >= base && address - base <= UINT32_MAX) {
                    kind = "main";
                    std::snprintf(relative, sizeof(relative), "0x%08lx",
                                  static_cast<unsigned long>(address - base));
                }
            }
        }
        std::snprintf(callsite, sizeof(callsite),
                      " caller_image=%s caller_rva=%s", kind, relative);
    }
    char line[2784]{};
    const int size =
        std::snprintf(line, sizeof(line),
                      "project=TDU-Recompilation pid=%lu tid=%lu tick=%llu "
                      "event=%s error=%lu%s reason=%s%s path=%s\r\n",
                      static_cast<unsigned long>(GetCurrentProcessId()),
                      static_cast<unsigned long>(GetCurrentThreadId()),
                      static_cast<unsigned long long>(GetTickCount64()),
                      recordedEvent, static_cast<unsigned long>(error),
                      statistics, reason ? reason : "none", callsite, utf8);
    if (size > 0 && size_t(size) < sizeof(line) &&
        logFile != INVALID_HANDLE_VALUE) {
        AcquireSRWLockExclusive(&logLock);
        DWORD written = 0;
        WriteFile(logFile, line, DWORD(size), &written, nullptr);
        ReleaseSRWLockExclusive(&logLock);
    }
    SetLastError(saved);
}

bool TdurObservationFrametimesEnabled() noexcept { return frameTimesEnabled; }

bool TdurInstallObservationHooks() noexcept {
    InternalCall internal;
    std::array<wchar_t, 4> frameTimes{};
    const auto frameTimesLength =
        GetEnvironmentVariableW(L"TDUR_FRAMETIME_DIAGNOSTICS",
                                frameTimes.data(), DWORD(frameTimes.size()));
    frameTimesEnabled = frameTimesLength == 1 && frameTimes[0] == L'1';
    if (frameTimesLength && !frameTimesEnabled &&
        !(frameTimesLength == 1 && frameTimes[0] == L'0'))
        return false;
    if (!ReadRoot(L"TDUR_PRIVATE_DOCUMENTS", privateRoot) ||
        !ReadRoot(L"TDUR_SOURCE_DOCUMENTS", sourceRoot) ||
        _wcsicmp(privateRoot.data(), sourceRoot.data()) == 0 ||
        std::wcslen(privateRoot.data()) >= MAX_PATH) {
        return false;
    }
    SetLastError(ERROR_SUCCESS);
    const auto installationLength =
        GetEnvironmentVariableW(L"TDUR_SOURCE_INSTALLATION", nullptr, 0);
    if (installationLength > 0) {
        if (!ReadRoot(L"TDUR_SOURCE_INSTALLATION", sourceInstallation) ||
            Prefix(privateRoot.data(), sourceInstallation.data())) {
            return false;
        }
    } else if (GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
        return false;
    }
    (void)GameFolder(); // Read once here, never first inside a hook.
    BOOL substituted = FALSE;
    const bool utf8ACP = GetACP() == CP_UTF8;
    if (WideCharToMultiByte(CP_ACP, utf8ACP ? 0 : WC_NO_BEST_FIT_CHARS,
                            privateRoot.data(), -1, privateAnsi.data(),
                            MAX_PATH, nullptr,
                            utf8ACP ? nullptr : &substituted) == 0 ||
        substituted) {
        return false;
    }
    std::array<wchar_t, Capacity> logPath{};
    std::array<wchar_t, Capacity> logInput{};
    const DWORD size = GetEnvironmentVariableW(
        L"TDUR_OBSERVATION_LOG", logInput.data(), DWORD(logInput.size()));
    if (size == 0 || size >= logInput.size() ||
        !CanonicalPath(logInput.data(), logPath) ||
        !Prefix(logPath.data(), privateRoot.data())) {
        return false;
    }
    if (frameTimesEnabled) {
        std::array<wchar_t, 4> display{};
        if (GetEnvironmentVariableW(L"TDUR_D3D12_DISPLAY", display.data(),
                                    DWORD(display.size())) != 1 ||
            display[0] != L'1' || sourceInstallation[0] == L'\0')
            return false;
        // Reject both installation folders before opening a diagnostic file.
        // CanonicalPath rejects aliases through reparse points as for I/O.
        std::array<wchar_t, Capacity> executable{}, canonical{};
        const auto used = GetModuleFileNameW(nullptr, executable.data(),
                                             DWORD(executable.size()));
        if (!used || used >= executable.size() ||
            !CanonicalPath(executable.data(), canonical))
            return false;
        auto* separator = std::wcsrchr(canonical.data(), L'\\');
        if (!separator)
            return false;
        *separator = L'\0'; // Drive-root executable: Prefix also accepts C:.
        const bool sourceDriveRoot =
            std::wcslen(sourceInstallation.data()) == 3 &&
            CompareStringOrdinal(logPath.data(), 3, sourceInstallation.data(),
                                 3, TRUE) == CSTR_EQUAL;
        if (Prefix(logPath.data(), canonical.data()) || sourceDriveRoot ||
            Prefix(logPath.data(), sourceInstallation.data()))
            return false;
    }
    logFile = CreateFileW(logPath.data(), FILE_APPEND_DATA,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                          OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    for (size_t index = 0; index < nativeVolumes.size(); ++index) {
        const wchar_t drive[] = {wchar_t(L'A' + index), L':', L'\0'};
        QueryDosDeviceW(drive, nativeVolumes[index].data(), DWORD(Capacity));
    }
    const auto symbol =
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile");
    if (symbol == nullptr) {
        return false;
    }
    realNativeCreateFile = std::bit_cast<NativeCreateFile>(symbol);
    LONG result = DetourTransactionBegin();
    if (result == NO_ERROR) {
        result = DetourUpdateThread(GetCurrentThread());
    }
#ifndef TDUR_MUTANT_SKIP_FOLDER_HOOKS
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realFolderA, static_cast<decltype(realFolderA)>(ObserveFolderA));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realFolderW, static_cast<decltype(realFolderW)>(ObserveFolderW));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realKnownFolder,
            static_cast<decltype(realKnownFolder)>(ObserveKnownFolder));
    }
#endif
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realNativeCreateFile,
            static_cast<NativeCreateFile>(ObserveNativeCreateFile));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(&realShellA,
                              static_cast<decltype(realShellA)>(RefuseShellA));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(&realShellW,
                              static_cast<decltype(realShellW)>(RefuseShellW));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realShellExA, static_cast<decltype(realShellExA)>(RefuseShellExA));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realShellExW, static_cast<decltype(realShellExW)>(RefuseShellExW));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realProcessA, static_cast<decltype(realProcessA)>(RefuseProcessA));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realProcessW, static_cast<decltype(realProcessW)>(RefuseProcessW));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realAsUserA, static_cast<decltype(realAsUserA)>(RefuseAsUserA));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realAsUserW, static_cast<decltype(realAsUserW)>(RefuseAsUserW));
    }
    if (result == NO_ERROR) {
        result =
            DetourAttach(&realWithLogon,
                         static_cast<decltype(realWithLogon)>(RefuseWithLogon));
    }
    if (result == NO_ERROR) {
        result =
            DetourAttach(&realWithToken,
                         static_cast<decltype(realWithToken)>(RefuseWithToken));
    }
    if (result == NO_ERROR) {
        result = DetourAttach(
            &realWinExec, static_cast<decltype(realWinExec)>(RefuseWinExec));
    }
    if (result != NO_ERROR) {
        DetourTransactionAbort();
    } else {
        result = DetourTransactionCommit();
    }
    {
        // Without a manifest Windows redirects protected writes, unless the
        // game is elevated: one line tells which of the two a report is about.
        HANDLE token = nullptr;
        DWORD elevated = 0, redirected = 0, used = 0;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            GetTokenInformation(token, TokenElevation, &elevated,
                                sizeof(elevated), &used);
            GetTokenInformation(token, TokenVirtualizationEnabled, &redirected,
                                sizeof(redirected), &used);
            CloseHandle(token);
        }
        char text[64]{};
        std::snprintf(text, sizeof(text), "elevated=%lu redirected=%lu",
                      static_cast<unsigned long>(elevated),
                      static_cast<unsigned long>(redirected));
        TdurObservationRecord("process-write-rights", ERROR_SUCCESS, nullptr,
                              text);
    }
    TdurObservationRecord(result == NO_ERROR ? "hooks-installed-pre-entry"
                                             : "hooks-install-failed",
                          DWORD(result));
    return result == NO_ERROR && TdurInstallShellDeleteHooks();
}

// Decisions of the write guard lent to the Shell-free save folder
// deletion (new policy, see docs/evidence/shell_delete_without_shell.md).
namespace {
// The save root, refused when the source Documents or the source
// installation lies at or under it: the deletion engine runs inside the
// internal operation scope, which lifts the guard's refusals for those
// folders and their ancestors.
bool PrivateSaveRoot(std::array<wchar_t, Capacity>& root) noexcept {
    constexpr std::wstring_view leaf = L"\\Test Drive Unlimited\\savegame";
    const auto length = std::wcslen(privateRoot.data());
    if (length == 0 || length + leaf.size() >= root.size()) {
        return false;
    }
    std::wmemcpy(root.data(), privateRoot.data(), length);
    std::wmemcpy(root.data() + length, leaf.data(), leaf.size());
    root[length + leaf.size()] = L'\0';
    return !Prefix(sourceRoot.data(), root.data()) &&
           (sourceInstallation[0] == L'\0' ||
            !Prefix(sourceInstallation.data(), root.data()));
}
} // namespace

bool TdurPrivateSaveRoot(wchar_t* root, size_t capacity) noexcept {
    std::array<wchar_t, Capacity> value{};
    if (root == nullptr || capacity == 0) {
        return false;
    }
    root[0] = L'\0';
    if (!PrivateSaveRoot(value)) {
        return false;
    }
    const auto length = std::wcslen(value.data());
    if (length >= capacity) {
        return false;
    }
    std::wmemcpy(root, value.data(), length + 1);
    return true;
}

bool TdurPrivateSaveTarget(const wchar_t* path, wchar_t* canonical,
                           size_t capacity) noexcept {
    if (path == nullptr || canonical == nullptr || capacity == 0) {
        return false;
    }
    canonical[0] = L'\0';
    std::array<wchar_t, Capacity> root{};
    std::array<wchar_t, Capacity> resolved{};
    if (!PrivateSaveRoot(root) || !CanonicalPath(path, resolved)) {
        return false;
    }
    // Strictly under the root: Prefix also accepts the root itself, and
    // CanonicalPath leaves no trailing separator.
    const auto rootLength = std::wcslen(root.data());
    const auto length = std::wcslen(resolved.data());
    if (!Prefix(resolved.data(), root.data()) || length <= rootLength + 1 ||
        length >= capacity) {
        return false;
    }
    std::wmemcpy(canonical, resolved.data(), length + 1);
    return true;
}

bool TdurEnterInternalOperation() noexcept {
    const bool previous = internalOperation;
    internalOperation = true;
    return previous;
}

void TdurLeaveInternalOperation(bool previous) noexcept {
    internalOperation = previous;
}
