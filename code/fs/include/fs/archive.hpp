// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fs/file_system.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nfsmw::fs {

struct ArchiveEntry {
    std::string name;          // '/'-separated virtual path inside the archive
    std::uint64_t size = 0;    // payload bytes (for raw entries: stored bytes)
    std::uint64_t offset = 0;  // offset of payload in the source file
    std::uint32_t typeId = 0;  // chunk/sample type where the format has one
};

class IArchive {
   public:
    virtual ~IArchive() = default;
    virtual const std::vector<ArchiveEntry>& entries() const = 0;
    virtual std::optional<std::vector<std::byte>> read(size_t index) const = 0;
    virtual const char* format() const = 0;
};

// Sniffs the container by content and opens the matching reader:
// recursive chunk-stream (.bun/.bin), SCHl segment stream (.big),
// JDLZ (.lzc, decompressed then chunk-parsed when it tiles) and
// VPAK (single raw entries for now), else raw file.
std::unique_ptr<IArchive> openArchive(const IFileSystem& fs, const std::filesystem::path& rel);

// Same sniffing for bytes already in memory (e.g. a decompressed .lzc
// image); entryName names the single entry of raw fallbacks.
std::unique_ptr<IArchive> openArchiveFromMemory(std::span<const std::byte> data,
                                                std::string_view entryName);

// Adapts an archive to the IFileSystem interface (entry names are paths).
std::unique_ptr<IFileSystem> createArchiveFileSystem(std::unique_ptr<IArchive> archive,
                                                     std::filesystem::path root);

}  // namespace nfsmw::fs
