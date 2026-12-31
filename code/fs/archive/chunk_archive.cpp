// SPDX-License-Identifier: GPL-2.0-only
#include <format>
#include <utility>

#include "archive_internal.hpp"

namespace nfsmw::fs::archive_detail {
namespace {

// Recursive EA chunk stream (.bun/.bin): sequence of [u32 type][u32 size]
// records tiling the file exactly. type & 0x80000000 marks a container
// whose payload is itself a chunk stream; other chunks are leaves.
// Validated against all 669 non-empty .bun/.bin payload files.
class ChunkArchive final : public IArchive {
   public:
    explicit ChunkArchive(std::vector<std::byte>&& data) : data_(std::move(data)) {}

    bool parse() { return parseRange(0, data_.size(), ""); }

    const std::vector<ArchiveEntry>& entries() const override { return entries_; }

    std::optional<std::vector<std::byte>> read(size_t index) const override {
        if (index >= entries_.size()) return std::nullopt;
        const ArchiveEntry& e = entries_[index];
        return std::vector<std::byte>(data_.begin() + static_cast<long>(e.offset),
                                      data_.begin() + static_cast<long>(e.offset + e.size));
    }

    const char* format() const override { return "bun/bin chunk-stream"; }

   private:
    bool allZero(size_t start, size_t end) const {
        for (size_t i = start; i < end; ++i)
            if (data_[i] != std::byte{0}) return false;
        return true;
    }

    bool parseRange(size_t start, size_t end, const std::string& parent) {
        size_t off = start;
        size_t sibling = 0;
        while (off < end) {
            // An all-zero tail is alignment padding, not a chunk: accept
            // it once at least one real chunk was parsed in this range.
            if (sibling > 0 && allZero(off, end)) return true;
            if (off + 8 > end) return false;
            std::uint32_t type = readU32(data_, off);
            std::uint32_t size = readU32(data_, off + 4);
            size_t payload = off + 8;
            if (payload + size > end) return false;
            std::string segment = std::format("t{:06x}_{}", type & 0x7fffffffu, sibling++);
            std::string path = parent.empty() ? segment : parent + "/" + segment;
            bool container = (type & 0x80000000u) != 0 && size > 0;
            if (container) {
                if (!parseRange(payload, payload + size, path)) return false;
            } else if (size > 0) {
                entries_.push_back({path, size, payload, type});
            }
            off = payload + size;
        }
        return off == end;
    }

    std::vector<std::byte> data_;
    std::vector<ArchiveEntry> entries_;
};

}  // namespace

std::unique_ptr<IArchive> makeChunkArchive(std::vector<std::byte>&& data) {
    auto archive = std::make_unique<ChunkArchive>(std::move(data));
    if (!archive->parse()) return nullptr;
    return archive;
}

}  // namespace nfsmw::fs::archive_detail
