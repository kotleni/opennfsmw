// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <fs/jdlz.hpp>

namespace nfsmw::fs {
namespace {

std::uint32_t readU32(const std::byte* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

}  // namespace

std::optional<std::vector<std::byte>> decompressJdlz(std::span<const std::byte> input) {
    if (input.size() < 16) return std::nullopt;
    if (input[0] != std::byte{'J'} || input[1] != std::byte{'D'} || input[2] != std::byte{'L'} ||
        input[3] != std::byte{'Z'} || input[4] != std::byte{2})
        return std::nullopt;
    const size_t outLength = readU32(input.data() + 8);
    size_t inLength = readU32(input.data() + 12);
    if (inLength < 16 || inLength > input.size()) inLength = input.size();

    std::vector<std::byte> out;
    out.reserve(outLength);
    std::uint32_t flags1 = 1, flags2 = 1;
    size_t pos = 16;
    while (pos < inLength && out.size() < outLength) {
        if (flags1 == 1) {
            if (pos >= inLength) return std::nullopt;
            flags1 = static_cast<std::uint32_t>(input[pos++]) | 0x100;
        }
        if (flags2 == 1) {
            if (pos >= inLength) return std::nullopt;
            flags2 = static_cast<std::uint32_t>(input[pos++]) | 0x100;
        }
        if ((flags1 & 1) != 0) {
            if (pos + 2 > inLength) return std::nullopt;
            std::uint32_t b0 = static_cast<std::uint8_t>(input[pos]);
            std::uint32_t b1 = static_cast<std::uint8_t>(input[pos + 1]);
            size_t length;
            size_t distance;
            if ((flags2 & 1) != 0) {
                length = (b1 | ((b0 & 0xF0) << 4)) + 3;
                distance = (b0 & 0x0F) + 1;
            } else {
                distance = (b1 | ((b0 & 0xE0) << 3)) + 17;
                length = (b0 & 0x1F) + 3;
            }
            pos += 2;
            if (distance > out.size() || distance == 0) return std::nullopt;
            if (length > outLength - out.size()) length = outLength - out.size();
            for (size_t i = 0; i < length; ++i) out.push_back(out[out.size() - distance]);
            flags2 >>= 1;
        } else {
            if (pos >= inLength) return std::nullopt;
            out.push_back(input[pos++]);
        }
        flags1 >>= 1;
    }
    if (out.size() != outLength) return std::nullopt;
    return out;
}

}  // namespace nfsmw::fs
