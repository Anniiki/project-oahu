#include "tdur/game/installation.hpp"
#include "tdur/launcher/disc_install.hpp"
#include "tdur/launcher/game_folder.hpp"
#include "tdur/launcher/platform.hpp"
#include "tdur/launcher/update_patch.hpp"

#include <windows.h>

#include <fdi.h>
#include <initguid.h>
#include <knownfolders.h>
#include <msi.h>
#include <msiquery.h>
#include <propidl.h>
#include <shlobj.h>

#include <virtdisk.h>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

namespace tdur::launcher::disc {
namespace {
namespace fs = std::filesystem;
constexpr std::wstring_view loose_root =
    L"program files\\Atari\\Test Drive Unlimited";
constexpr std::string_view cabinets[] = {"data.cab", "data1.cab", "data2.cab"};
constexpr std::string_view payload =
    "04e813ee4e2f1aea15b3e39110adf1ffbbed4fdb970b26c25f1dea3ced4944d2";

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() {
        if (value != INVALID_HANDLE_VALUE && value)
            CloseHandle(value);
    }
};

struct File {
    Path name;
    unsigned size;
    bool loose;
    std::string digest; // first half of the SHA-256; empty when not listed
};
using Files = std::map<std::string, File>;
struct Index {
    Files files;
    std::string program_sha256;
    std::map<std::string, std::string> keys;
    std::set<std::string> dirs;
    bool repair = false; // compare each file, complete with the update

    void add(const std::string& path, File file) {
        for (auto parent = file.name.parent_path(); !parent.empty();
             parent = parent.parent_path())
            dirs.insert(ascii_lower(narrow(parent.native())));
        if (!files.emplace(path, std::move(file)).second)
            throw std::runtime_error("disc table");
    }
};

std::string key(const Path& path) {
    return ascii_lower(narrow(Path(path).make_preferred().native()));
}

void require(bool valid) {
    if (!valid)
        throw std::runtime_error("disc table");
}

std::wstring field(MSIHANDLE record, UINT column) {
    wchar_t text[512]{};
    DWORD length = 512;
    require(MsiRecordGetStringW(record, column, text, &length) ==
            ERROR_SUCCESS);
    return {text, length};
}

void rows(MSIHANDLE database, const wchar_t* sql, unsigned limit, auto visit) {
    PMSIHANDLE view;
    require(MsiDatabaseOpenViewW(database, sql, &view) == ERROR_SUCCESS &&
            MsiViewExecute(view, 0) == ERROR_SUCCESS);
    for (unsigned i = 0;; ++i) {
        PMSIHANDLE record;
        const auto result = MsiViewFetch(view, &record);
        if (result == ERROR_NO_MORE_ITEMS)
            return;
        require(result == ERROR_SUCCESS && i < limit);
        visit(static_cast<MSIHANDLE>(record));
    }
}

std::wstring component(std::wstring text) {
    if (const auto sep = text.find(L'|'); sep != text.npos)
        text.erase(0, sep + 1);
    require(!text.empty() && text.size() <= 100 && text.back() != L'.' &&
            text.back() != L' ' &&
            text.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnop"
                                   L"qrstuvwxyz0123456789 ._-'()&") ==
                text.npos);
    return text;
}

std::string line(const std::string& path, unsigned size) {
    return path + ";" + std::to_string(size);
}

// Each file of a disc: its cabinet key, its place in the game, its size in the
// table, whether it lies outside the cabinets, its version.
struct Entry {
    std::string cabinet;
    Path name;
    unsigned size;
    bool loose;
    std::wstring version;
};
void read_table(MSIHANDLE db, unsigned limit, auto visit) {
    using Pair = std::pair<std::wstring, std::wstring>;
    std::map<std::wstring, Pair> dirs;
    std::map<std::wstring, std::wstring> components;
    rows(db,
         L"SELECT `Directory`, `Directory_Parent`, `DefaultDir` FROM "
         L"`Directory`",
         8192, [&](MSIHANDLE record) {
             dirs.emplace(field(record, 1),
                          Pair{field(record, 2), field(record, 3)});
         });
    rows(db, L"SELECT `Component`, `Directory_` FROM `Component`", 16384,
         [&](MSIHANDLE record) {
             components.emplace(field(record, 1), field(record, 2));
         });
    std::set<int> sequence;
    rows(db,
         L"SELECT `File`, `Component_`, `FileName`, `FileSize`, `Sequence`, "
         L"`Attributes`, `Version` FROM `File`",
         limit, [&](MSIHANDLE record) {
             const int position = MsiRecordGetInteger(record, 5);
             const int size = MsiRecordGetInteger(record, 4);
             require(position > 0 && sequence.insert(position).second &&
                     size > 0);
             Path path = component(field(record, 3));
             auto dir = components.at(field(record, 2));
             for (unsigned depth = 0;
                  dir != L"INSTALLDIR" && dir != L"TEST_DRIVE_UNLIMITED";
                  ++depth) {
                 require(depth < 20);
                 const auto& [parent, name] = dirs.at(dir);
                 const auto target = name.substr(0, name.find(L':'));
                 if (target != L".")
                     path = Path(component(target)) / path;
                 dir = parent;
             }
             const auto attr = MsiRecordGetInteger(record, 6);
             require((attr & 0x6000) == 0x2000 || (attr & 0x6000) == 0x4000);
             visit(Entry{ascii_lower(narrow(field(record, 1))), path,
                         static_cast<unsigned>(size), (attr & 0x2000) != 0,
                         field(record, 7)});
         });
}

void read_files(MSIHANDLE db, Catalog& catalog, Index& index) {
    read_table(db, count, [&](const Entry& entry) {
        const auto relative = key(entry.name);
        require(relative.size() <= 110);
        if (relative == "testdriveunlimited.exe" &&
            entry.version != L"1.1.66.1")
            catalog.edition = false;
        index.add(relative, {entry.name, entry.size, entry.loose, {}});
        if (!entry.loose)
            require(index.keys.emplace(entry.cabinet, relative).second);
        ++catalog.files;
        catalog.total += entry.size;
    });
    require(index.keys.size() == 6668);
    std::string list;
    for (const auto& [path, file] : index.files)
        list += line(path, file.size) + "\n";
    catalog.layout = to_hex(sha256_of(list));
}

// The 1.66 A list: path, size, digest, inside or outside the cabinets. Only
// facts about the files, none of their contents.
Index original_files() {
    Index index;
    index.repair = true;
    const auto resource =
        FindResourceW(nullptr, L"TDUR_ORIGINAL_FILES", RT_RCDATA);
    const auto loaded = resource ? LoadResource(nullptr, resource) : nullptr;
    const auto* data =
        loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    require(data != nullptr);
    std::string_view rest(data, SizeofResource(nullptr, resource));
    std::uint64_t total = 0;
    while (!rest.empty()) {
        const auto end = rest.find('\n');
        require(end != rest.npos);
        auto text = rest.substr(0, end);
        rest.remove_prefix(end + 1);
        if (text.ends_with('\r'))
            text.remove_suffix(1);
        const auto a = text.find(';'), b = text.find(';', a + 1),
                   c = text.find(';', b + 1);
        require(c != text.npos && c + 2 == text.size());
        const auto digest = text.substr(b + 1, c - b - 1);
        require(digest == "-" || digest.size() == 32);
        const Path name = widen(text.substr(0, a));
        const auto size = static_cast<unsigned>(
            std::stoul(std::string(text.substr(a + 1, b - a - 1))));
        total += size;
        index.add(key(name),
                  {name, size, text.back() == 'L', std::string(digest)});
    }
    require(index.files.size() == count && total == bytes);
    index.program_sha256 = game::audited_executable_sha256;
    return index;
}

bool plain_chain(Path path);

// Another original disc. Its cabinets give what 1.66 A kept unchanged.
Media read_older(const Path& root, MSIHANDLE db, Index& index) {
    index = original_files();
    for (const auto name : cabinets)
        if (!is_plain_file(root / widen(name)))
            return {Kind::modified, {Issue::missing, std::string(name)}, {}};
    read_table(db, 16384, [&](const Entry& entry) {
        if (entry.loose)
            return;
        const auto file = index.files.find(key(entry.name));
        // An empty path: a file this game does not use.
        require(index.keys
                    .emplace(entry.cabinet, file == index.files.end()
                                                ? std::string()
                                                : file->first)
                    .second);
    });
    Media media{Kind::repairable, {}, {}};
    for (const auto& language : languages)
        media.languages.push_back(language.id);
    return media;
}

// The untouched 1.66 A disc, checked as a whole.
Media read_exact(const Path& root, MSIHANDLE db, Catalog& c, Index& index) {
    for (const auto* name :
         {L"setup.exe", L"Data.cab", L"Data1.cab", L"Data2.cab"})
        if (!is_plain_file(root / name)) {
            c.missing = narrow(name);
            return classify(c);
        }
    read_files(db, c, index);
    if (!c.edition)
        return read_older(root, db, index);
    const Path base = root / loose_root;
    if (!plain_chain(base))
        return {Kind::modified, {Issue::missing, narrow(loose_root)}, {}};
    // Edition gate before even inspecting the destination. Hash the
    // standalone file as a byte stream, never load or parse it.
    const auto program = base / kGameProgramName;
    if (!is_plain_file(program))
        return {Kind::modified, {Issue::missing, narrow(kGameProgramName)}, {}};
    c.program_size = fs::file_size(program);
    if (c.program_size != game::audited_executable_size)
        return classify(c);
    FileDigest digest{};
    std::string error;
    if (!hash_file(program, digest, error))
        return {Kind::unreadable, {Issue::program_read, error}, {}};
    c.program_size = digest.size;
    index.program_sha256 = c.program_sha256 = to_hex(digest.sha256);
    const auto checked = classify(c);
    if (checked.kind != Kind::recognized)
        return checked;
    for (const auto& [path, file] : index.files) {
        if (!file.loose)
            continue;
        const auto from = base / file.name;
        if (!plain_chain(from.parent_path()) || !is_plain_file(from))
            return {Kind::modified, {Issue::missing, path}, {}};
        const auto actual = fs::file_size(from);
        if (actual != file.size)
            return {Kind::modified, {Issue::layout, path}, {}};
    }
    for (const auto& language : languages) {
        const auto transform = std::to_wstring(language.id) + L".mst";
        if (is_plain_file(root / transform) &&
            index.files.contains("euro\\bnk\\database\\db_" +
                                 std::string(language.code) + ".bnk"))
            c.available.push_back(language.id);
    }
    return classify(c);
}

Media read_media(const Path& root, Index& index) {
    Catalog c;
    const auto msi = root / L"Test Drive Unlimited.msi";
    if (!is_plain_file(msi)) {
        c.missing = "Test Drive Unlimited.msi";
        return classify(c);
    }
    try {
        PMSIHANDLE db;
        require(MsiOpenDatabaseW(msi.c_str(), MSIDBOPEN_READONLY, &db) ==
                ERROR_SUCCESS);
        std::map<std::wstring, std::wstring> properties;
        rows(db,
             L"SELECT `Property`, `Value` FROM `Property` WHERE `Property` = "
             L"'ProductName' OR `Property` = 'ProductCode'",
             2, [&](MSIHANDLE row) {
                 properties.emplace(field(row, 1), field(row, 2));
             });
        c.title = properties[L"ProductName"] == L"Test Drive Unlimited";
        c.edition = properties[L"ProductCode"] ==
                    L"{C37A0BC1-52EE-4F97-8223-5CA9FC0357B0}";
        if (c.title && c.edition) {
            PMSIHANDLE summary;
            require(MsiGetSummaryInformationW(db, nullptr, 0, &summary) ==
                    ERROR_SUCCESS);
            UINT type{};
            wchar_t package[128]{};
            DWORD length = 128;
            require(MsiSummaryInfoGetPropertyW(summary, PIDSI_REVNUMBER, &type,
                                               nullptr, nullptr, package,
                                               &length) == ERROR_SUCCESS);
            c.edition =
                _wcsicmp(package, L"{DBACC36C-703A-4A2A-A0EC-6374F9173390}") ==
                0;
        }
        if (!c.title)
            return classify(c);
        if (!c.edition)
            return read_older(root, db, index);
        auto media = Media{Kind::modified, {Issue::layout}, {}};
        try {
            media = read_exact(root, db, c, index);
        } catch (const std::exception&) {
            // Not the table of the 1.66 A disc: sorted file by file below.
        }
        return media.kind == Kind::modified ? read_older(root, db, index)
                                            : media;
    } catch (const std::exception&) {
        return {
            Kind::modified, {Issue::layout, "Test Drive Unlimited.msi"}, {}};
    }
}

bool plain_chain(Path path) {
    auto current = path.root_path();
    if (!path.is_absolute() || !is_plain_directory(current))
        return false;
    for (const auto& part : path.relative_path()) {
        current /= part;
        if (part == L".." || !is_plain_directory(current))
            return false;
    }
    return true;
}

Path mount(const Path& source, Handle& disk, DWORD& error,
           const std::atomic<bool>& cancel) {
    error = ERROR_BAD_PATHNAME;
    if (!source.is_absolute() || source.root_name().native().size() != 2 ||
        source.native()[1] != L':')
        return {};
    if (source == source.root_path())
        return GetDriveTypeW(source.c_str()) == DRIVE_CDROM ? source : Path{};
    if (!is_game_folder_path(source) || source != source.lexically_normal() ||
        key(source.extension()) != ".iso" ||
        !plain_chain(source.parent_path()) || !is_plain_file(source))
        return {};
    VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_ISO,
                              VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
    OPEN_VIRTUAL_DISK_PARAMETERS open{};
    open.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    open.Version1.RWDepth = 1;
    HANDLE handle = nullptr;
    error = OpenVirtualDisk(
        &type, source.c_str(),
        // Windows also needs the DETACH access bit to open an already
        // permanently attached image. We never call DetachVirtualDisk.
        VIRTUAL_DISK_ACCESS_READ, OPEN_VIRTUAL_DISK_FLAG_NONE, &open, &handle);
    if (error)
        return {};
    disk.value = handle;
    wchar_t physical[512]{};
    DWORD length = sizeof physical;
    error = GetVirtualDiskPhysicalPath(handle, &length, physical);
    if (error) {
        // No permanent lifetime and no explicit detach. Even a forced exit
        // closes our non-inheritable handle. Existing mounts stay with their
        // owner.
        ATTACH_VIRTUAL_DISK_PARAMETERS attach{};
        attach.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
        error = AttachVirtualDisk(handle, nullptr,
                                  ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0,
                                  &attach, nullptr);
        if (error)
            return {};
        length = sizeof physical;
        error = GetVirtualDiskPhysicalPath(handle, &length, physical);
        if (error)
            return {};
    }
    const auto name = Path(physical).filename().wstring();
    for (unsigned attempt = 0; attempt < 30 && !cancel; ++attempt) {
        for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
            wchar_t drive[] = {letter, L':', 0};
            wchar_t target[1024]{};
            if (QueryDosDeviceW(drive, target, 1024) &&
                _wcsicmp(Path(target).filename().c_str(), name.c_str()) == 0) {
                const Path root = std::wstring(drive) + L"\\";
                if (GetDriveTypeW(root.c_str()) == DRIVE_CDROM)
                    return root;
            }
        }
        Sleep(100);
    }
    error = ERROR_NOT_READY;
    return {};
}

bool system_path(const Path& path) {
    for (const auto* id :
         {&FOLDERID_Windows, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86,
          &FOLDERID_ProgramData, &FOLDERID_Public}) {
        PWSTR value = nullptr;
        if (FAILED(SHGetKnownFolderPath(*id, KF_FLAG_DONT_VERIFY, nullptr,
                                        &value)))
            return true;
        const Path known(value);
        CoTaskMemFree(value);
        if (folders_overlap(path, known))
            return true;
    }
    for (const auto& part : path) {
        const auto text = key(part);
        if (text == "windows" || text == "program files" ||
            text == "program files (x86)" || text == "programdata" ||
            text == "system volume information" || text == "$recycle.bin" ||
            text == "windowsapps" || text == "recovery")
            return true;
    }
    return false;
}

bool inventory(const Index& index, const Path& tree,
               std::set<std::string>& found, std::uint64_t& total) {
    std::vector<TreeEntry> entries;
    std::string error;
    if (!plain_chain(tree) || !list_tree(tree, entries, error))
        return false;
    for (const auto& entry : entries) {
        if (entry.reparse_point)
            return false;
        const Path relative = widen(entry.path);
        const auto path = key(relative);
        if (entry.directory) {
            if (!index.dirs.contains(path))
                return false;
            continue;
        }
        const auto file = index.files.find(path);
        if (file == index.files.end() ||
            fs::file_size(tree / relative) != file->second.size ||
            fs::hard_link_count(tree / relative) != 1 ||
            !found.insert(path).second)
            return false;
        total += file->second.size;
    }
    return true;
}

// Write only new files. On cancellation dispose of just the open file by
// its exclusive handle. Completed files stay for the verified resume.
struct Output {
    Handle handle;
    unsigned left = 0;
    bool complete = false;
    std::string digest; // expected, when the file is listed
    std::optional<Sha256Hasher> hash;
    ~Output() {
        if (!complete && handle.value != INVALID_HANDLE_VALUE) {
            FILE_DISPOSITION_INFO discard{TRUE};
            SetFileInformationByHandle(handle.value, FileDispositionInfo,
                                       &discard, sizeof discard);
        }
    }
    bool begin(const Path& path, unsigned size) {
        if (!plain_chain(path.parent_path()))
            return false;
        left = size;
        if (digest.size() == 32)
            hash.emplace();
        handle.value =
            CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        return handle.value != INVALID_HANDLE_VALUE;
    }
    bool put(const void* data, unsigned amount) {
        DWORD done{};
        if (amount > left ||
            !WriteFile(handle.value, data, amount, &done, nullptr) ||
            done != amount)
            return false;
        if (hash)
            hash->update({static_cast<const std::uint8_t*>(data), amount});
        left -= amount;
        return true;
    }
    bool finish() {
        // No flush for each of the 6,697 files: a hard drive spends most of
        // the installation on it, and verify() hashes them all afterwards.
        complete = left == 0 &&
                   (!hash || to_hex(hash->finish()).substr(0, 32) == digest);
        return complete;
    }
};

struct Unpack {
    const Index& index;
    Path source, tree;
    const std::atomic<bool>& cancel;
    const Report& report;
    std::set<std::string>& found;
    std::uint64_t done;
    std::unique_ptr<Output> out;
    std::string current;
    Result failure{Issue::cabinet};
    unsigned transitions = 0;

    bool start(const std::string& path, const File& file) {
        current = path;
        out = std::make_unique<Output>();
        out->digest = file.digest;
        if (!out->begin(tree / file.name, file.size)) {
            failure = {Issue::write, path};
            return false;
        }
        return true;
    }
    bool finish() {
        const bool whole = out && !out->left;
        if (!out || !out->finish()) {
            // Written in full, and still not the 1.66 A file: this copy has
            // another version of it. Dropped, then listed as missing.
            if (whole && out->hash) {
                out.reset();
                return true;
            }
            failure = {Issue::write, current};
            return false;
        }
        out.reset();
        found.insert(current);
        done += index.files.at(current).size;
        report({Step::extracting, static_cast<unsigned>(done * 100 / bytes)});
        return true;
    }
    bool loose(const std::string& path, const File& file) {
        const auto from = source / loose_root / file.name;
        if (!plain_chain(from.parent_path()) || !is_plain_file(from))
            return false;
        // Opaque copy of the loose media files. No loading or inspection.
        if (!CopyFileW(from.c_str(), (tree / file.name).c_str(), TRUE))
            return false;
        found.insert(path);
        done += file.size;
        return true;
    }
    // A listed file of the player's copy, kept only when it is the 1.66 A one.
    bool compared(const std::string& path, const File& file, const Path& from) {
        if (!plain_chain(from.parent_path()) || !is_plain_file(from))
            return true;
        Handle in;
        in.value =
            CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        LARGE_INTEGER size{};
        if (in.value == INVALID_HANDLE_VALUE ||
            !GetFileSizeEx(in.value, &size) ||
            size.QuadPart != static_cast<LONGLONG>(file.size))
            return true;
        if (!start(path, file))
            return false;
        buffer.resize(1u << 20);
        while (out->left) {
            DWORD read{};
            if (cancel)
                return false;
            if (!ReadFile(in.value, buffer.data(),
                          static_cast<DWORD>(buffer.size()), &read, nullptr) ||
                !read) {
                out.reset();
                return true;
            }
            if (!out->put(buffer.data(), read)) {
                failure = {Issue::write, path};
                return false;
            }
        }
        return finish();
    }
    bool updated(const std::string& path, const File& file,
                 const UpdatePatch& patch) {
        if (!patch.unpack(path, file.size, buffer)) {
            failure = {Issue::patch_file, path};
            return false;
        }
        if (!start(path, file))
            return false;
        if (!out->put(buffer.data(), static_cast<unsigned>(buffer.size()))) {
            failure = {Issue::write, path};
            return false;
        }
        return finish();
    }
    std::vector<std::uint8_t> buffer;
};
thread_local Unpack* active = nullptr;
constexpr INT_PTR writing = 1;
void* DIAMONDAPI allocate(ULONG size) { return std::malloc(size); }
void DIAMONDAPI release(void* ptr) { std::free(ptr); }
INT_PTR DIAMONDAPI open_cab(char* name, int, int) {
    try {
        const auto file = ascii_lower(name);
        if (std::ranges::find(cabinets, file) == std::end(cabinets))
            return -1;
        const auto path = active->source / widen(file);
        if (!is_plain_file(path))
            return -1;
        return reinterpret_cast<INT_PTR>(
            CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    } catch (...) {
        return -1;
    }
}
UINT DIAMONDAPI read_cab(INT_PTR h, void* data, UINT size) {
    DWORD got{};
    if (active->cancel ||
        !ReadFile(reinterpret_cast<HANDLE>(h), data, size, &got, nullptr))
        return UINT_MAX;
    return got;
}
long DIAMONDAPI seek_cab(INT_PTR h, long offset, int origin) {
    LARGE_INTEGER pos{}, result{};
    pos.QuadPart = offset;
    if (!SetFilePointerEx(reinterpret_cast<HANDLE>(h), pos, &result,
                          static_cast<DWORD>(origin)) ||
        result.QuadPart > LONG_MAX)
        return -1;
    return static_cast<long>(result.QuadPart);
}
int DIAMONDAPI close_cab(INT_PTR h) {
    if (h == writing)
        active->out.reset();
    else
        CloseHandle(reinterpret_cast<HANDLE>(h));
    return 0;
}
UINT DIAMONDAPI write_cab(INT_PTR h, void* data, UINT size) {
    try {
        if (h == writing && !active->cancel && active->out &&
            active->out->put(data, size))
            return size;
    } catch (...) {
    }
    return UINT_MAX;
}
INT_PTR DIAMONDAPI notify(FDINOTIFICATIONTYPE type, PFDINOTIFICATION note) {
    try {
        auto& job = *active;
        if (job.cancel)
            return -1;
        if (type == fdintNEXT_CABINET) {
            const auto next = ascii_lower(note->psz1);
            return note->fdie == FDIERROR_NONE && ++job.transitions <= 6 &&
                           std::ranges::find(cabinets, next) !=
                               std::end(cabinets)
                       ? 0
                       : -1;
        }
        if (type == fdintCLOSE_FILE_INFO)
            return note->hf == writing && job.finish() ? 1 : -1;
        if (type != fdintCOPY_FILE)
            return 0;
        const auto& path = job.index.keys.at(ascii_lower(note->psz1));
        if (job.index.repair &&
            (path.empty() || job.found.contains(path) || note->cb < 0 ||
             static_cast<unsigned>(note->cb) != job.index.files.at(path).size))
            return 0;
        const auto& file = job.index.files.at(path);
        if (note->cb < 0 || static_cast<unsigned>(note->cb) != file.size ||
            job.out)
            return -1;
        if (job.found.contains(path))
            return 0;
        return job.start(path, file) ? writing : -1;
    } catch (...) {
        return -1;
    }
}

bool expand(Unpack& job) {
    if (active)
        return false;
    ERF errors{};
    const auto context =
        FDICreate(allocate, release, open_cab, read_cab, write_cab, close_cab,
                  seek_cab, cpuUNKNOWN, &errors);
    if (!context)
        return false;
    active = &job;
    bool ok = true;
    for (const auto name : cabinets) {
        job.failure = {Issue::cabinet, std::string(name)};
        char cabinet[32]{}, directory[1]{};
        std::copy(name.begin(), name.end(), cabinet);
        if (job.cancel || !FDICopy(context, cabinet, directory, 0, notify,
                                   nullptr, nullptr)) {
            ok = false;
            break;
        }
    }
    FDIDestroy(context);
    active = nullptr;
    return ok;
}

// Excluded from the aggregate. The program has its own before/after
// digest. Activation support stays opaque.
bool opaque(std::string_view path) {
    return path == "testdriveunlimited.exe" || path == "paul.dll" ||
           path == "dfe" || path == "logo-paul.bmp" || path == "logo_paul.bmp";
}

bool single_child(const Path& parent, std::wstring_view child) {
    const fs::directory_iterator end;
    fs::directory_iterator it(parent);
    return it != end && it->path().filename() == child && ++it == end;
}

// Files the game plays without: a manual, a link, a picture that the first
// European disc did not install.
bool spare(std::string_view path) {
    return path.starts_with("extras\\") || path.ends_with(".url") ||
           path == "logo-paul.bmp";
}

constexpr std::string_view stamp = "Oahu disc EU 1.66 A v1\n";
bool owned_stage(const Path& stage) {
    std::string error, text;
    bool shared = true;
    const auto receipt = stage / L"install.txt";
    if (!plain_chain(stage) || !others_may_write(stage, shared, error) ||
        shared || !is_plain_file(receipt) ||
        fs::hard_link_count(receipt) != 1 ||
        !read_small_file(receipt, 128, text, error) || text != stamp)
        return false;
    for (const auto& item : fs::directory_iterator(stage)) {
        const auto name = item.path().filename();
        if (name != L"install.txt" && name != L"files")
            return false;
    }
    return true;
}

class WindowsPort final : public Port {
    Handle disk_;
    Path root_;
    Index index_;
    std::set<std::string> found_;
    std::uint64_t total_ = 0;
    Handle pin_;
    Path destination_;
    bool checked_ = false;
    UpdatePatch patch_;
    bool folder_ = false; // the source is a game folder, not a disc

    Path place(const File& file) const {
        return folder_ ? root_ / file.name : root_ / loose_root / file.name;
    }
    // The whole file is the 1.66 A one; the program is a byte stream here.
    bool original_program(const Path& program) const {
        FileDigest digest{};
        std::string error;
        return is_plain_file(program) &&
               fs::file_size(program) == game::audited_executable_size &&
               hash_file(program, digest, error) &&
               to_hex(digest.sha256) == game::audited_executable_sha256;
    }
    Media read_folder(const Path& path) {
        folder_ = true;
        root_ = path;
        if (!is_game_folder_path(path) || path != path.lexically_normal() ||
            !plain_chain(path / L"Euro" / L"Bnk"))
            return {Kind::not_game, {Issue::media, "Euro\\Bnk"}, {}};
        try {
            index_ = original_files();
        } catch (const std::exception&) {
            return {Kind::other_version, {Issue::version}, {}};
        }
        Media media{Kind::repairable, {}, {}};
        for (const auto& language : languages)
            media.languages.push_back(language.id);
        return media;
    }

  public:
    Media inspect(const Request& r, const std::atomic<bool>& cancel) override {
        const auto& source = r.source;
        if (!r.patch.empty() && !patch_.open(r.patch))
            return {Kind::unreadable, {Issue::patch_file}, {}};
        auto media = source != source.root_path() && is_plain_directory(source)
                         ? read_folder(source)
                         : read_disc(source, cancel);
        // Only the 1.66 A program starts the game: this copy's, or the
        // update's.
        if (media.kind == Kind::repairable && !patch_.ready() &&
            !original_program(place({Path(kGameProgramName), 0, true, {}})))
            media.result = {Issue::patch};
        return media;
    }

    Media read_disc(const Path& source, const std::atomic<bool>& cancel) {
        DWORD error{};
        root_ = mount(source, disk_, error, cancel);
        if (root_.empty() || cancel)
            return {
                Kind::unreadable, {Issue::mount, std::to_string(error)}, {}};
        return read_media(root_, index_);
    }

    Destination destination(const Request& r) override {
        Destination d;
        const auto& path = r.destination;
        if (!is_game_folder_path(path) || path.native().size() > 125 ||
            path.filename().empty() || path != path.lexically_normal() ||
            !plain_chain(path.parent_path()))
            return d;
        if (r.create_destination && !r.resume && !path_exists(path)) {
            std::string error;
            if (path.filename() != L"TDU Oahu" ||
                key(path) != key(long_form(path)) || system_path(path) ||
                folders_overlap(path, r.source) ||
                folders_overlap(path, long_form(r.launcher)) ||
                (!r.known_game.empty() &&
                 folders_overlap(path, long_form(r.known_game))))
                return d;
            for (auto parent = path.parent_path(); parent != parent.root_path();
                 parent = parent.parent_path())
                if (path_exists(parent / kGameProgramName) ||
                    path_exists(parent / L"Euro" / L"Bnk"))
                    return d;
            if (!create_private_directory(path, error))
                return d;
        }
        if (!plain_chain(path))
            return d;
        pin_.value = CreateFileW(
            path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (pin_.value == INVALID_HANDLE_VALUE)
            return d;
        wchar_t final[512]{};
        const auto length = GetFinalPathNameByHandleW(
            pin_.value, final, 512, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!length || length >= 512 ||
            !std::wstring_view(final).starts_with(L"\\\\?\\"))
            return d;
        destination_ = Path(final + 4);
        if (key(destination_) != key(path) || !plain_chain(destination_))
            return d;
        d.plain = true;
        d.system = system_path(destination_);
        d.overlap = folders_overlap(destination_, long_form(r.launcher)) ||
                    (!r.known_game.empty() &&
                     folders_overlap(destination_, long_form(r.known_game))) ||
                    folders_overlap(destination_, r.source);
        if (d.system || d.overlap)
            return d;
        d.overlap = below_game_folder(path);
        if (d.overlap)
            return d;
        ULARGE_INTEGER available{};
        if (GetDiskFreeSpaceExW(path.c_str(), &available, nullptr, nullptr))
            d.available = available.QuadPart;
        const auto volume =
            path_exists(r.launcher) ? r.launcher : r.launcher.parent_path();
        if (!volume.empty() &&
            GetDiskFreeSpaceExW(volume.c_str(), &available, nullptr, nullptr))
            d.launcher_free = available.QuadPart;
        d.same_volume = key(r.launcher.root_name()) == key(path.root_name());
        d.empty = fs::is_empty(path);
        if (r.resume && !d.empty && single_child(path, staging)) {
            const auto stage = path / staging;
            const auto tree = stage / L"files";
            if (owned_stage(stage) && inventory(index_, tree, found_, total_)) {
                for (const auto& name : found_)
                    if (opaque(name) && index_.files.at(name).loose)
                        return d;
                d.resumable = true;
                d.reusable = total_;
            }
        }
        return d;
    }

    Result extract(const Request& r, const std::atomic<bool>& cancel,
                   const Report& report) override {
        std::string error;
        const auto stage = destination_ / staging;
        const auto tree = stage / L"files";
        if (!r.resume &&
            (!fs::is_empty(destination_) ||
             !create_private_directory(stage, error) ||
             !write_new_file(stage / L"install.txt", stamp, error) ||
             !create_private_directory(tree, error)))
            return {Issue::write};
        if (!owned_stage(stage) || !plain_chain(tree))
            return {Issue::write};
        for (const auto& dir : index_.dirs) {
            if (cancel)
                return {Issue::cancelled};
            const auto part = tree / widen(dir);
            if (!plain_chain(part.parent_path()) ||
                !ensure_plain_directory(part, error))
                return {Issue::write, dir};
        }
        Unpack job{index_, root_, tree, cancel, report, found_, total_, {}, {}};
        if (index_.repair)
            return repair(job);
        if (!expand(job))
            return cancel ? Result{Issue::cancelled} : job.failure;
        for (const auto& [path, file] : index_.files) {
            if (cancel)
                return {Issue::cancelled};
            if (found_.contains(path))
                continue;
            if (!file.loose)
                return {Issue::cabinet, path};
            if (opaque(path))
                continue;
            if (!plain_chain((tree / file.name).parent_path()) ||
                !job.loose(path, file))
                return {Issue::write, path};
        }
        return {};
    }

    Result repair(Unpack& job) {
        const auto stopped = [&] {
            return job.cancel ? Result{Issue::cancelled} : job.failure;
        };
        for (const auto& [path, file] : index_.files)
            if (patch_.ready() && UpdatePatch::holds(path) && !opaque(path) &&
                !found_.contains(path) && !job.updated(path, file, patch_))
                return stopped();
        if (!folder_ && !expand(job))
            return stopped();
        std::vector<std::string> missing;
        for (const auto& [path, file] : index_.files) {
            if (job.cancel)
                return {Issue::cancelled};
            const auto from = place(file);
            if (opaque(path) && file.loose) {
                // Placed last, by publish(). Here: is there one?
                const bool there =
                    path == "testdriveunlimited.exe"
                        ? patch_.ready() || original_program(from)
                        : is_plain_file(from) &&
                              fs::file_size(from) == file.size;
                if (!there && !spare(path))
                    missing.push_back(path);
                continue;
            }
            if (!found_.contains(path) && (folder_ || file.loose) &&
                !job.compared(path, file, from))
                return stopped();
            if (!found_.contains(path) && !spare(path))
                missing.push_back(path);
        }
        if (missing.empty())
            return {};
        // The update would bring some of them: asked before another copy.
        const bool update =
            !patch_.ready() && std::ranges::any_of(missing, UpdatePatch::holds);
        auto text = std::to_string(missing.size()) + " : ";
        for (std::size_t i = 0; i < missing.size() && i < 3; ++i)
            text += (i ? ", " : "") + missing[i];
        return {update ? Issue::patch : Issue::incomplete,
                text + (missing.size() > 3 ? "…" : "")};
    }

    Result verify(const Request&, const std::atomic<bool>& cancel,
                  const Report& report) override {
        const auto tree = destination_ / staging / L"files";
        std::set<std::string> all;
        std::uint64_t size = 0;
        if (!inventory(index_, tree, all, size))
            return {Issue::integrity};
        std::string manifest;
        std::uint64_t read = 0;
        for (const auto& [path, file] : index_.files) {
            if (cancel)
                return {Issue::cancelled};
            if (opaque(path) && file.loose) {
                if (all.contains(path))
                    return {Issue::integrity, path};
            } else if (!all.contains(path)) {
                if (index_.repair && spare(path))
                    continue;
                return {Issue::integrity, path};
            }
            if (!opaque(path)) {
                FileDigest digest{};
                std::string error;
                if (!hash_file(tree / file.name, digest, error) ||
                    digest.size != file.size ||
                    (index_.repair &&
                     to_hex(digest.sha256).substr(0, 32) != file.digest))
                    return {Issue::integrity, path};
                manifest +=
                    line(path, file.size) + ";" + to_hex(digest.sha256) + "\n";
            }
            read += file.size;
            report({Step::checking, static_cast<unsigned>(read * 100 / bytes)});
        }
        if (!index_.repair && to_hex(sha256_of(manifest)) != payload)
            return {Issue::integrity};
        checked_ = true;
        return {};
    }

    bool whole(const std::set<std::string>& found, std::uint64_t size) const {
        if (!index_.repair)
            return found.size() == count && size == bytes;
        return std::ranges::all_of(index_.files, [&](const auto& item) {
            return found.contains(item.first) || spare(item.first);
        });
    }

    Result publish(const Request&) override {
        std::string error;
        const auto installed = destination_ / folder;
        const auto stage = destination_ / staging;
        const auto tree = stage / L"files";
        if (!checked_ || !single_child(destination_, staging) ||
            !owned_stage(stage) || !plain_chain(tree))
            return {Issue::write};
        // Short final commit. Never resume from a pre-existing loose program.
        for (const auto& [path, file] : index_.files) {
            if (!file.loose || !opaque(path))
                continue;
            const auto from = place(file);
            if (index_.repair && spare(path) &&
                (!is_plain_file(from) || fs::file_size(from) != file.size))
                continue;
            if (path == "testdriveunlimited.exe" && patch_.ready()) {
                const std::atomic<bool> go = false;
                const Report quiet = [](Progress) {};
                Unpack job{index_, root_,  tree, go, quiet,
                           found_, total_, {},   {}};
                if (!job.updated(path, file, patch_))
                    return job.failure;
                continue;
            }
            if (!plain_chain(from.parent_path()) || !is_plain_file(from) ||
                !plain_chain((tree / file.name).parent_path()) ||
                !CopyFileW(from.c_str(), (tree / file.name).c_str(), TRUE))
                return {Issue::write, path};
        }
        std::set<std::string> complete;
        std::uint64_t size = 0;
        if (!inventory(index_, tree, complete, size) ||
            !whole(complete, size) || !holds_audited_game(tree) ||
            !missing_companions(tree).empty())
            return {Issue::integrity};
        FileDigest placed{};
        if (!hash_file(tree / kGameProgramName, placed, error))
            return {Issue::program_read};
        if (placed.size != game::audited_executable_size ||
            to_hex(placed.sha256) != index_.program_sha256)
            return {Issue::program_changed, to_hex(placed.sha256)};
        if (!rename_new(tree, installed, error))
            return {Issue::write};
        // Nothing is left beside the game; a failure here changes nothing.
        DeleteFileW((stage / L"install.txt").c_str());
        RemoveDirectoryW(stage.c_str());
        return {Issue::none, {}, installed};
    }
};
} // namespace
CopyPreview preview_copy(const Path& source,
                         const std::atomic<bool>& cancel) try {
    CopyPreview out;
    if (cancel || source.root_name().native().size() != 2)
        return {};
    const auto drive = GetDriveTypeW(source.root_path().c_str());
    if ((drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE) ||
        !plain_chain(source / L"Euro" / L"Bnk"))
        return {};
    const auto index = original_files();
    std::map<Path, bool> parents;
    for (const auto& [path, file] : index.files) {
        if (cancel)
            return {};
        const bool program = path == "testdriveunlimited.exe";
        if (!program &&
            (opaque(path) || spare(path) || path.contains("securom")))
            continue;
        const auto location = source / file.name;
        const auto parent = location.parent_path();
        auto [it, inserted] = parents.try_emplace(parent, false);
        if (inserted)
            it->second = plain_chain(parent);
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (!it->second) {
            // Do not probe a child through a junction. Only count a missing
            // parent as absent when all of its ancestors were plain.
            Path current = source;
            bool absent = false;
            for (const auto& part : file.name.parent_path()) {
                current /= part;
                const auto flags = GetFileAttributesW(current.c_str());
                if (flags == INVALID_FILE_ATTRIBUTES) {
                    const auto code = GetLastError();
                    absent = code == ERROR_FILE_NOT_FOUND ||
                             code == ERROR_PATH_NOT_FOUND;
                    break;
                }
                if ((flags & FILE_ATTRIBUTE_REPARSE_POINT) ||
                    !(flags & FILE_ATTRIBUTE_DIRECTORY))
                    break;
            }
            if (absent)
                ++out.missing;
            else
                ++out.unreadable;
        } else if (!GetFileAttributesExW(location.c_str(),
                                         GetFileExInfoStandard, &attr)) {
            const auto code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
                ++out.missing;
            else
                ++out.unreadable;
        } else if (attr.dwFileAttributes &
                   (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                    FILE_ATTRIBUTE_OFFLINE)) {
            ++out.unreadable;
        } else if (attr.nFileSizeHigh || attr.nFileSizeLow != file.size) {
            ++out.changed;
            if (program) {
                out.modified_program = true;
                out.program_bytes = (std::uint64_t{attr.nFileSizeHigh} << 32) |
                                    attr.nFileSizeLow;
            }
        } else if (program) {
            FileDigest digest{};
            std::string error;
            if (!hash_file(location, digest, error))
                ++out.unreadable;
            else if (to_hex(digest.sha256) != index.program_sha256) {
                ++out.changed;
                out.modified_program = true;
            }
        }
    }
    out.valid = !cancel;
    return out;
} catch (...) {
    return {};
}

Path suggest_extraction(const Path& launcher) {
    const auto parent = launcher.parent_path();
    const auto path = parent / L"TDU Oahu";
    if (!is_game_folder_path(path) ||
        GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED ||
        !plain_chain(parent) || system_path(path) || path_exists(path) ||
        key(long_form(path)) != key(path) || folders_overlap(path, launcher))
        return {};
    return path;
}
bool original_list_ready() {
    try {
        return original_files().files.size() == count;
    } catch (const std::exception&) {
        return false;
    }
}
std::unique_ptr<Port> windows_port() { return std::make_unique<WindowsPort>(); }
} // namespace tdur::launcher::disc
