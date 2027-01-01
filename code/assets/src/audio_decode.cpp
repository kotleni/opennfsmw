// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/audio_decode.hpp>
#include <cstring>

namespace nfsmw::assets {
namespace {

using ByteSpan = std::span<const std::byte>;

std::uint16_t u16leAt(ByteSpan d, size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(d[at]) |
                                      (static_cast<unsigned char>(d[at + 1]) << 8));
}
std::uint32_t u32leAt(ByteSpan d, size_t at) {
    return static_cast<std::uint32_t>(u16leAt(d, at)) |
           (static_cast<std::uint32_t>(u16leAt(d, at + 2)) << 16);
}
std::uint32_t u32beAt(ByteSpan d, size_t at) {
    return (static_cast<std::uint32_t>(static_cast<unsigned char>(d[at])) << 24) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(d[at + 1])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(d[at + 2])) << 8) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(d[at + 3]));
}
std::int16_t s16beAt(ByteSpan d, size_t at) {
    auto v = static_cast<std::uint16_t>((static_cast<unsigned char>(d[at]) << 8) |
                                        static_cast<unsigned char>(d[at + 1]));
    return static_cast<std::int16_t>(v);
}
bool tagIs(ByteSpan d, size_t at, const char* tag) {
    return at + 4 <= d.size() && std::memcmp(d.data() + at, tag, 4) == 0;
}

struct PtHeader {
    int channels = 1;
    int sampleRate = 22050;
    std::uint32_t sampleCount = 0;
    std::uint32_t loopStart = 0;
    std::uint32_t loopEnd = 0;  // exclusive
    std::array<std::uint32_t, 6> chanOffsets{};
    std::array<bool, 6> hasOffset{};
    bool bigEndian = false;  // GSTR variant: stream fields are big-endian
    size_t endPos = 0;       // first byte after the terminating 0xFF tag
};

// Parses a PT (or GSTR) tag stream starting at `start`. Tag values are
// length-prefixed big-endian integers; 0xFC..0xFE are bare bytes and
// 0xFF ends the header. Unknown tags are skipped by length.
bool parsePt(ByteSpan d, size_t start, size_t limit, PtHeader& h) {
    limit = std::min(limit, d.size());
    size_t pos = start;
    if (pos + 1 < limit && d[pos] == std::byte{'P'} && d[pos + 1] == std::byte{'T'}) {
        if (pos + 4 > limit) return false;
        pos += 4;  // 'PT' + u16le platform (0 = PC)
    } else if (tagIs(d, pos, "GSTR")) {
        if (pos + 8 > limit) return false;
        h.bigEndian = true;
        h.sampleRate = 48000;
        pos += 8;
    } else {
        return false;
    }
    bool haveCount = false, haveLoopEnd = false;
    while (pos < limit) {
        unsigned char tag = static_cast<unsigned char>(d[pos++]);
        if (tag == 0xFF) {
            h.endPos = pos;
            break;
        }
        if (tag >= 0xFC) continue;  // bare byte, no value
        if (pos >= limit) return false;
        unsigned char len = static_cast<unsigned char>(d[pos++]);
        std::uint32_t len32 = len;
        if (len == 0xFF) {
            if (pos + 4 > limit) return false;
            len32 = u32beAt(d, pos);
            pos += 4;
            if (pos + len32 > limit) return false;
            pos += len32;
            continue;
        }
        if (pos + len > limit) return false;
        std::uint32_t value = 0;
        if (len <= 4) {
            for (unsigned char i = 0; i < len; ++i)
                value = (value << 8) | static_cast<unsigned char>(d[pos + i]);
        }
        pos += len;
        if (len > 4) continue;
        switch (tag) {
            case 0x82: h.channels = static_cast<int>(std::clamp(value, 1u, 6u)); break;
            case 0x84:
                if (value > 0) h.sampleRate = static_cast<int>(value);
                break;
            case 0x85: h.sampleCount = value; haveCount = true; break;
            case 0x86: h.loopStart = value; break;
            case 0x87: h.loopEnd = value + 1; haveLoopEnd = true; break;
            default:
                if (tag >= 0x88 && tag <= 0x8D) {
                    h.chanOffsets[tag - 0x88] = value;
                    h.hasOffset[tag - 0x88] = true;
                }
                break;
        }
    }
    if (!haveCount && h.endPos == 0) return false;
    if (!haveLoopEnd) h.loopEnd = h.sampleCount;
    return true;
}

// EA-XA frame decoding (PCM-block revision): 28 samples per frame, a
// 61-byte PCM frame when the info byte is 0xEE, else a 15-byte ADPCM
// frame. Coefficient table indexed by the info high nibble.
constexpr std::int32_t kXaTable[20] = {0,   240, 460, 392, 0,   0,   -208, -220, 0, 1,
                                      3,   4,   7,   8,   10,  11,  0,  -1,   -3, -4};

struct XaState {
    std::int32_t h1 = 0, h2 = 0;  // newest, older
};

// Decodes `frames` frames from d[start..]; appends at most `maxSamples`
// samples to out (frame tails are truncated by the caller slicing).
void decodeXaFrames(ByteSpan d, size_t start, std::uint32_t frames, std::vector<std::int16_t>& out,
                    XaState& st) {
    size_t pos = start;
    for (std::uint32_t f = 0; f < frames; ++f) {
        if (pos >= d.size()) break;
        unsigned char info = static_cast<unsigned char>(d[pos]);
        if (info == 0xEE) {
            if (pos + 61 > d.size()) break;
            for (int k = 0; k < 28; ++k)
                out.push_back(s16beAt(d, pos + 5 + static_cast<size_t>(k) * 2));
            st.h2 = out[out.size() - 2];
            st.h1 = out[out.size() - 1];
            pos += 61;
        } else {
            if (pos + 15 > d.size()) break;
            int idx = info >> 4;
            std::int32_t c1 = kXaTable[idx];
            std::int32_t c2 = kXaTable[idx + 4];
            int shift = (info & 0xF) + 8;
            for (int k = 0; k < 28; ++k) {
                unsigned char b = static_cast<unsigned char>(d[pos + 1 + static_cast<size_t>(k / 2)]);
                int nib = (k % 2 == 0) ? (b >> 4) : (b & 0xF);
                if (nib >= 8) nib -= 16;
                std::int32_t delta = nib << (28 - shift);
                std::int32_t s = (delta + c1 * st.h1 + c2 * st.h2) >> 8;
                s = std::clamp(s, -32768, 32767);
                out.push_back(static_cast<std::int16_t>(s));
                st.h2 = st.h1;
                st.h1 = s;
            }
            pos += 15;
        }
    }
}

DecodedAudio finishAudio(const PtHeader& h, const std::vector<std::vector<std::int16_t>>& perChan) {
    DecodedAudio out;
    out.sampleRate = h.sampleRate;
    out.channels = h.channels;
    out.sampleCount = h.sampleCount;
    out.loopStart = std::min(h.loopStart, h.sampleCount);
    out.loopEnd = std::clamp(h.loopEnd, out.loopStart, h.sampleCount);
    out.samples.resize(static_cast<size_t>(h.sampleCount) * static_cast<size_t>(h.channels));
    for (std::uint32_t i = 0; i < h.sampleCount; ++i) {
        for (int c = 0; c < h.channels; ++c) {
            if (c < static_cast<int>(perChan.size()) && i < perChan[c].size())
                out.samples[static_cast<size_t>(i) * static_cast<size_t>(h.channels) +
                            static_cast<size_t>(c)] = perChan[c][i];
        }
    }
    return out;
}

}  // namespace

std::vector<DecodedAudio> decodeAbkSounds(ByteSpan data) {
    std::vector<DecodedAudio> out;
    if (data.size() < 0x24 || !tagIs(data, 0, "ABKC")) return out;
    std::uint32_t bnklOff = u32leAt(data, 0x20);
    if (bnklOff + 0x14 > data.size() || !tagIs(data, bnklOff, "BNKl")) return out;
    std::uint16_t count = u16leAt(data, bnklOff + 6);
    std::uint32_t frames = 0;
    for (std::uint16_t i = 0; i < count; ++i) {
        size_t slot = bnklOff + 0x14 + static_cast<size_t>(i) * 4;
        if (slot + 4 > data.size()) break;
        std::uint32_t rel = u32leAt(data, slot);
        if (rel == 0) continue;  // dummy entry
        size_t headerAt = slot + rel;
        PtHeader h;
        if (headerAt >= data.size() || !parsePt(data, headerAt, data.size(), h)) continue;
        if (h.sampleCount == 0) continue;
        bool ok = true;
        for (int c = 0; c < h.channels; ++c)
            if (!h.hasOffset[static_cast<size_t>(c)]) ok = false;
        if (!ok) continue;
        frames = (h.sampleCount + 27) / 28;
        std::vector<std::vector<std::int16_t>> perChan(static_cast<size_t>(h.channels));
        for (int c = 0; c < h.channels; ++c) {
            size_t at = bnklOff + h.chanOffsets[static_cast<size_t>(c)];
            XaState st;
            if (at < data.size()) decodeXaFrames(data, at, frames, perChan[static_cast<size_t>(c)], st);
            perChan[static_cast<size_t>(c)].resize(h.sampleCount);
        }
        out.push_back(finishAudio(h, perChan));
    }
    return out;
}

bool decodeSchlSegment(ByteSpan data, DecodedAudio& out) {
    if (data.size() < 16 || !tagIs(data, 0, "SCHl")) return false;
    std::uint32_t segSize = u32leAt(data, 4);
    if (segSize < 16 || segSize > data.size()) return false;
    size_t segEnd = segSize;
    PtHeader h;
    if (!parsePt(data, 8, segEnd, h)) return false;
    auto fieldU32 = [&h](ByteSpan d, size_t at) {
        return h.bigEndian ? u32beAt(d, at) : u32leAt(d, at);
    };
    std::vector<std::vector<std::int16_t>> perChan(static_cast<size_t>(h.channels));
    std::vector<XaState> states(static_cast<size_t>(h.channels));
    size_t pos = segEnd;  // first block after the SCHl header block
    while (pos + 8 <= segEnd) {
        std::uint32_t size = u32leAt(data, pos + 4);
        if (size < 8 || pos + size > segEnd) return false;
        if (tagIs(data, pos, "SCEl")) break;
        if (tagIs(data, pos, "SCDl")) {
            if (size < 12 + 4 * static_cast<std::uint32_t>(h.channels)) return false;
            std::uint32_t samples = fieldU32(data, pos + 8);
            std::uint32_t frames = (samples + 27) / 28;
            for (int c = 0; c < h.channels; ++c) {
                std::uint32_t off = fieldU32(data, pos + 12 + static_cast<size_t>(c) * 4);
                size_t at = pos + 12 + static_cast<size_t>(h.channels) * 4 + off;
                if (at <= segEnd)
                    decodeXaFrames(data, at, frames, perChan[static_cast<size_t>(c)],
                                   states[static_cast<size_t>(c)]);
            }
        }
        pos += size;  // SCCl and any other block: size-walk past it
    }
    if (h.sampleCount == 0) return false;
    out = finishAudio(h, perChan);
    return out.sampleCount > 0;
}

std::vector<std::byte> encodeWavPcm16(const DecodedAudio& audio) {
    std::vector<std::byte> wav;
    auto put32 = [&wav](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) wav.push_back(std::byte{static_cast<unsigned char>(v >> (8 * i))});
    };
    auto put16 = [&wav](std::uint16_t v) {
        wav.push_back(std::byte{static_cast<unsigned char>(v)});
        wav.push_back(std::byte{static_cast<unsigned char>(v >> 8)});
    };
    auto putTag = [&wav](const char* tag) {
        for (int i = 0; i < 4; ++i) wav.push_back(std::byte{static_cast<unsigned char>(tag[i])});
    };
    std::uint32_t dataBytes = static_cast<std::uint32_t>(audio.samples.size() * 2);
    std::uint16_t channels = static_cast<std::uint16_t>(std::max(audio.channels, 1));
    putTag("RIFF");
    put32(36 + dataBytes);
    putTag("WAVE");
    putTag("fmt ");
    put32(16);
    put16(1);  // PCM
    put16(channels);
    put32(static_cast<std::uint32_t>(audio.sampleRate));
    put32(static_cast<std::uint32_t>(audio.sampleRate) * channels * 2);
    put16(channels * 2);
    put16(16);
    putTag("data");
    put32(dataBytes);
    for (std::int16_t s : audio.samples) put16(static_cast<std::uint16_t>(s));
    return wav;
}

}  // namespace nfsmw::assets
