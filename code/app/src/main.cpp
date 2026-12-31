// SPDX-License-Identifier: GPL-2.0-only
#include <app/app.hpp>
#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    nfsmw::app::AppConfig config;
    std::string usage;
    bool askedHelp = false;
    for (const std::string& a : args)
        if (a == "--help" || a == "-h") askedHelp = true;
    if (!nfsmw::app::parseArgs(args, config, usage)) {
        std::fputs(usage.c_str(), stderr);
        return askedHelp ? 0 : 1;
    }

    nfsmw::app::App app;
    return app.run(config, argc > 0 ? argv[0] : "");
}
