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

std::unique_ptr<IArchive> makeRawArchive(std::vector<std::byte>&& data, std::string entryName,
                                         const char* format) {
    return std::make_unique<RawArchive>(std::move(data), std::move(entryName), format);
}

}  // namespace nfsmw::fs::archive_detail

namespace nfsmw::fs {

std::unique_ptr<IArchive> openArchive(const IFileSystem& fs, const std::filesystem::path& rel) {
    auto data = fs.read(rel);
    if (!data) return nullptr;
    std::string fileName = rel.filename().string();
    if (archive_detail::startsWith(*data, "SCHl"))
        return archive_detail::makeBigArchive(std::move(*data));
    if (archive_detail::startsWith(*data, "JDLZ")) {
        if (auto plain = decompressJdlz(*data); plain)
            return archive_detail::makeRawArchive(std::move(*plain), rel.stem().string() + ".bin",
                                                  "JDLZ (.lzc)");
        return archive_detail::makeRawArchive(std::move(*data), fileName + " (JDLZ-corrupt)",
                                              "JDLZ (.lzc)");
    }
    if (archive_detail::startsWith(*data, "VPAK"))
        return archive_detail::makeRawArchive(std::move(*data), fileName,
                                              "VPAK (raw, TOC not decoded)");
    if (auto chunked = archive_detail::makeChunkArchive(std::vector<std::byte>(*data)); chunked)
        return chunked;
    return archive_detail::makeRawArchive(std::move(*data), fileName, "raw");
}

}  // namespace nfsmw::fs
