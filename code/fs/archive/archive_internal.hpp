// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <fs/archive.hpp>
#include <utility>

namespace nfsmw::fs::archive_detail {

std::unique_ptr<IArchive> openFromBytes(std::vector<std::byte>&& data, std::string entryName);
std::unique_ptr<IArchive> makeChunkArchive(std::vector<std::byte>&& data);
std::unique_ptr<IArchive> makeBigArchive(std::vector<std::byte>&& data);
std::unique_ptr<IArchive> makeRawArchive(std::vector<std::byte>&& data, std::string entryName,
                                         const char* format);

inline std::uint32_t readU32(const std::vector<std::byte>& d, size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

inline bool startsWith(const std::vector<std::byte>& d, const char* magic) {
    size_t n = 0;
    while (magic[n]) ++n;
    if (d.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (d[i] != static_cast<std::byte>(magic[i])) return false;
    return true;
}

}  // namespace nfsmw::fs::archive_detail
