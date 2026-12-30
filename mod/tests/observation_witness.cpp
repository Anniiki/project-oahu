#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windows.h>
#include <winioctl.h>
#include <winternl.h>

#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <source_location>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<unsigned> failures = 0;
std::atomic<unsigned> privateWrites = 0;

// The witness has no console: the line of each failure goes to a file the
// fixture prints, so that a machine we cannot open tells what it refused.
void Fail(const std::source_location at = std::source_location::current()) {
    ++failures;
    std::array<wchar_t, MAX_PATH> path{};
    const DWORD error = GetLastError();
    const auto size = GetEnvironmentVariableW(L"TDUR_PRIVATE_DOCUMENTS",
                                              path.data(), MAX_PATH);
    if (size == 0 || size >= MAX_PATH ||
        wcscat_s(path.data(), path.size(), L"\\witness-failures.txt") != 0)
        return;
    const HANDLE file =
        CreateFileW(path.data(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    std::array<char, 64> line{};
    const int length =
        sprintf_s(line.data(), line.size(), "line %u win32=%lu\n",
                  static_cast<unsigned>(at.line()), error);
    DWORD written = 0;
    if (length > 0)
        WriteFile(file, line.data(), static_cast<DWORD>(length), &written,
                  nullptr);
    CloseHandle(file);
}

std::array<wchar_t, MAX_PATH> Environment(const wchar_t* name) {
    std::array<wchar_t, MAX_PATH> value{};
    const auto size = GetEnvironmentVariableW(name, value.data(), MAX_PATH);
    if (size == 0 || size >= MAX_PATH) {
        Fail();
        value[0] = L'\0';
    }
    return value;
}

bool IsPrivate(const wchar_t* path) {
    const auto expected = Environment(L"TDUR_PRIVATE_DOCUMENTS");
    return path && expected[0] && _wcsicmp(path, expected.data()) == 0;
}

void PrivateMarker(const wchar_t* folder, const wchar_t* name) {
    if (!IsPrivate(folder)) {
        Fail();
        return;
    }
    std::array<wchar_t, MAX_PATH> path{};
    const int size =
        swprintf_s(path.data(), path.size(), L"%s\\%s-%lu", folder, name,
                   static_cast<unsigned long>(GetCurrentThreadId()));
    if (size <= 0) {
        Fail();
        return;
    }
    const HANDLE file =
        CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        Fail();
        return;
    }
    constexpr char content[] =
        "TDU-Recompilation controlled observation fixture\n";
    DWORD written = 0;
    if (!WriteFile(file, content, DWORD(sizeof(content) - 1), &written,
                   nullptr) ||
        written != sizeof(content) - 1) {
        Fail();
    } else {
        ++privateWrites;
    }
    CloseHandle(file);
}

void QueryFolders(bool global) {
    std::array<char, MAX_PATH> ansi{};
    std::array<wchar_t, MAX_PATH> wide{};
    if (FAILED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL | CSIDL_FLAG_CREATE,
                                nullptr, SHGFP_TYPE_CURRENT, ansi.data())) ||
        MultiByteToWideChar(CP_ACP, 0, ansi.data(), -1, wide.data(),
                            MAX_PATH) == 0 ||
        !IsPrivate(wide.data())) {
        Fail();
    } else {
        PrivateMarker(wide.data(),
                      global ? L"global-import-a.txt" : L"main-import-a.txt");
    }
    using FolderA = decltype(&SHGetFolderPathA);
    const auto symbol =
        GetProcAddress(GetModuleHandleW(L"shell32.dll"), "SHGetFolderPathA");
    if (symbol == nullptr) {
        Fail();
        return;
    }
    const auto dynamic = std::bit_cast<FolderA>(symbol);
    if (FAILED(dynamic(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT,
                       ansi.data())) ||
        MultiByteToWideChar(CP_ACP, 0, ansi.data(), -1, wide.data(),
                            MAX_PATH) == 0 ||
        !IsPrivate(wide.data())) {
        Fail();
    } else {
        PrivateMarker(wide.data(),
                      global ? L"global-dynamic-a.txt" : L"main-dynamic-a.txt");
    }
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr,
                                SHGFP_TYPE_CURRENT, wide.data())) ||
        !IsPrivate(wide.data())) {
        Fail();
    } else {
        PrivateMarker(wide.data(),
                      global ? L"global-import-w.txt" : L"main-import-w.txt");
    }
    PWSTR known = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &known)) ||
        !IsPrivate(known)) {
        Fail();
    } else {
        PrivateMarker(known, global ? L"global-known.txt" : L"main-known.txt");
    }
    CoTaskMemFree(known);
}

struct BeforeExecutableEntryCompletes {
    BeforeExecutableEntryCompletes() { QueryFolders(true); }
} beforeMain;

void CheckInputFactory() {
    IDirectInput8W* input = nullptr;
    const HRESULT proxied = DirectInput8Create(
        GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
        reinterpret_cast<void**>(&input), nullptr);
    if (FAILED(proxied) || input == nullptr) {
        Fail();
    }
    if (input) {
        input->Release();
    }
    std::array<wchar_t, MAX_PATH> system{};
    const auto length = GetSystemDirectoryW(system.data(), MAX_PATH);
    constexpr wchar_t name[] = L"\\dinput8.dll";
    if (length == 0 || length + std::size(name) >= system.size()) {
        Fail();
        return;
    }
    std::memcpy(system.data() + length, name, sizeof(name));
    const auto realModule =
        LoadLibraryExW(system.data(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!realModule) {
        Fail();
        return;
    }
    const auto symbol = GetProcAddress(realModule, "DirectInput8Create");
    if (!symbol) {
        Fail();
        FreeLibrary(realModule);
        return;
    }
    const auto real = std::bit_cast<decltype(&DirectInput8Create)>(symbol);
    input = nullptr;
    const HRESULT direct =
        real(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
             reinterpret_cast<void**>(&input), nullptr);
    if (direct != proxied || input == nullptr) {
        Fail();
    }
    if (input) {
        input->Release();
    }
    void* invalidA = nullptr;
    void* invalidB = nullptr;
    const auto invalidProxy = DirectInput8Create(
        GetModuleHandleW(nullptr), 0, IID_IDirectInput8W, &invalidA, nullptr);
    const auto invalidReal = real(GetModuleHandleW(nullptr), 0,
                                  IID_IDirectInput8W, &invalidB, nullptr);
    if (invalidProxy != invalidReal || SUCCEEDED(invalidProxy) || invalidA ||
        invalidB) {
        Fail();
    }
    FreeLibrary(realModule);
}

void CheckSourceRefusal() {
    const auto source = Environment(L"TDUR_SOURCE_DOCUMENTS");
    std::array<wchar_t, MAX_PATH> path{};
    for (const auto* name : {L"save0.sav", L"forbidden-new.sav"}) {
        swprintf_s(path.data(), path.size(), L"%s\\%s", source.data(), name);
        const HANDLE file =
            CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            Fail();
            CloseHandle(file);
        } else if (GetLastError() != ERROR_ACCESS_DENIED &&
                   GetLastError() != ERROR_SHARING_VIOLATION) {
            Fail();
        }
    }
    for (const auto* pattern :
         {L"\\\\?\\%s\\forbidden-new.sav",
          L"%s\\..\\source-documents\\forbidden-new.sav"}) {
        swprintf_s(path.data(), path.size(), pattern, source.data());
        const HANDLE file =
            CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            Fail();
            CloseHandle(file);
        } else if (GetLastError() != ERROR_ACCESS_DENIED) {
            Fail();
        }
    }
    using NativeCreate = NTSTATUS(NTAPI*)(
        PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
        PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
    const auto address =
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile");
    const HANDLE directory = CreateFileW(
        source.data(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (!address || directory == INVALID_HANDLE_VALUE) {
        Fail();
        return;
    }
    const auto native = std::bit_cast<NativeCreate>(address);
    wchar_t leaf[] = L"forbidden-new.sav";
    UNICODE_STRING name{USHORT(sizeof(leaf) - sizeof(wchar_t)),
                        USHORT(sizeof(leaf)), leaf};
    OBJECT_ATTRIBUTES attributes{
        sizeof(OBJECT_ATTRIBUTES), directory, &name, 0x40, nullptr, nullptr};
    IO_STATUS_BLOCK status{};
    HANDLE file = nullptr;
    const auto result =
        native(&file, GENERIC_WRITE, &attributes, &status, nullptr,
               FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, 5, 0x40, nullptr, 0);
    if (result >= 0 || file != nullptr) {
        Fail();
        if (file) {
            CloseHandle(file);
        }
    } else if (result != static_cast<NTSTATUS>(0xC0000022UL)) {
        Fail();
    }
    CloseHandle(directory);
}

void CheckInstallationRefusal() {
    std::array<wchar_t, MAX_PATH> installation{};
    if (GetEnvironmentVariableW(L"TDUR_SOURCE_INSTALLATION",
                                installation.data(), MAX_PATH) == 0) {
        return;
    }
    std::array<wchar_t, MAX_PATH> path{};
    for (const auto* name :
         {L"fixture-resource.bin", L"forbidden-installation-new.bin"}) {
        swprintf_s(path.data(), path.size(), L"%s\\%s", installation.data(),
                   name);
        const HANDLE file =
            CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            Fail();
            CloseHandle(file);
        } else if (GetLastError() != ERROR_ACCESS_DENIED) {
            Fail();
        }
    }
}

void CheckFrequentFolderCalls() {
    std::array<char, MAX_PATH> path{};
    using NativeCreate = NTSTATUS(NTAPI*)(
        PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
        PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
    const auto symbol =
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile");
    if (!symbol) {
        Fail();
        return;
    }
    const auto native = std::bit_cast<NativeCreate>(symbol);
    wchar_t empty[] = L"";
    UNICODE_STRING name{0, sizeof(wchar_t), empty};
    OBJECT_ATTRIBUTES attributes{
        sizeof(OBJECT_ATTRIBUTES), nullptr, &name, 0, nullptr, nullptr};
    const auto emptyCall = [&] {
        IO_STATUS_BLOCK status{};
        HANDLE handle = nullptr;
        const auto result =
            native(&handle, GENERIC_WRITE, &attributes, &status, nullptr,
                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, 1, 0, nullptr, 0);
        if (result != static_cast<NTSTATUS>(0xC0000022UL) || handle) {
            Fail();
        }
    };
    for (unsigned i = 0; i < 100000; ++i) {
        if (FAILED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr,
                                    SHGFP_TYPE_CURRENT, path.data()))) {
            Fail();
        }
        emptyCall();
    }
    // Exercise the real five-second aggregation period, with no disk spam.
    Sleep(5100);
    if (FAILED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr,
                                SHGFP_TYPE_CURRENT, path.data()))) {
        Fail();
    }
    emptyCall();
    std::array<wchar_t, MAX_PATH> wide{};
    if (MultiByteToWideChar(CP_ACP, 0, path.data(), -1, wide.data(),
                            MAX_PATH) == 0 ||
        !IsPrivate(wide.data())) {
        Fail();
    }
}

void CheckMissingParentErrors() {
    const auto folder = Environment(L"TDUR_PRIVATE_DOCUMENTS");
    std::array<wchar_t, MAX_PATH> path{};
    const auto check = [&](const wchar_t* leaf, DWORD disposition,
                           DWORD expected) {
        if (swprintf_s(path.data(), path.size(), L"%s\\%s", folder.data(),
                       leaf) <= 0) {
            Fail();
            return;
        }
        const auto file =
            CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
        const auto error = GetLastError();
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
            Fail();
        } else if (error != expected) {
            std::cerr << "Missing-path error: expected=" << expected
                      << " actual=" << error << '\n';
            Fail();
        }
    };
    check(L"absent-leaf.dat", OPEN_EXISTING, ERROR_FILE_NOT_FOUND);
    check(L"future\\nested\\profile.dat", OPEN_EXISTING, ERROR_PATH_NOT_FOUND);
    check(L"future\\nested\\profile.dat", CREATE_NEW, ERROR_PATH_NOT_FOUND);
}

void CheckCurrentProcessFolderToken() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_IMPERSONATE,
                          &token)) {
        Fail();
        return;
    }
    std::array<char, MAX_PATH> ansi{};
    std::array<wchar_t, MAX_PATH> wide{};
    bool redirected = true;
    if (SHGetFolderPathA(nullptr, CSIDL_PERSONAL, token, SHGFP_TYPE_CURRENT,
                         ansi.data()) != S_OK ||
        !MultiByteToWideChar(CP_ACP, 0, ansi.data(), -1, wide.data(),
                             MAX_PATH) ||
        !IsPrivate(wide.data())) {
        Fail();
        redirected = false;
    }
    if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL, token, SHGFP_TYPE_CURRENT,
                         wide.data()) != S_OK ||
        !IsPrivate(wide.data())) {
        Fail();
        redirected = false;
    }
    PWSTR known = nullptr;
    if (SHGetKnownFolderPath(FOLDERID_Documents, 0, token, &known) != S_OK ||
        !IsPrivate(known)) {
        Fail();
        redirected = false;
    }
    CoTaskMemFree(known);
    CloseHandle(token);
    // D3: every refusal of the three Documents APIs is observable;
    // run_fixture.py requires one event per API and reason.
    for (const auto refused :
         {INVALID_HANDLE_VALUE, reinterpret_cast<HANDLE>(INT_PTR(1))}) {
        ansi.fill('x');
        if (SHGetFolderPathA(nullptr, CSIDL_PERSONAL, refused,
                             SHGFP_TYPE_CURRENT,
                             ansi.data()) != E_ACCESSDENIED ||
            ansi[0] != '\0')
            Fail();
        wide.fill(L'x');
        if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL, refused,
                             SHGFP_TYPE_CURRENT,
                             wide.data()) != E_ACCESSDENIED ||
            wide[0] != L'\0')
            Fail();
        PWSTR refusedKnown = nullptr;
        if (SHGetKnownFolderPath(FOLDERID_Documents, 0, refused,
                                 &refusedKnown) != E_ACCESSDENIED ||
            refusedKnown != nullptr)
            Fail();
        CoTaskMemFree(refusedKnown);
    }
    // Null outputs only once the hooks are known active: the real APIs need a
    // valid output.
    if (redirected) {
        if (SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr,
                             SHGFP_TYPE_CURRENT, nullptr) != E_POINTER)
            Fail();
        if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr,
                             SHGFP_TYPE_CURRENT, nullptr) != E_POINTER)
            Fail();
        if (SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, nullptr) !=
            E_POINTER)
            Fail();
    }
}

// --- NT name forms (D1) and trailing separators (D2) ----------------------
// Invented TDUR_WITNESS_* names only, inside this run's private documents.
using NativeCreateFn = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK,
                                        POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
                                        PLARGE_INTEGER, ULONG, ULONG, ULONG,
                                        ULONG, PVOID, ULONG);
constexpr ULONG DispositionOpen = 1;
constexpr ULONG DispositionCreate = 2;
constexpr ULONG DispositionOpenIf = 3;
constexpr ULONG OptionDirectory = 0x1;
constexpr ULONG OptionNonDirectory = 0x40;
constexpr ULONG OptionSynchronous = 0x20;
constexpr NTSTATUS AccessDenied = static_cast<NTSTATUS>(0xC0000022UL);
constexpr NTSTATUS PathSyntaxBad = static_cast<NTSTATUS>(0xC000003BUL);
constexpr NTSTATUS InvalidParameter = static_cast<NTSTATUS>(0xC000000DUL);

void Expect(bool ok, const char* label, unsigned long code = 0,
            const std::source_location at = std::source_location::current()) {
    if (!ok) {
        Fail(at);
        std::cerr << "Witness case failed: " << label << " code=0x" << std::hex
                  << code << std::dec << '\n';
    }
}

unsigned long Code(NTSTATUS status) {
    return static_cast<unsigned long>(status);
}

bool Exists(const wchar_t* path) {
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const wchar_t* path) {
    const DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::array<wchar_t, MAX_PATH> Join(const wchar_t* folder, const wchar_t* leaf) {
    std::array<wchar_t, MAX_PATH> path{};
    if (swprintf_s(path.data(), path.size(), L"%s\\%s", folder, leaf) <= 0) {
        Fail();
        path[0] = L'\0';
    }
    return path;
}

// NtCreateFile on one object name, optionally relative to a root handle.
NTSTATUS NativeOpen(const wchar_t* objectName, ACCESS_MASK access,
                    ULONG disposition, ULONG options, bool& opened,
                    HANDLE root = nullptr) {
    opened = false;
    const auto symbol =
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile");
    std::array<wchar_t, 1024> buffer{};
    if (symbol == nullptr ||
        wcscpy_s(buffer.data(), buffer.size(), objectName) != 0) {
        Fail();
        return AccessDenied;
    }
    const auto native = std::bit_cast<NativeCreateFn>(symbol);
    UNICODE_STRING name{
        static_cast<USHORT>(std::wcslen(buffer.data()) * sizeof(wchar_t)),
        static_cast<USHORT>(buffer.size() * sizeof(wchar_t)), buffer.data()};
    OBJECT_ATTRIBUTES attributes{
        sizeof(OBJECT_ATTRIBUTES), root, &name, 0x40, nullptr, nullptr};
    IO_STATUS_BLOCK status{};
    HANDLE handle = nullptr;
    const NTSTATUS result =
        native(&handle, access | SYNCHRONIZE, &attributes, &status, nullptr,
               FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
               disposition, options | OptionSynchronous, nullptr, 0);
    if (result >= 0 && handle != nullptr) {
        opened = true;
        CloseHandle(handle);
    }
    return result;
}

// D1: a DOS device or bare NT name never becomes a file of the current
// directory. Confinement refusals return access denied; the two NT syntax
// forms return the status the system returns (measured locally).
void CheckNtNameForms() {
    const auto folder = Environment(L"TDUR_PRIVATE_DOCUMENTS");
    const auto cwd = Join(folder.data(), L"TDUR_WITNESS_CWD");
    std::array<wchar_t, MAX_PATH> saved{};
    if (!GetCurrentDirectoryW(MAX_PATH, saved.data()) ||
        !CreateDirectoryW(cwd.data(), nullptr) ||
        !SetCurrentDirectoryW(cwd.data())) {
        Expect(false, "D1 private current directory", GetLastError());
        return;
    }
    const auto here = [&](const wchar_t* leaf) {
        return Exists(Join(cwd.data(), leaf).data());
    };
    bool opened = false;
    auto status = NativeOpen(L"\\??\\TDUR_WITNESS_ABSENT_DEVICE", GENERIC_WRITE,
                             DispositionOpenIf, OptionNonDirectory, opened);
    Expect(status == AccessDenied && !opened &&
               !here(L"TDUR_WITNESS_ABSENT_DEVICE"),
           "D1 invented absent device", Code(status));
    const HANDLE collision = CreateFileW(
        Join(cwd.data(), L"TDUR_WITNESS_COLLISION").data(), GENERIC_WRITE,
        FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    Expect(collision != INVALID_HANDLE_VALUE, "D1 collision fixture file",
           GetLastError());
    if (collision != INVALID_HANDLE_VALUE)
        CloseHandle(collision);
    status = NativeOpen(L"\\??\\TDUR_WITNESS_COLLISION", GENERIC_WRITE,
                        DispositionOpen, OptionNonDirectory, opened);
    Expect(status == AccessDenied && !opened,
           "D1 device name equal to a current-directory file", Code(status));
    for (const auto* device : {L"\\??\\Global\\TDUR_WITNESS_ABSENT_DEVICE",
                               L"\\??\\pipe\\TDUR_WITNESS_ABSENT_PIPE"}) {
        status = NativeOpen(device, GENERIC_WRITE, DispositionOpenIf,
                            OptionNonDirectory, opened);
        Expect(status == AccessDenied && !opened,
               "D1 Global or pipe device name", Code(status));
    }
    Expect(!here(L"Global") && !here(L"pipe"),
           "D1 no device namespace folder in the current directory");
    status = NativeOpen(L"TDUR_WITNESS_RELATIVE", GENERIC_WRITE,
                        DispositionOpenIf, OptionNonDirectory, opened);
    Expect(status == PathSyntaxBad && !opened &&
               !here(L"TDUR_WITNESS_RELATIVE"),
           "D1 bare name without root", Code(status));
    const std::array<wchar_t, 7> volume{L'\\',  L'?', L'?', L'\\',
                                        cwd[0], L':', L'\0'};
    status = NativeOpen(volume.data(), FILE_WRITE_ATTRIBUTES, DispositionOpen,
                        0, opened);
    Expect(status == AccessDenied && !opened, "D1 drive volume name",
           Code(status));
    const HANDLE root = CreateFileW(
        cwd.data(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    std::array<wchar_t, MAX_PATH + 8> rooted{};
    const bool rootedText =
        swprintf_s(rooted.data(), rooted.size(),
                   L"\\??\\%s\\TDUR_WITNESS_ROOTED", cwd.data()) > 0;
    Expect(root != INVALID_HANDLE_VALUE && rootedText, "D1 rooted fixture",
           GetLastError());
    if (root != INVALID_HANDLE_VALUE) {
        if (rootedText) {
            status = NativeOpen(rooted.data(), GENERIC_WRITE, DispositionOpenIf,
                                OptionNonDirectory, opened, root);
            Expect(status == InvalidParameter && !opened &&
                       !here(L"TDUR_WITNESS_ROOTED"),
                   "D1 absolute name with a root handle", Code(status));
        }
        CloseHandle(root);
    }
    std::array<wchar_t, MAX_PATH + 8> drive{};
    if (swprintf_s(drive.data(), drive.size(),
                   L"\\??\\%s\\TDUR_WITNESS_DRIVE_FILE", cwd.data()) > 0) {
        status = NativeOpen(drive.data(), GENERIC_WRITE, DispositionCreate,
                            OptionNonDirectory, opened);
        Expect(status >= 0 && opened && here(L"TDUR_WITNESS_DRIVE_FILE"),
               "D1 real drive path still opens", Code(status));
    } else {
        Expect(false, "D1 drive path text");
    }
    Expect(SetCurrentDirectoryW(saved.data()) != FALSE,
           "D1 restore current directory", GetLastError());
}

// Directory junction (mount point) to a private target, made by the witness
// itself; layout of REPARSE_DATA_BUFFER for a mount point.
struct MountPoint {
    DWORD tag;
    WORD dataLength;
    WORD reserved;
    WORD substituteOffset;
    WORD substituteLength;
    WORD printOffset;
    WORD printLength;
    wchar_t path[MAX_PATH + 16];
};

bool MakeJunction(const wchar_t* link, const wchar_t* target) {
    if (!CreateDirectoryW(link, nullptr))
        return false;
    const HANDLE directory = CreateFileW(
        link, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (directory == INVALID_HANDLE_VALUE)
        return false;
    MountPoint buffer{};
    const int length =
        swprintf_s(buffer.path, std::size(buffer.path), L"\\??\\%s", target);
    bool made = false;
    if (length > 0) {
        // Substitute name, NUL, empty print name, NUL.
        const auto bytes = static_cast<WORD>(length * sizeof(wchar_t));
        buffer.tag = IO_REPARSE_TAG_MOUNT_POINT;
        buffer.substituteLength = bytes;
        buffer.printOffset = static_cast<WORD>(bytes + sizeof(wchar_t));
        buffer.dataLength =
            static_cast<WORD>(4 * sizeof(WORD) + bytes + 2 * sizeof(wchar_t));
        DWORD returned = 0;
        made = DeviceIoControl(directory, FSCTL_SET_REPARSE_POINT, &buffer,
                               8u + buffer.dataLength, nullptr, 0, &returned,
                               nullptr) != FALSE;
    }
    CloseHandle(directory);
    return made;
}

// Windows redirects what an old program without a manifest writes in a
// protected folder. The witness is linked without the manifest section that
// turns this off, as the game is, then writes in Program Files: it must succeed
// as it does without the hooks, and the real folder must receive nothing.
void CheckVirtualizedWrite() {
    HANDLE token = nullptr;
    DWORD enabled = 0, elevated = 0, size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        Expect(false, "D4 process token", GetLastError());
        return;
    }
    GetTokenInformation(token, TokenElevation, &elevated, sizeof(elevated),
                        &size);
    GetTokenInformation(token, TokenVirtualizationEnabled, &enabled,
                        sizeof(enabled), &size);
    CloseHandle(token);
    // An elevated run, or a system without the redirection, proves nothing.
    std::cout << "D4 virtualized=" << enabled << " elevated=" << elevated
              << '\n';
    if (elevated || !enabled)
        return;
    PWSTR programs = nullptr, local = nullptr;
    const bool folders =
        SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFilesX86, 0, nullptr,
                                       &programs)) &&
        SUCCEEDED(
            SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local));
    Expect(folders, "D4 folders", GetLastError());
    if (folders) {
        const auto leaf =
            L"TDUR_WITNESS_" + std::to_wstring(GetCurrentProcessId());
        const auto path = Join(programs, leaf.c_str());
        const auto store =
            std::wstring(local) + L"\\VirtualStore" + (path.data() + 2);
        const HANDLE file =
            CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        const DWORD error =
            file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        Expect(file != INVALID_HANDLE_VALUE && Exists(store.c_str()),
               "D4 a redirected write succeeds as without us", error);
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
            Expect(DeleteFileW(store.c_str()) != FALSE && !Exists(path.data()),
                   "D4 nothing in the real folder", GetLastError());
        }
    }
    CoTaskMemFree(programs);
    CoTaskMemFree(local);
}

// The fixture gives this process alone two drive letters that stand for
// folders, as SUBST does: X: for the source, W: for the private documents. A
// source behind a letter stays protected.
void CheckDriveStandingForSource() {
    const auto source = Environment(L"TDUR_SOURCE_DOCUMENTS");
    const auto folder = Environment(L"TDUR_PRIVATE_DOCUMENTS");
    Expect(IsDirectory(L"X:\\") && IsDirectory(L"W:\\"),
           "D5 drives of this process", GetLastError());
    const auto write = [](const wchar_t* path, DWORD creation) {
        const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ,
                                        nullptr, creation, 0, nullptr);
        const DWORD error =
            file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        return error;
    };
    const DWORD refused = write(L"X:\\TDUR_WITNESS_BY_DRIVE", CREATE_NEW);
    Expect(refused == ERROR_ACCESS_DENIED &&
               !Exists(Join(source.data(), L"TDUR_WITNESS_BY_DRIVE").data()),
           "D5 a drive never opens the source", refused);
    const DWORD made = write(L"W:\\TDUR_WITNESS_BY_DRIVE", CREATE_NEW);
    Expect(made == ERROR_SUCCESS &&
               Exists(Join(folder.data(), L"TDUR_WITNESS_BY_DRIVE").data()),
           "D5 a drive that stands for another folder works", made);
    const DWORD again = write(L"W:\\TDUR_WITNESS_BY_DRIVE", OPEN_EXISTING);
    Expect(again == ERROR_SUCCESS, "D5 and the file opens again", again);
}

// D2: a trailing separator names the leaf itself; the system keeps the last
// word on file versus directory semantics. Source and reparse rules hold.
void CheckTrailingSeparators() {
    const auto folder = Environment(L"TDUR_PRIVATE_DOCUMENTS");
    const auto source = Environment(L"TDUR_SOURCE_DOCUMENTS");
    const auto win32 = Join(folder.data(), L"TDUR_WITNESS_DIR_WIN32\\");
    const BOOL madeWin32 = CreateDirectoryW(win32.data(), nullptr);
    const DWORD win32Error = madeWin32 ? ERROR_SUCCESS : GetLastError();
    const auto win32Leaf = Join(folder.data(), L"TDUR_WITNESS_DIR_WIN32");
    Expect(madeWin32 != FALSE && IsDirectory(win32Leaf.data()),
           "D2 Win32 directory with a trailing separator", win32Error);
    std::array<wchar_t, MAX_PATH + 8> nt{};
    bool opened = false;
    NTSTATUS status = AccessDenied;
    if (swprintf_s(nt.data(), nt.size(), L"\\??\\%s\\TDUR_WITNESS_DIR_NT\\",
                   folder.data()) > 0)
        status = NativeOpen(nt.data(), FILE_LIST_DIRECTORY, DispositionCreate,
                            OptionDirectory, opened);
    Expect(status >= 0 && opened &&
               IsDirectory(Join(folder.data(), L"TDUR_WITNESS_DIR_NT").data()),
           "D2 native directory request created as a directory", Code(status));
    const auto absent = Join(folder.data(), L"TDUR_WITNESS_ABSENT\\leaf\\");
    const BOOL madeAbsent = CreateDirectoryW(absent.data(), nullptr);
    const DWORD absentError = madeAbsent ? ERROR_SUCCESS : GetLastError();
    Expect(!madeAbsent && absentError == ERROR_PATH_NOT_FOUND &&
               !Exists(Join(folder.data(), L"TDUR_WITNESS_ABSENT").data()),
           "D2 missing intermediate parent keeps ERROR_PATH_NOT_FOUND",
           absentError);
    const HANDLE file = CreateFileW(
        Join(folder.data(), L"TDUR_WITNESS_FILE").data(), GENERIC_WRITE,
        FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    Expect(file != INVALID_HANDLE_VALUE, "D2 file fixture", GetLastError());
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    status = AccessDenied;
    if (swprintf_s(nt.data(), nt.size(), L"\\??\\%s\\TDUR_WITNESS_FILE\\",
                   folder.data()) > 0)
        status = NativeOpen(nt.data(), GENERIC_WRITE, DispositionOpen,
                            OptionNonDirectory, opened);
    // The refusal is Windows' own: its status changes from one version to the
    // next (Windows 11 says STATUS_NOT_A_DIRECTORY).
    Expect(status < 0 && !opened,
           "D2 file named with a trailing separator is not opened",
           Code(status));
    // The older name of \??, and a leaf that ends with a space: the file asked
    // for, not the one Win32 would have named.
    status = AccessDenied;
    if (swprintf_s(nt.data(), nt.size(),
                   L"\\DosDevices\\%s\\TDUR_WITNESS_OLDER ", folder.data()) > 0)
        status = NativeOpen(nt.data(), GENERIC_WRITE, DispositionCreate,
                            OptionNonDirectory, opened);
    const auto exact =
        L"\\\\?\\" + std::wstring(folder.data()) + L"\\TDUR_WITNESS_OLDER ";
    Expect(status >= 0 && opened && Exists(exact.c_str()) &&
               !Exists(Join(folder.data(), L"TDUR_WITNESS_OLDER").data()),
           "D2 older name of the DOS devices, final space kept", Code(status));
    DeleteFileW(exact.c_str());
    status = AccessDenied;
    if (swprintf_s(nt.data(), nt.size(),
                   L"\\DosDevices\\%s\\TDUR_WITNESS_OLDER_SOURCE",
                   source.data()) > 0)
        status = NativeOpen(nt.data(), GENERIC_WRITE, DispositionCreate,
                            OptionNonDirectory, opened);
    Expect(
        status == AccessDenied && !opened &&
            !Exists(Join(source.data(), L"TDUR_WITNESS_OLDER_SOURCE").data()),
        "D2 source root stays protected under the older name", Code(status));
    const auto guarded = Join(source.data(), L"TDUR_WITNESS_SOURCE_DIR\\");
    const BOOL madeSource = CreateDirectoryW(guarded.data(), nullptr);
    const DWORD sourceError = madeSource ? ERROR_SUCCESS : GetLastError();
    Expect(!madeSource && sourceError == ERROR_ACCESS_DENIED &&
               !Exists(Join(source.data(), L"TDUR_WITNESS_SOURCE_DIR").data()),
           "D2 source root stays protected with a trailing separator",
           sourceError);
    const auto target = Join(folder.data(), L"TDUR_WITNESS_TARGET");
    const auto link = Join(folder.data(), L"TDUR_WITNESS_JUNCTION");
    const bool junction = CreateDirectoryW(target.data(), nullptr) != FALSE &&
                          MakeJunction(link.data(), target.data());
    Expect(junction, "D2 junction fixture", GetLastError());
    if (junction) {
        const auto through = Join(link.data(), L"TDUR_WITNESS_THROUGH\\");
        const BOOL madeThrough = CreateDirectoryW(through.data(), nullptr);
        const DWORD throughError = madeThrough ? ERROR_SUCCESS : GetLastError();
        Expect(madeThrough &&
                   Exists(Join(target.data(), L"TDUR_WITNESS_THROUGH").data()),
               "D2 a moved folder is written where it leads", throughError);
        // As without us: the folder already exists, link or not.
        const BOOL again = CreateDirectoryW(link.data(), nullptr);
        const DWORD againError = again ? ERROR_SUCCESS : GetLastError();
        Expect(!again && againError == ERROR_ALREADY_EXISTS,
               "D2 an existing link is an existing folder", againError);
        const HANDLE itself = CreateFileW(
            link.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        const DWORD itselfError =
            itself == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        Expect(itself == INVALID_HANDLE_VALUE &&
                   itselfError == ERROR_ACCESS_DENIED,
               "D2 the link itself stays protected", itselfError);
        if (itself != INVALID_HANDLE_VALUE)
            CloseHandle(itself);
    }
    const auto back = Join(folder.data(), L"TDUR_WITNESS_TO_SOURCE");
    const bool toSource = MakeJunction(back.data(), source.data());
    Expect(toSource, "D2 junction to the source", GetLastError());
    if (toSource) {
        const auto leaf = Join(back.data(), L"TDUR_WITNESS_BY_LINK");
        const BOOL made = CreateDirectoryW(leaf.data(), nullptr);
        const DWORD error = made ? ERROR_SUCCESS : GetLastError();
        Expect(!made && error == ERROR_ACCESS_DENIED &&
                   !Exists(Join(source.data(), L"TDUR_WITNESS_BY_LINK").data()),
               "D2 a link never opens the source", error);
    }
    CheckVirtualizedWrite();
}

// --- Save-path write witness ----------------------------------
// Every write-intent open whose path has a "savegame" component gets its own
// save-write-observed or save-write-refused line; run_fixture.py reads them.
// Invented TDUR_WITNESS_* names only, inside this run's private documents.
constexpr NTSTATUS PathNotFound = static_cast<NTSTATUS>(0xC000003AUL);
constexpr NTSTATUS NameCollision = static_cast<NTSTATUS>(0xC0000035UL);

std::array<wchar_t, MAX_PATH + 8> NativeName(const wchar_t* folder,
                                             const wchar_t* leaf) {
    std::array<wchar_t, MAX_PATH + 8> name{};
    if (swprintf_s(name.data(), name.size(), L"\\??\\%s\\%s", folder, leaf) <=
        0) {
        Fail();
        name[0] = L'\0';
    }
    return name;
}

void CheckSaveWrites() {
    const auto folder = Environment(L"TDUR_PRIVATE_DOCUMENTS");
    const auto source = Environment(L"TDUR_SOURCE_DOCUMENTS");
    const auto base = Join(folder.data(), L"TDUR_WITNESS_SAVES");
    Expect(CreateDirectoryW(base.data(), nullptr) != FALSE,
           "C3 private base directory", GetLastError());
    const auto saves = Join(base.data(), L"savegame");
    // A save file whose savegame directory is missing.
    // The caller gets the native missing-path error and may create it.
    const HANDLE early = CreateFileW(
        Join(saves.data(), L"TDUR_WITNESS_PROFILE.dat").data(), GENERIC_WRITE,
        FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    const DWORD earlyError =
        early == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    Expect(early == INVALID_HANDLE_VALUE &&
               earlyError == ERROR_PATH_NOT_FOUND && !Exists(saves.data()),
           "C3 save file under a missing savegame directory", earlyError);
    if (early != INVALID_HANDLE_VALUE)
        CloseHandle(early);
    // The same request relative to a directory handle, the form of the game's
    // fallback, and as a bare name without root.
    bool opened = false;
    const HANDLE root = CreateFileW(
        base.data(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    Expect(root != INVALID_HANDLE_VALUE, "C3 root handle", GetLastError());
    if (root != INVALID_HANDLE_VALUE) {
        const auto status =
            NativeOpen(L"savegame\\TDUR_WITNESS_ROOTED.dat", GENERIC_WRITE,
                       DispositionCreate, OptionNonDirectory, opened, root);
        Expect(status == PathNotFound && !opened && !Exists(saves.data()),
               "C3 rooted save name under a missing directory", Code(status));
        CloseHandle(root);
    }
    auto status = NativeOpen(L"savegame\\TDUR_WITNESS_BARE.dat", GENERIC_WRITE,
                             DispositionCreate, OptionNonDirectory, opened);
    Expect(status == PathSyntaxBad && !opened, "C3 bare save name without root",
           Code(status));
    // Nine more refusals: thirteen in all, beyond the eight individual lines
    // of the generic refusal events.
    for (unsigned index = 0; index < 9; ++index) {
        std::array<wchar_t, 48> name{};
        swprintf_s(name.data(), name.size(),
                   L"savegame\\TDUR_WITNESS_BARE_%02u.dat", index);
        status = NativeOpen(name.data(), GENERIC_WRITE, DispositionCreate,
                            OptionNonDirectory, opened);
        Expect(status == PathSyntaxBad && !opened, "C3 repeated bare save name",
               Code(status));
    }
    // The directory itself, then the collision of a second creation.
    const auto savesName = NativeName(base.data(), L"savegame");
    status = NativeOpen(savesName.data(), FILE_LIST_DIRECTORY,
                        DispositionCreate, OptionDirectory, opened);
    Expect(status >= 0 && opened && IsDirectory(saves.data()),
           "C3 savegame directory created", Code(status));
    status = NativeOpen(savesName.data(), FILE_LIST_DIRECTORY,
                        DispositionCreate, OptionDirectory, opened);
    Expect(status == NameCollision && !opened,
           "C3 second savegame creation collides", Code(status));
    // Twelve entries: more than the eight individual lines of the generic
    // file-write-observed sample.
    for (unsigned index = 0; index < 12; ++index) {
        std::array<wchar_t, 40> leaf{};
        swprintf_s(leaf.data(), leaf.size(), L"TDUR_WITNESS_SAVE_%02u.sav",
                   index);
        status = NativeOpen(NativeName(saves.data(), leaf.data()).data(),
                            GENERIC_WRITE, DispositionCreate,
                            OptionNonDirectory, opened);
        Expect(status >= 0 && opened &&
                   Exists(Join(saves.data(), leaf.data()).data()),
               "C3 save entry created", Code(status));
    }
    // A transient entry: only its creation crosses NtCreateFile.
    const auto transient = Join(saves.data(), L"TDUR_WITNESS_TRANSIENT.tmp");
    status = NativeOpen(
        NativeName(saves.data(), L"TDUR_WITNESS_TRANSIENT.tmp").data(),
        GENERIC_WRITE, DispositionCreate, OptionNonDirectory, opened);
    Expect(status >= 0 && opened, "C3 transient entry created", Code(status));
    Expect(DeleteFileW(transient.data()) != FALSE && !Exists(transient.data()),
           "C3 transient entry deleted", GetLastError());
    // Names that only resemble the component get no save line.
    status = NativeOpen(NativeName(base.data(), L"savegame.bak").data(),
                        GENERIC_WRITE, DispositionCreate, OptionNonDirectory,
                        opened);
    Expect(status >= 0 && opened, "C3 lookalike file", Code(status));
    for (const auto* lookalike : {L"xsavegame", L"savegames"}) {
        status = NativeOpen(NativeName(base.data(), lookalike).data(),
                            FILE_LIST_DIRECTORY, DispositionCreate,
                            OptionDirectory, opened);
        Expect(status >= 0 && opened, "C3 lookalike directory", Code(status));
    }
    status = NativeOpen(
        NativeName(base.data(), L"savegames\\TDUR_WITNESS_INNER.dat").data(),
        GENERIC_WRITE, DispositionCreate, OptionNonDirectory, opened);
    Expect(status >= 0 && opened, "C3 file under a lookalike directory",
           Code(status));
    // The source saves stay refused, and the refusal names the save path.
    const auto guarded =
        Join(source.data(), L"savegame\\TDUR_WITNESS_SOURCE.dat");
    const HANDLE refused =
        CreateFileW(guarded.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const DWORD refusedError =
        refused == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    Expect(refused == INVALID_HANDLE_VALUE &&
               refusedError == ERROR_ACCESS_DENIED && !Exists(guarded.data()),
           "C3 source save stays refused", refusedError);
    if (refused != INVALID_HANDLE_VALUE)
        CloseHandle(refused);
}
} // namespace

int main() {
    const auto jobName = Environment(L"TDUR_OBSERVATION_JOB");
    const HANDLE job = OpenJobObjectW(JOB_OBJECT_QUERY, FALSE, jobName.data());
    BOOL inJob = FALSE;
    if (job == nullptr || !IsProcessInJob(GetCurrentProcess(), job, &inJob) ||
        !inJob) {
        Fail();
    }
    if (job != nullptr) {
        CloseHandle(job);
    }
    QueryFolders(false);
    CheckInputFactory();
    CheckSourceRefusal();
    CheckInstallationRefusal();
    CheckMissingParentErrors();
    CheckNtNameForms();
    CheckTrailingSeparators();
    CheckSaveWrites();
    CheckCurrentProcessFolderToken();
    CheckFrequentFolderCalls();
    const auto refused = ShellExecuteW(nullptr, L"open", L"cmd.exe", L"/c exit",
                                       nullptr, SW_HIDE);
    if (reinterpret_cast<INT_PTR>(refused) != SE_ERR_ACCESSDENIED ||
        GetLastError() != ERROR_ACCESS_DENIED) {
        Fail();
    }
    std::vector<std::thread> workers;
    for (unsigned index = 0; index < 4; ++index) {
        workers.emplace_back([] { QueryFolders(false); });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    std::array<wchar_t, MAX_PATH> executable{};
    if (GetModuleFileNameW(nullptr, executable.data(), MAX_PATH) == 0) {
        Fail();
    }
    std::array<wchar_t, MAX_PATH + 32> command{};
    swprintf_s(command.data(), command.size(), L"\"%s\" --child",
               executable.data());
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION child{};
    if (CreateProcessW(executable.data(), command.data(), nullptr, nullptr,
                       FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                       &child)) {
        Fail();
        TerminateProcess(child.hProcess, 1);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    } else if (GetLastError() != ERROR_ACCESS_DENIED || child.hProcess ||
               child.hThread) {
        Fail();
    }
    CheckDriveStandingForSource();
    std::cout << "{\"project\":\"TDU-Recompilation\",\"fixture\":\"pre-entry-"
                 "x86-observer\","
                 "\"game_executed\":false,\"private_writes\":"
              << privateWrites.load() << ",\"failures\":" << failures.load()
              << "}\n";
    return failures == 0 && privateWrites >= 24 ? 0 : 1;
}
