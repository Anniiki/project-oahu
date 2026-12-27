// Manual trial of the disc installation, outside CTest: it needs the player's
// own disc or ISO file, opened read only, and an empty local folder.
//   tdur_disc_install_trial SOURCE FOLDER LAUNCHER LANGUAGE [resume] [stop=N]
//     [patch=FILE]
// SOURCE may also be a game folder. stop=N cancels once the copy reaches N
// percent, as the page would.
#include "tdur/launcher/disc_install.hpp"
#include "tdur/launcher/platform.hpp"

#include <chrono>
#include <cstdio>
#include <string>

int wmain(int argc, wchar_t** argv) {
    using namespace tdur::launcher;
    if (argc < 5) {
        std::fputs("SOURCE FOLDER LAUNCHER LANGUAGE [resume] [stop=N]\n",
                   stderr);
        return 2;
    }
    disc::Request request;
    request.source = argv[1];
    request.destination = argv[2];
    request.launcher = argv[3];
    request.language =
        static_cast<unsigned>(std::wcstoul(argv[4], nullptr, 10));
    unsigned stop = 101;
    for (int i = 5; i < argc; ++i) {
        const std::wstring_view option = argv[i];
        if (option == L"resume")
            request.resume = true;
        else if (option.starts_with(L"patch="))
            request.patch = option.substr(6);
        else if (option.starts_with(L"stop="))
            stop =
                static_cast<unsigned>(std::wcstoul(argv[i] + 5, nullptr, 10));
    }
    const auto start = std::chrono::steady_clock::now();
    const auto seconds = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                             start)
            .count();
    };
    std::atomic<bool> cancel = false;
    int last = -1;
    const auto port = disc::windows_port();
    const auto result =
        disc::install(*port, request, cancel, [&](disc::Progress p) {
            if (p.step == disc::Step::extracting && p.percent >= stop)
                cancel = true;
            const int now =
                static_cast<int>(p.step) * 101 + static_cast<int>(p.percent);
            if (now == last || (p.percent % 10 != 0 && now / 101 == last / 101))
                return;
            last = now;
            std::printf("%7.1f s step %d %u %%\n", seconds(),
                        static_cast<int>(p.step), p.percent);
            std::fflush(stdout);
        });
    std::printf("%7.1f s issue %d detail '%s' installed '%s'\n", seconds(),
                static_cast<int>(result.issue), result.detail.c_str(),
                narrow(result.installed.wstring()).c_str());
    return static_cast<int>(result.issue);
}
