// ngen-scanner-usd: reads the facts of USD layers for the asset server's scanner, without packing them: each file's doc, default prim and
// the kind authored on it, up axis, units, and the sublayers, references and payloads it names (src/asset/README.md, "The asset catalog").
// Prints one JSON line per file, in the order given: {"path", "usd"} or {"path", "error"}.

#include "usdlayer.h"
#include "usdscan.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <print>
#include <string>

auto main(int argc, char** argv) -> int {
    if (argc < 2) {
        std::println(stderr, "usage: ngen-scanner-usd <asset id>...");
        return 2;
    }
    startUsdScan();
    for (int i = 1; i < argc; i++) {
        std::string path = argv[i];
        auto result = scanUsdLayer(path);
        auto line = nlohmann::json{{"path", path}};
        if (result.error.empty()) {
            line["usd"] = usdFactsJson(result.facts);
        } else {
            line["error"] = result.error;
        }
        // A line at a time, flushed: if a later file crashes the program, the lines before it are the server's.
        std::println("{}", line.dump());
        std::fflush(stdout);
    }
    exitWithoutUsdTeardown(0);
}
