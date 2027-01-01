// SPDX-License-Identifier: GPL-2.0-only
#include <format>
#include <utility>

#include "archive_internal.hpp"

namespace nfsmw::fs::archive_detail {
namespace {

// SCHl segment stream (.big audio banks): sequence of sample segments,
// each made of 4-char chunks [id4][u32 totalSize] SCHl..SCEl, separated
// by zero padding. Only the segment framing is decoded here; any
// unrecognized remainder becomes one raw entry.
class BigArchive final : public IArchive {
   public:
    explicit BigArchive(std::vector<std::byte>&& data) : data_(std::move(data)) { parse(); }

    const std::vector<ArchiveEntry>& entries() const override { return entries_; }

    std::optional<std::vector<std::byte>> read(size_t index) const override {
        if (index >= entries_.size()) return std::nullopt;
        const ArchiveEntry& e = entries_[index];
        return std::vector<std::byte>(data_.begin() + static_cast<long>(e.offset),
                                      data_.begin() + static_cast<long>(e.offset + e.size));
    }

    const char* format() const override { return "big SCHl segments"; }

   private:
    bool startsWithAt(size_t off, const char* magic) const {
        size_t n = 0;
        while (magic[n]) ++n;
        if (off + n > data_.size()) return false;
        for (size_t i = 0; i < n; ++i)
            if (data_[off + i] != static_cast<std::byte>(magic[i])) return false;
        return true;
    }

    void parse() {
        size_t off = 0;
        size_t segment = 0;
        while (off < data_.size()) {
            if (!startsWithAt(off, "SCHl")) break;
            size_t segStart = off;
            bool ended = false;
            while (off + 8 <= data_.size()) {
                std::uint32_t size = readU32(data_, off + 4);
                bool endChunk = startsWithAt(off, "SCEl");
                if (size < 8 || off + size > data_.size()) break;
                off += size;
                if (endChunk) {
                    ended = true;
                    break;
                }
            }
            if (!ended) {
                off = segStart;
                break;
            }
            entries_.push_back({std::format("sample_{:05}", segment++), off - segStart, segStart,
                                readU32(data_, segStart)});
            while (off < data_.size() && data_[off] == std::byte{0}) ++off;
        }
        if (off < data_.size())
            entries_.push_back(
                {std::format("trailing_{:05}", segment), data_.size() - off, off, 0});
    }

    std::vector<std::byte> data_;
    std::vector<ArchiveEntry> entries_;
};

}  // namespace

std::unique_ptr<IArchive> makeBigArchive(std::vector<std::byte>&& data) {
    return std::make_unique<BigArchive>(std::move(data));
}

}  // namespace nfsmw::fs::archive_detail
