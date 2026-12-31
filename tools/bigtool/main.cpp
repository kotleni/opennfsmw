// SPDX-License-Identifier: GPL-2.0-only
// Archive inspector/extractor over code/fs readers (.bun/.bin chunks, .big).
// Paths are relative to the current directory (loose-FS root).
#include <algorithm>
#include <cctype>
#include <core/log.hpp>
#include <cstdio>
#include <filesystem>
#include <fs/archive.hpp>
#include <fs/file_system.hpp>
#include <fstream>
#include <string>
#include <vector>

namespace {

const char* kUsage =
    "usage:\n"
    "  bigtool list <archive>\n"
    "  bigtool extract <archive> <entryName|index> <outFile>\n"
    "  bigtool extract-all <archive> <outDir>\n";

int printEntry(size_t i, const nfsmw::fs::ArchiveEntry& e) {
    std::printf("%zu\tt%06x\t%llu\t%s\n", i, e.typeId & 0x7fffffffu,
                static_cast<unsigned long long>(e.size), e.name.c_str());
    return 0;
}

std::optional<size_t> findEntry(const nfsmw::fs::IArchive& archive, const std::string& what) {
    bool numeric = !what.empty() && std::all_of(what.begin(), what.end(), [](unsigned char c) {
        return std::isdigit(c) != 0;
    });
    if (numeric) {
        size_t i = std::stoull(what);
        if (i < archive.entries().size()) return i;
        return std::nullopt;
    }
    for (size_t i = 0; i < archive.entries().size(); ++i)
        if (archive.entries()[i].name == what) return i;
    return std::nullopt;
}

bool writeFile(const std::filesystem::path& out, const std::vector<std::byte>& data) {
    std::error_code ec;
    std::filesystem::create_directories(out.parent_path(), ec);
    std::ofstream f(out, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(f);
}

bool safeName(const std::string& name) {
    return !name.empty() && name.front() != '/' && name.find("..") == std::string::npos;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.empty() || (args[0] != "list" && args[0] != "extract" && args[0] != "extract-all")) {
        std::fputs(kUsage, stderr);
        return 1;
    }
    const std::string& command = args[0];
    bool argsOk = (command == "list" && args.size() == 2) ||
                  (command == "extract" && args.size() == 4) ||
                  (command == "extract-all" && args.size() == 3);
    if (!argsOk) {
        std::fputs(kUsage, stderr);
        return 1;
    }

    auto loose = nfsmw::fs::createLooseFileSystem(".");
    auto archive = nfsmw::fs::openArchive(*loose, args[1]);
    if (!archive) {
        nfsmw::core::logError("cannot open archive: " + args[1]);
        return 2;
    }
    std::printf("format: %s\nentries: %zu\n", archive->format(), archive->entries().size());

    if (command == "list") {
        for (size_t i = 0; i < archive->entries().size(); ++i) printEntry(i, archive->entries()[i]);
        return 0;
    }
    if (command == "extract") {
        auto idx = findEntry(*archive, args[2]);
        if (!idx) {
            nfsmw::core::logError("entry not found: " + args[2]);
            return 2;
        }
        auto data = archive->read(*idx);
        if (!data || !writeFile(args[3], *data)) {
            nfsmw::core::logError("failed to write: " + args[3]);
            return 2;
        }
        std::printf("extracted %zu bytes: %s\n", data->size(), args[3].c_str());
        return 0;
    }
    // extract-all
    size_t written = 0;
    for (size_t i = 0; i < archive->entries().size(); ++i) {
        const auto& entry = archive->entries()[i];
        if (!safeName(entry.name)) continue;
        auto data = archive->read(i);
        if (data && writeFile(std::filesystem::path(args[2]) / entry.name, *data)) ++written;
    }
    std::printf("extracted %zu/%zu entries to %s\n", written, archive->entries().size(),
                args[2].c_str());
    return written == archive->entries().size() ? 0 : 2;
}
