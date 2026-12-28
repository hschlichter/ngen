// ngen-asset-server: packs assets on request and streams them to the tools that asked (src/asset/README.md).
//
// Started by hand; runs until SIGINT or SIGTERM. Its working directory is the root: asset ids are paths relative to it,
// packers run in it, the cache is .ngen-assets/ in it, and clients in the same directory find it through
// .ngen-discovery/. The variant comes from the binary's directory, _out/<platform>/<config>/, and the pack rules from
// the project's pack.cpp, compiled in.

#include "assetserver.h"
#include "assetlog.h"
#include "profile.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <print>
#include <pthread.h>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

auto main(int argc, char** argv) -> int {
    profile::startTracy();
    bool pollOnly = false;
    std::vector<AssetServer::Options::Delay> delays;
    for (int i = 1; i < argc; i++) {
        std::string_view arg = argv[i];
        if (arg == "--watch=poll") {
            pollOnly = true;
        } else if (arg == "--watch=inotify") {
            pollOnly = false;
        } else if (arg.starts_with("--delay=") && arg.rfind(':') != std::string_view::npos && arg.rfind(':') > 8) {
            auto value = arg.substr(8);
            auto colon = value.rfind(':');
            delays.push_back({.pattern = std::string(value.substr(0, colon)), .ms = std::atoi(std::string(value.substr(colon + 1)).c_str())});
        } else {
            std::println(stderr, "usage: {} [--watch=inotify|poll] [--delay=<id pattern>:<ms>]...   (stop it with Ctrl-C)", argv[0]);
            std::println(stderr, "  --watch=poll  poll the sources of what clients received, and the catalog's roots, once a second, instead of inotify");
            std::println(stderr, "  --delay       a test aid: hold answers for matching ids ('*' matches anything) that long after packing");
            return 2;
        }
    }
    // Signals are waited for on the main thread; every other thread starts with them blocked.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);

    std::error_code ec;
    auto exe = fs::canonical("/proc/self/exe", ec);
    auto bin = exe.parent_path();
    if (ec) {
        std::println(stderr, "ngen-asset-server: cannot find its own executable: {}", ec.message());
        return 1;
    }
    AssetServer::Options options;
    options.binDirectory = bin;
    options.config = bin.filename().string();
    options.platform = bin.parent_path().filename().string();
    options.pollOnly = pollOnly;
    options.delays = std::move(delays);

    profile::registerThread("Main");
    AssetServer server;
    if (auto started = server.start(options); !started) {
        std::println(stderr, "ngen-asset-server: {}", started.error());
        return 1;
    }
    logLine("ngen-asset-server {} in {} on 127.0.0.1:{}, pid {}, ready {:.0f} ms after start", server.variant(), fs::current_path().string(), server.port(), getpid(), logging::msSinceStart());

    int received = 0;
    sigwait(&signals, &received);
    logLine("{}: stopping", received == SIGINT ? "SIGINT" : "SIGTERM");
    server.stop();
    logLine("stopped");
    return 0;
}
