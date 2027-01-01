// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace nfsmw::assets {

// One decoded sample stream: signed 16-bit PCM, interleaved by channel,
// plus its loop range in sample frames (end exclusive).
struct DecodedAudio {
    int sampleRate = 22050;
    int channels = 1;
    std::uint32_t sampleCount = 0;
    std::uint32_t loopStart = 0;
    std::uint32_t loopEnd = 0;
    std::vector<std::int16_t> samples;
};

// Decodes an ABKC/BNKl bank (engine/skid loops): every non-dummy BNKl
// sound entry, in entry order, EA-XA frames to PCM at the header rate.
std::vector<DecodedAudio> decodeAbkSounds(std::span<const std::byte> data);

// Decodes one SCHl segment (SCHl/SCCl/SCDl/SCEl block stream) the same
// way. Returns false on malformed input.
bool decodeSchlSegment(std::span<const std::byte> data, DecodedAudio& out);

// Wraps decoded PCM as a WAV blob for backends that take encoded audio.
std::vector<std::byte> encodeWavPcm16(const DecodedAudio& audio);

}  // namespace nfsmw::assets
