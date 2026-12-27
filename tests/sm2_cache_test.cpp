#include "fixtures/d3d9sm2_programs.hpp"
#include "tdur/render/d3d12core/pso_key.hpp"
#include "tdur/render/d3d9dev/d3d9_device.hpp"
#include "tdur/render/d3d9sm2/cache.hpp"
#include "tdur/render/d3d9sm2/sm2_hlsl.hpp"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string_view>
#include <windows.h>

namespace fs = std::filesystem;
using namespace tdur::render::d3d9sm2;
namespace fx = tdur::test::sm2;

void expect(bool b, int line) {
    if (!b)
        throw std::runtime_error("check failed on line " +
                                 std::to_string(line));
}
#define CHECK(x) expect((x), __LINE__)

static_assert(cache_workers(0, 0) == 1);
static_assert(cache_workers(2, 2) == 1);
static_assert(cache_workers(8, 2) == 6);
static_assert(cache_workers(16, 4) == 12);
static_assert(cache_workers(64, 4) == 16);

int main() try {
    auto root = fs::temp_directory_path() /
                ("tdur-cache-" + std::to_string(GetCurrentProcessId()) + "-" +
                 std::to_string(GetTickCount64()));
    CHECK(fs::create_directory(root));
    fs::create_directory(root / "game");
    CacheJob job;
    job.jobs = 1;
    job.cache = root / "out";
    job.game = root / "game" / "demo.exe";
    auto out = job.cache / ("sm2-t" + std::to_string(kTranslatorVersion));
    const auto ready = out / "drive-v1.ready";
    auto run = [&] { return prepare_cache(job); };
    std::vector<char> image(8192);
    auto put = [&](size_t pos, unsigned x) {
        std::memcpy(image.data() + pos, &x, sizeof(x));
    };
    auto emit = [&] {
        std::ofstream file(job.game, std::ios::binary);
        file.write(image.data(), static_cast<std::streamsize>(image.size()));
    };
    emit();
    CHECK(run().error == CacheError::input);
    put(0, 0x5a4d);
    put(60, 128);
    put(128, 0x4550);
    put(134, 1);
    put(148, 224);
    put(152, 0x10b);
    put(180, 0x400000);
    std::memcpy(image.data() + 376, ".rdata", 6);
    put(388, 0x1000);
    put(392, 4096);
    put(396, 4096);
    size_t off = 4096;
    for (auto prog : {fx::vertex_transform_vs20(), fx::textured_ps20()}) {
        auto count = prog.size() * 4;
        CHECK(off + count < image.size());
        std::memcpy(image.data() + off, prog.data(), count);
        off += count;
    }
    emit();
    CHECK(run().error == CacheError::input);
    put(388, 0x800000);
    emit();
    job.retail = true;
    CHECK(run().error == CacheError::input);
    job.retail = false;
    job.cache = root / "game" / "cache";
    CHECK(run().error == CacheError::folder);
    fs::create_directories(root / "tree" / ".git");
    job.cache = root / "tree" / "sub" / "shaders";
    CHECK(run().error == CacheError::folder);
    job.cache = root / "out";
    job.space_limit = 0;
    CHECK(run().error == CacheError::space);
    job.space_limit.reset();
    job.dxc_dir = root / "missing";
    CHECK(run().error == CacheError::compiler);
    job.dxc_dir.reset();
    std::stop_source stop;
    job.stop = stop.get_token();
    job.progress = [&](size_t n, size_t total) {
        CHECK(total == 2);
        if (n == 1)
            stop.request_stop();
    };
    auto partial = run();
    CHECK(partial.error == CacheError::cancelled && !fs::exists(ready));
    CHECK(partial.done == 1);
    job.stop = {};
    job.progress = {};
    auto ok = run();
    if (!ok)
        std::cerr << ok.message << '\n';
    CHECK(ok && ok.done == 2 && ok.reused >= 7 && ok.generated > 0);
    CHECK(fs::file_size(ready) == 6 && fs::exists(out / "sprite1.gs.dxil"));
    size_t shadow = 0;
    for (auto& f : fs::directory_iterator(out)) {
        if (f.path().string().find(".shadow") != std::string::npos)
            ++shadow;
    }
    CHECK(shadow == 2);
    auto hot = run();
    CHECK(hot && hot.generated == 0);
    std::ofstream(out / "sprite1.gs.dxil", std::ios::binary) << "broken";
    auto repair = run();
    CHECK(repair && repair.generated == 1 && repair.reused + 1 == hot.reused);
    CHECK(fs::file_size(out / "sprite1.gs.dxil") > 20);
    CHECK(fs::exists(ready));
    CHECK(tdur::render::d3d9dev::drive_cache_present(job.cache));
    job.cache = root / "packed";
    job.indexed = true;
    out = job.cache / out.filename();
    const auto archive = out / "programs.bin";
    std::stop_source interrupt;
    job.stop = interrupt.get_token();
    job.progress = [&](size_t n, size_t) {
        if (n == 1)
            interrupt.request_stop();
    };
    CHECK(run().error == CacheError::cancelled);
    CHECK(!fs::exists(out / "drive-v1.ready") && !fs::exists(archive));
    job.stop = {};
    job.progress = {};
    auto resumed = run();
    CHECK(resumed && resumed.reused >= 7 && resumed.generated > 0);
    CHECK(tdur::render::d3d9dev::drive_cache_present(job.cache));
    CHECK(!fs::exists(out / "programs.partial") &&
          !fs::exists(out / "programs.journal"));
    ProgramIndex index;
    CHECK(!index.open(archive, kTranslatorVersion + 1));
    CHECK(index.open(archive, kTranslatorVersion));
    CHECK(index.entries().size() == hot.reused);
    {
        std::ifstream input(archive, std::ios::binary);
        for (const auto& item : index.entries()) {
            std::vector<std::byte> bytes;
            CHECK(index.read(input, item.first, bytes));
            std::ifstream original(root / "out" / out.filename() / item.first,
                                   std::ios::binary);
            std::vector<std::byte> expected(bytes.size());
            CHECK(
                original.read(reinterpret_cast<char*>(expected.data()),
                              static_cast<std::streamsize>(expected.size())) &&
                original.peek() == EOF);
            CHECK(bytes == expected);
        }
    }
    auto again = run();
    CHECK(again && again.fast && !again.generated &&
          again.reused == hot.reused);
    job.refresh = true;
    std::stop_source cancel;
    job.stop = cancel.get_token();
    job.progress = [&](size_t n, size_t) {
        if (n == 1)
            cancel.request_stop();
    };
    CHECK(run().error == CacheError::cancelled);
    CHECK(tdur::render::d3d9dev::drive_cache_present(job.cache));
    CHECK(fs::file_size(archive) > 0);
    job.refresh = false;
    job.stop = {};
    job.progress = {};
    CHECK(run() && run().fast);
    job.dxc_dir = root / "gone";
    CHECK(run().error == CacheError::compiler);
    CHECK(tdur::render::d3d9dev::drive_cache_present(job.cache));
    job.dxc_dir.reset();
    CHECK(run() && run().fast);
    const auto old_time = fs::last_write_time(job.game);
    image.back() = 1;
    emit();
    fs::last_write_time(job.game, old_time);
    auto different = run();
    CHECK(different && !different.fast && run().fast);
    job.retail = true;
    CHECK(run().error == CacheError::input);
    job.retail = false;
    std::ofstream(out / "verified.txt") << "stale";
    auto stale = run();
    CHECK(stale && !stale.fast && run().fast);
    {
        std::fstream f(archive,
                       std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(static_cast<std::streamoff>(
            index.entries().at("sprite1.gs.dxil").offset));
        f.put('X');
    }
    CHECK(!tdur::render::d3d9dev::drive_cache_present(job.cache));
    auto fixed = run();
    CHECK(fixed && fixed.generated == 1 &&
          tdur::render::d3d9dev::drive_cache_present(job.cache));
    fs::resize_file(archive, 27);
    CHECK(!index.open(archive, kTranslatorVersion) && index.entries().empty());
    CHECK(!tdur::render::d3d9dev::drive_cache_present(job.cache));
    CHECK(run() && tdur::render::d3d9dev::drive_cache_present(job.cache));
    job.fxc = true;
    CHECK(run().error == CacheError::folder);
    job.cache = root / "system32";
    auto system_cache = run();
    CHECK(system_cache && system_cache.generated == hot.reused && run().fast);
    CHECK(tdur::render::d3d9dev::drive_cache_present(job.cache));
    {
        const auto pack = job.cache / out.filename() / "programs.bin";
        CHECK(index.open(pack, kTranslatorVersion));
        std::ifstream input(pack, std::ios::binary);
        for (const auto& item : index.entries()) {
            if (!item.first.ends_with(".dxil"))
                continue;
            std::vector<std::byte> bytes;
            CHECK(index.read(input, item.first, bytes));
            CHECK(tdur::render::d3d12core::sm51_container_valid(bytes));
        }
    }
    job.fxc = false;
    CHECK(run().error == CacheError::folder);
    job.indexed = false;
    CHECK(run().error == CacheError::folder);
    CHECK(tdur::render::d3d9dev::drive_cache_present(job.cache));
    // Two different CTAB names produce the same FXC inputs. Also include
    // an exact duplicate and the independent vertex program.
    job.fxc = job.indexed = true;
    const auto pixel = fx::textured_ps20();
    const auto length = pixel.size() * sizeof(uint32_t);
    CHECK(off + 2 * length < image.size());
    std::memcpy(image.data() + off, pixel.data(), length);
    std::memcpy(image.data() + off + length, pixel.data(), length);
    const auto label =
        std::string_view(image.data() + off, length).find("gTint");
    CHECK(label != std::string_view::npos);
    image[off + label] = 'h';
    put(off, fx::ps_version(2, 1));
    emit();
    auto bytes_of = [](const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        CHECK(file.good());
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    auto packed = [&] { return job.cache / out.filename() / "programs.bin"; };
    job.cache = root / "single";
    const auto single = run();
    CHECK(single && single.total == 3 && single.done == 3);
    CHECK(single.timing.sources == 4 && single.timing.groups == 2);
    CHECK(single.timing.calls == system_cache.timing.calls);
    CHECK(single.generated == system_cache.generated + 6);
    const auto expected = bytes_of(packed());

    // Compile the other profile alone as an independent byte oracle.
    const auto combined = image;
    std::fill(image.begin() + 4096, image.end(), '\0');
    std::memcpy(image.data() + 4096, combined.data() + off, length);
    emit();
    job.cache = root / "isolated";
    const auto isolated = run();
    CHECK(isolated && isolated.total == 1 && isolated.timing.calls == 5);
    ProgramIndex both;
    const auto together = root / "single" / out.filename() / "programs.bin";
    CHECK(both.open(together, kTranslatorVersion));
    for (const auto& path :
         {packed(), root / "system32" / out.filename() / "programs.bin"}) {
        CHECK(index.open(path, kTranslatorVersion));
        for (const auto& [name, range] : index.entries())
            CHECK(both.entries().at(name).hash == range.hash);
    }
    image = combined;
    emit();
    job.cache = root / "parallel";
    job.jobs = 4;
    const auto parallel = run();
    CHECK(parallel && parallel.timing.calls == single.timing.calls);
    CHECK(bytes_of(packed()) == expected);
    CHECK(bytes_of(job.cache / "rapport.json") ==
          bytes_of(root / "single" / "rapport.json"));
    CHECK(bytes_of(job.cache / "rapport.txt") ==
          bytes_of(root / "single" / "rapport.txt"));
    namespace core = tdur::render::d3d12core;
    job.cache = root / "resume";
    CHECK(fs::create_directory(job.cache));
    const auto list = job.cache / "pso-direct-win32.bin.keys";
    CHECK(index.open(root / "single" / out.filename() / "programs.bin",
                     kTranslatorVersion));
    core::PsoKey key{};
    key.translator_version = kTranslatorVersion;
    for (const auto& [name, range] : index.entries()) {
        if (name.ends_with(".alpha.dxil")) {
            key.pixel.sha256 =
                core::sha256_from_hex(name.substr(0, 64)).value();
            break;
        }
    }
    const std::vector keys{core::encode_pso_key(key),
                           core::encode_pso_key(key)};
    const auto hints = core::encode_key_list(keys);
    CHECK(std::ofstream(list, std::ios::binary)
              .write(reinterpret_cast<const char*>(hints.data()),
                     static_cast<std::streamsize>(hints.size()))
              .good());
    job.jobs = 1;
    std::stop_source pause;
    job.stop = pause.get_token();
    job.progress = [&](size_t n, size_t) {
        if (n == 1)
            pause.request_stop();
    };
    const auto stopped = run();
    CHECK(stopped.error == CacheError::cancelled && stopped.done == 1);
    CHECK(stopped.timing.prioritized == 1);
    // One sprite, then the four variants of the hinted pixel group.
    CHECK(stopped.timing.calls == 5);
    CHECK(!fs::exists(packed()));
    CHECK(!tdur::render::d3d9dev::drive_cache_present(job.cache));
    const auto folder = packed().parent_path();
    CHECK(fs::file_size(folder / "programs.journal") > 1);
    std::ofstream(folder / "programs.journal", std::ios::app) << "torn";
    job.jobs = 0;
    job.stop = {};
    job.progress = {};
    std::ofstream(list, std::ios::binary) << "bad hint";
    const auto restart = run();
    CHECK(restart.timing.prioritized == 0);
    CHECK(restart && !restart.fast && restart.reused == stopped.generated);
    CHECK(restart.timing.calls + stopped.timing.calls == single.timing.calls);
    CHECK(bytes_of(packed()) == expected && run().fast);
    CHECK(!fs::exists(folder / "programs.journal"));
    CHECK(!fs::exists(folder / "programs.partial"));
    fs::remove_all(root);
    std::cout
        << "cache interruption, recovery, repair, environment checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
