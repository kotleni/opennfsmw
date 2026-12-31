// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nfsmw::fs {

// All paths are relative to the filesystem root (the game directory).
class IFileSystem {
   public:
    virtual ~IFileSystem() = default;
    virtual bool exists(const std::filesystem::path& rel) const = 0;
    virtual bool isDirectory(const std::filesystem::path& rel) const = 0;
    // Entry names (not full paths), sorted; empty on error.
    virtual std::vector<std::string> list(const std::filesystem::path& rel) const = 0;
    virtual std::optional<std::vector<std::byte>> read(const std::filesystem::path& rel) const = 0;
    virtual std::optional<std::uint64_t> fileSize(const std::filesystem::path& rel) const = 0;
    virtual std::filesystem::path root() const = 0;
};

// Plain directory on disk. Paths escaping the root (../) are rejected.
// Archive-backed mounts (BIG etc.) implement the same interface in milestone
std::unique_ptr<IFileSystem> createLooseFileSystem(std::filesystem::path root);

}  // namespace nfsmw::fs
