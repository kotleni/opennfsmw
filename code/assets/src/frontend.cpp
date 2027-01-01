// SPDX-License-Identifier: GPL-2.0-only
#include <assets/frontend.hpp>
#include <assets/texture.hpp>
#include <bit>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <fs/archive.hpp>
#include <fs/jdlz.hpp>
#include <utility>

namespace nfsmw::assets {
namespace {

std::uint16_t readU16(std::span<const std::byte> d, size_t off) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(d[off]) |
        (static_cast<std::uint16_t>(static_cast<std::uint8_t>(d[off + 1])) << 8));
}

std::uint32_t readU32(std::span<const std::byte> d, size_t off) {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(d[off])) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d[off + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d[off + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d[off + 3])) << 24);
}

std::uint16_t tag2(char a, char b) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(a) |
        (static_cast<std::uint16_t>(static_cast<std::uint8_t>(b)) << 8));
}

std::string cstrAt(std::span<const std::byte> d, size_t off) {
    std::string out;
    for (size_t i = off; i < d.size() && d[i] != std::byte{0}; ++i)
        out.push_back(static_cast<char>(d[i]));
    return out;
}

// Length-prefixed (NUL included) string with C-string fallback.
std::string lenString(std::span<const std::byte> d, size_t off, std::uint32_t length) {
    if (length > 0 && off + length <= d.size()) {
        std::string out;
        for (size_t i = off; i + 1 < off + length && d[i] != std::byte{0}; ++i)
            out.push_back(static_cast<char>(d[i]));
        return out;
    }
    return off < d.size() ? cstrAt(d, off) : std::string{};
}

std::vector<FrontendSubRecord> parseSubRecords(std::span<const std::byte> payload) {
    std::vector<FrontendSubRecord> out;
    size_t off = 0;
    while (off + 4 <= payload.size()) {
        std::uint16_t tag = readU16(payload, off);
        size_t size = readU16(payload, off + 2);
        if (off + 4 + size > payload.size()) break;  // tolerant: keep what parsed
        FrontendSubRecord rec;
        rec.tag = tag;
        rec.data.assign(payload.begin() + static_cast<long>(off + 4),
                        payload.begin() + static_cast<long>(off + 4 + size));
        out.push_back(std::move(rec));
        off += 4 + size;
    }
    return out;
}

const FrontendSubRecord* findRecord(const std::vector<FrontendSubRecord>& records,
                                    std::uint16_t tag) {
    for (const auto& rec : records)
        if (rec.tag == tag) return &rec;
    return nullptr;
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string parseUtf16Le(std::span<const std::byte> payload) {
    std::string out;
    for (size_t i = 0; i + 2 <= payload.size(); i += 2) {
        std::uint32_t unit = readU16(payload, i);
        if (unit == 0) break;
        std::uint32_t cp = unit;
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 4 <= payload.size()) {
            std::uint32_t low = readU16(payload, i + 2);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            } else {
                cp = 0xFFFD;
            }
        } else if (unit >= 0xD800 && unit <= 0xDFFF) {
            cp = 0xFFFD;
        }
        appendUtf8(out, cp);
    }
    return out;
}

// Mi/MC headers followed by Ri/Ru/Rt route triples.
std::vector<FrontendMessageBlock> parseMessages(const std::vector<FrontendSubRecord>& records) {
    std::vector<FrontendMessageBlock> blocks;
    FrontendRoute current;
    bool routeActive = false;
    auto ensureBlock = [&] {
        if (blocks.empty()) blocks.push_back({});
    };
    auto flushRoute = [&] {
        if (!routeActive) return;
        ensureBlock();
        blocks.back().routes.push_back(current);
        current = {};
        routeActive = false;
    };
    for (const auto& rec : records) {
        if (rec.tag == tag2('M', 'i')) {
            flushRoute();
            FrontendMessageBlock block;
            block.hashMi = rec.word(0);
            blocks.push_back(std::move(block));
        } else if (rec.tag == tag2('M', 'C')) {
            ensureBlock();
            blocks.back().declaredCount = rec.word(0);
        } else if (rec.tag == tag2('R', 'i')) {
            flushRoute();
            ensureBlock();
            current = {rec.word(0), 0, 0};
            routeActive = true;
        } else if (rec.tag == tag2('R', 'u')) {
            ensureBlock();
            if (!routeActive) {
                current = {};
                routeActive = true;
            }
            current.hashRu = rec.word(0);
        } else if (rec.tag == tag2('R', 't')) {
            ensureBlock();
            if (!routeActive) {
                current = {};
                routeActive = true;
            }
            current.valueRt = rec.word(0);
            flushRoute();
        } else {
            flushRoute();
            ensureBlock();
            blocks.back().extraRecords.push_back(rec);
        }
    }
    flushRoute();
    return blocks;
}

FrontendPrimitive parsePrimitive(std::span<const std::byte> payload) {
    FrontendPrimitive prim;
    prim.records = parseSubRecords(payload);
    for (const auto& rec : prim.records) {
        if (rec.tag == tag2('S', 'h'))
            prim.shapeHash = rec.word(0);
        else if (rec.tag == tag2('F', 'I'))
            prim.images.push_back({rec.word(0), rec.word(1)});
        else if (rec.tag == tag2('T', 'o'))
            prim.transformWords.push_back(rec.word(0));
    }
    return prim;
}

// Tagged chunk tree inside a decompressed screen: [u32 tag][u32 size]
// framing, container bit = bit31 of the stored tag (top byte).
struct TagNode {
    std::uint32_t stored = 0;
    std::span<const std::byte> payload;
    std::vector<TagNode> children;
};

bool tagEq(const TagNode& node, const char* name) {
    auto pack = [](const char* s, size_t count) {
        std::uint32_t v = 0;
        for (size_t i = 0; i < count; ++i)
            v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(s[i])) << (8 * i);
        return v;
    };
    size_t len = std::strlen(name);
    if (len == 4) return node.stored == pack(name, 4);
    return (node.stored & 0x00FFFFFFu) == pack(name, len);
}

std::vector<TagNode> parseTagRange(std::span<const std::byte> data, size_t start, size_t end,
                                   int depth) {
    std::vector<TagNode> out;
    size_t off = start;
    while (off + 8 <= end && off + 8 <= data.size()) {
        std::uint32_t stored = readU32(data, off);
        std::uint32_t size = readU32(data, off + 4);
        size_t payloadStart = off + 8;
        size_t avail = end > payloadStart ? end - payloadStart : 0;
        size_t len = size <= avail ? size : avail;
        bool clamped = size > avail;
        TagNode node;
        node.stored = stored;
        node.payload = data.subspan(payloadStart, len);
        bool container = (stored & 0x80000000u) != 0 && size > 0 && depth < 8;
        if (container)
            node.children = parseTagRange(data, payloadStart, payloadStart + len, depth + 1);
        out.push_back(std::move(node));
        if (clamped) break;  // tolerant: incomplete tail, keep what parsed
        off = payloadStart + size;
    }
    return out;
}

void decodeDescriptor(FrontendObject& obj) {
    auto wordOf = [&](char a, char b) -> std::optional<std::uint32_t> {
        const FrontendSubRecord* rec = findRecord(obj.descriptorRecords, tag2(a, b));
        if (!rec) return std::nullopt;
        return rec->word(0);
    };
    if (auto v = wordOf('O', 't')) obj.typeOt = *v;
    if (auto v = wordOf('O', 'h')) obj.hashOh = *v;
    const FrontendSubRecord* opRec = findRecord(obj.descriptorRecords, tag2('O', 'P'));
    if (opRec) obj.hashOP = opRec->word(0);
    if (opRec && opRec->data.size() >= 16) obj.resourceIndex = opRec->word(3);
    obj.paramPA = wordOf('P', 'A');
    if (const FrontendSubRecord* rec = findRecord(obj.descriptorRecords, tag2('S', 'A')))
        obj.stateSA = rec->data;
    obj.hashSH = wordOf('S', 'H');
    obj.ifWord = wordOf('I', 'f');
    obj.sbWord = wordOf('S', 'b');
    obj.sjWord = wordOf('S', 'j');
    obj.slWord = wordOf('S', 'l');
    obj.swWord = wordOf('S', 'w');
    if (const FrontendSubRecord* rec = findRecord(obj.descriptorRecords, tag2('S', 't')))
        obj.text = parseUtf16Le(rec->data);
}

FrontendObject parseObject(const TagNode& node) {
    FrontendObject obj;
    for (const auto& child : node.children) {
        if (tagEq(child, "ObjD")) {
            obj.descriptorRecords = parseSubRecords(child.payload);
        } else if (tagEq(child, "Scrp")) {
            FrontendPrimitive prim = parsePrimitive(child.payload);
            obj.shapeHashes.push_back(prim.shapeHash);
            obj.imageRefs.insert(obj.imageRefs.end(), prim.images.begin(), prim.images.end());
            obj.transformWords.insert(obj.transformWords.end(), prim.transformWords.begin(),
                                      prim.transformWords.end());
            obj.primitives.push_back(std::move(prim));
        } else if (tagEq(child, "MsgR")) {
            obj.hasMessages = true;
            auto blocks = parseMessages(parseSubRecords(child.payload));
            obj.messages.insert(obj.messages.end(), blocks.begin(), blocks.end());
        }
    }
    decodeDescriptor(obj);
    return obj;
}

void parseResources(FrontendScreen& screen, const TagNode& resNode) {
    for (const auto& child : resNode.children) {
        if (tagEq(child, "RsNm")) {
            std::string current;
            for (std::byte b : child.payload) {
                if (b == std::byte{0}) {
                    if (!current.empty()) screen.resources.push_back(current);
                    current.clear();
                } else {
                    current.push_back(static_cast<char>(b));
                }
            }
            if (!current.empty()) screen.resources.push_back(current);
        } else if (tagEq(child, "RsRq") && child.payload.size() >= 4) {
            std::uint32_t count = readU32(child.payload, 0);
            for (std::uint32_t i = 0; i < count; ++i) {
                size_t off = 4 + static_cast<size_t>(i) * 24;
                if (off + 24 > child.payload.size()) break;
                screen.resourceRequests.push_back({readU32(child.payload, off),
                                                   readU32(child.payload, off + 4),
                                                   readU32(child.payload, off + 8)});
            }
        }
    }
}

std::optional<FrontendScreen> parseScreen(std::span<const std::byte> data) {
    if (data.size() < 8) return std::nullopt;
    std::uint32_t topSize = readU32(data, 4);
    size_t end = data.size();
    if (topSize > 0 && 8ull + topSize < data.size()) end = 8 + static_cast<size_t>(topSize);
    auto roots = parseTagRange(data, 8, end, 0);

    FrontendScreen screen;
    for (const auto& node : roots) {
        if (tagEq(node, "PkHd")) {
            const auto& pl = node.payload;
            if (pl.size() >= 24) {
                screen.resourceCount = readU32(pl, 8);
                screen.pkhdWord3 = readU32(pl, 12);
                std::uint32_t nameLen = readU32(pl, 16);
                std::uint32_t pathLen = readU32(pl, 20);
                screen.name = lenString(pl, 24, nameLen);
                size_t pathOff =
                    24 + (nameLen > 0 && 24ull + nameLen <= pl.size() ? nameLen
                                                                      : screen.name.size() + 1);
                screen.sourcePath = lenString(pl, pathOff, pathLen);
            }
        } else if (tagEq(node, "TypS")) {
            screen.typeData.assign(node.payload.begin(), node.payload.end());
        } else if (tagEq(node, "Res")) {
            parseResources(screen, node);
        } else if (tagEq(node, "Obj")) {
            for (const auto& child : node.children) {
                if (tagEq(child, "Butn")) {
                    if (child.payload.size() >= 4) screen.buttonWord = readU32(child.payload, 0);
                } else if (tagEq(child, "FOb")) {
                    screen.objects.push_back(parseObject(child));
                }
            }
        } else if (tagEq(node, "PkgR")) {
            screen.packageMessages = parseMessages(parseSubRecords(node.payload));
        } else if (tagEq(node, "Targ")) {
            screen.targetRecords = parseSubRecords(node.payload);
        }
    }
    return screen;
}

// Three packed C-strings starting at off (name block layout in 0x30201).
std::vector<std::string> cstrSeq(std::span<const std::byte> payload, size_t off) {
    std::vector<std::string> out;
    size_t pos = off;
    for (int i = 0; i < 3 && pos < payload.size(); ++i) {
        size_t end = pos;
        while (end < payload.size() && payload[end] != std::byte{0}) ++end;
        out.push_back(cstrAt(payload, pos));
        pos = end + 1;
    }
    return out;
}
}  // namespace
std::optional<FrontendFont> parseFont(std::span<const std::byte> payload) {
    if (payload.size() < 512) return std::nullopt;
    FrontendFont font;
    auto block0 = cstrSeq(payload, 0);
    if (!block0.empty()) font.name = block0[0];
    if (block0.size() > 2) font.binName = block0[2];
    if (payload.size() > 256) {
        auto block1 = cstrSeq(payload, 256);
        if (block1.size() > 2) font.bitmapName = block1[2];
    }

    size_t fntf = payload.size();
    for (size_t i = 0; i + 4 <= payload.size(); ++i) {
        if (std::memcmp(payload.data() + i, "FNTF", 4) == 0) {
            fntf = i;
            break;
        }
    }
    if (fntf == payload.size() || fntf + 128 > payload.size()) return std::nullopt;

    // Header: glyph count at +10 (u16), glyph-table bytes at +24 (u32,
    // including this 128-byte header); 16-byte records follow it.
    size_t glyphBytes = readU32(payload, fntf + 24);
    size_t count = readU16(payload, fntf + 10);
    size_t avail = (payload.size() - (fntf + 128)) / 16;
    if (glyphBytes >= 128)
        count = count < (glyphBytes - 128) / 16 ? count : (glyphBytes - 128) / 16;
    if (count > avail) count = avail;
    for (size_t i = 0; i < count; ++i) {
        size_t off = fntf + 128 + i * 16;
        FrontendGlyph glyph;
        glyph.code = readU16(payload, off);
        glyph.width = static_cast<std::uint8_t>(payload[off + 2]);
        glyph.height = static_cast<std::uint8_t>(payload[off + 3]);
        glyph.atlasX = readU16(payload, off + 4);
        glyph.atlasY = readU16(payload, off + 6);
        glyph.bearingX = static_cast<std::int8_t>(static_cast<std::uint8_t>(payload[off + 9]));
        glyph.topOffset = static_cast<std::uint8_t>(payload[off + 10]);
        glyph.unknown11 = static_cast<std::uint8_t>(payload[off + 11]);
        glyph.unknown12 = readU16(payload, off + 12);
        glyph.advance = readU16(payload, off + 14);
        font.glyphs.push_back(glyph);
    }
    return font;
}

std::uint32_t FrontendSubRecord::word(size_t index) const {
    size_t off = index * 4;
    if (off + 4 > data.size()) return 0;
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[off])) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[off + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[off + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(data[off + 3])) << 24);
}

std::vector<std::uint32_t> FrontendSubRecord::words() const {
    std::vector<std::uint32_t> out;
    for (size_t i = 0; i * 4 + 4 <= data.size(); ++i) out.push_back(word(i));
    return out;
}

std::vector<float> FrontendSubRecord::floats() const {
    std::vector<float> out;
    for (std::uint32_t w : words()) out.push_back(std::bit_cast<float>(w));
    return out;
}

std::optional<FrontendData> loadFrontend(const fs::IFileSystem& fileSystem) {
    auto bytes = fileSystem.read("FRONTEND/FrontB.lzc");
    if (!bytes) return std::nullopt;
    auto archive = fs::openArchiveFromMemory(*bytes, "FrontB.lzc");
    if (!archive) return std::nullopt;
    FrontendData out;
    out.textures = parseTextures(*archive);
    for (size_t i = 0; i < archive->entries().size(); ++i) {
        std::uint32_t type = archive->entries()[i].typeId & 0x7FFFFFFFu;
        if (type != 0x30210 && type != 0x30201) continue;
        auto payload = archive->read(i);
        if (!payload) continue;
        if (type == 0x30201) {
            if (auto font = parseFont(*payload); font)
                out.fonts.push_back(std::move(*font));
            else
                core::logWarn(std::format("frontend: cannot parse font chunk {}", i));
            continue;
        }
        if (payload->size() < 8 || std::memcmp(payload->data() + 4, "JDLZ", 4) != 0) {
            core::logWarn(std::format("frontend: skipping screen chunk {} (unsupported codec)", i));
            ++out.skippedScreenChunks;
            continue;
        }
        auto plain = fs::decompressJdlz(
            std::span<const std::byte>(payload->data() + 4, payload->size() - 4));
        if (!plain) {
            core::logWarn(std::format("frontend: skipping screen chunk {} (bad JDLZ)", i));
            ++out.skippedScreenChunks;
            continue;
        }
        auto screen = parseScreen(*plain);
        if (!screen) {
            ++out.skippedScreenChunks;
            continue;
        }
        if (screen->name.empty()) {
            core::logWarn(std::format("frontend: screen chunk {} has no PkHd name", i));
            ++out.skippedScreenChunks;
            continue;
        }
        std::string key = screen->name;
        if (!out.screens.emplace(key, std::move(*screen)).second)
            core::logWarn(std::format("frontend: duplicate screen name {}", key));
    }
    // Global screens (loading/pause) live in the thin/wide bundles as raw or
    // JDLZ 0x30203/0x30210 leaves; FrontB names win on duplicates.
    for (const char* bundlePath :
         {"GLOBAL/THINSCREEN_GLOBAL.BUN", "GLOBAL/WIDESCREEN_GLOBAL.BUN"}) {
        auto bundle = fs::openArchive(fileSystem, bundlePath);
        if (!bundle) continue;
        for (size_t i = 0; i < bundle->entries().size(); ++i) {
            std::uint32_t type = bundle->entries()[i].typeId & 0x7FFFFFFFu;
            if (type != 0x30203 && type != 0x30210) continue;
            auto payload = bundle->read(i);
            if (!payload) continue;
            std::optional<FrontendScreen> screen;
            if (type == 0x30203) {
                screen = parseScreen(*payload);
            } else if (payload->size() >= 8 && std::memcmp(payload->data() + 4, "JDLZ", 4) == 0) {
                if (auto plain = fs::decompressJdlz(
                        std::span<const std::byte>(payload->data() + 4, payload->size() - 4)))
                    screen = parseScreen(*plain);
            }
            if (screen && !screen->name.empty()) {
                std::string key = screen->name;
                out.screens.emplace(key, std::move(*screen));
            } else {
                ++out.skippedScreenChunks;
            }
        }
    }
    synthesizeVariantTextures(out, fileSystem);
    if (out.screens.empty() && out.fonts.empty() && out.textures.empty()) return std::nullopt;
    return out;
}

}  // namespace nfsmw::assets
