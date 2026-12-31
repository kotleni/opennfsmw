// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace nfsmw::fs {

// Decompresses one JDLZ stream (16-byte header: "JDLZ", version u8=2,
// u16 block size, u32 decompressed size, u32 total compressed size).
// The bitstream interleaves two flag streams: flags1 picks literal vs
// match per item, flags2 picks the match encoding (short: distance
// 1..16/length to 4098, long: distance 17..2064/length to 34).
// Returns nullopt on malformed input.
std::optional<std::vector<std::byte>> decompressJdlz(std::span<const std::byte> input);

}  // namespace nfsmw::fs
