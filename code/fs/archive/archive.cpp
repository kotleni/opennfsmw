// SPDX-License-Identifier: GPL-2.0-only
#include <fs/jdlz.hpp>
#include <utility>

#include "archive_internal.hpp"

namespace nfsmw::fs::archive_detail {
namespace {

class RawArchive final : public IArchive {
   public:
    RawArchive(std::vector<std::byte>&& data, std::string entryName, const char* format)
        : data_(std::move(data)), format_(format) {
        entries_.push_back({std::move(entryName), data_.size(), 0, 0});
    }

    const std::vector<ArchiveEntry>& entries() const override { return entries_; }

    std::optional<std::vector<std::byte>> read(size_t index) const override {
        if (index >= entries_.size()) return std::nullopt;
        return data_;
    }

    const char* format() const override { return format_; }

   private:
    std::vector<std::byte> data_;
    std::vector<ArchiveEntry> entries_;
    const char* format_;
};

}  // namespace

// Content sniff shared by file and memory openers. A decompressed JDLZ
// image is chunk-parsed first so .lzc wrappers around chunk streams
// (e.g. FRONTEND/FrontB.lzc) expose their inner entries; non-chunk
// images keep the historical single raw entry.
std::unique_ptr<IArchive> openFromBytes(std::vector<std::byte>&& data, std::string entryName) {
    if (startsWith(data, "SCHl")) return makeBigArchive(std::move(data));
    if (startsWith(data, "JDLZ")) {
        if (auto plain = decompressJdlz(data); plain) {
            if (auto chunked = makeChunkArchive(std::vector<std::byte>(*plain)); chunked)
                return chunked;
            std::string binName = std::filesystem::path(entryName).stem().string() + ".bin";
            return makeRawArchive(std::move(*plain), std::move(binName), "JDLZ (.lzc)");
        }
        return makeRawArchive(std::move(data), entryName + " (JDLZ-corrupt)", "JDLZ (.lzc)");
    }
    if (startsWith(data, "VPAK"))
        return makeRawArchive(std::move(data), entryName, "VPAK (raw, TOC not decoded)");
    if (auto chunked = makeChunkArchive(std::vector<std::byte>(data)); chunked) return chunked;
    return makeRawArchive(std::move(data), entryName, "raw");
}

std::unique_ptr<IArchive> makeRawArchive(std::vector<std::byte>&& data, std::string entryName,
                                         const char* format) {
    return std::make_unique<RawArchive>(std::move(data), std::move(entryName), format);
}

}  // namespace nfsmw::fs::archive_detail

namespace nfsmw::fs {

std::unique_ptr<IArchive> openArchive(const IFileSystem& fs, const std::filesystem::path& rel) {
    auto data = fs.read(rel);
    if (!data) return nullptr;
    return archive_detail::openFromBytes(std::move(*data), rel.filename().string());
}

std::unique_ptr<IArchive> openArchiveFromMemory(std::span<const std::byte> data,
                                                std::string_view entryName) {
    return archive_detail::openFromBytes(std::vector<std::byte>(data.begin(), data.end()),
                                         std::string(entryName));
}

}  // namespace nfsmw::fs
