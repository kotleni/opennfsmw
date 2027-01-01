// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <assets/texture.hpp>
#include <cstddef>
#include <cstdint>
#include <fs/file_system.hpp>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nfsmw::assets {

// One [u16 tag][u16 size] subrecord as found in ObjD/Scrp/MsgR/PkgR/Targ
// payloads. Tag packs its two characters little-endian ('O','t' -> 0x746f).
struct FrontendSubRecord {
    std::uint16_t tag = 0;
    std::vector<std::byte> data;  // payload bytes, size field excluded

    std::uint32_t word(size_t index) const;  // 0 when the word is out of range
    std::vector<std::uint32_t> words() const;
    std::vector<float> floats() const;
};

// FI payload: two raw words (kind/flags word + index word in FrontB).
struct FrontendImageRef {
    std::uint32_t word0 = 0;
    std::uint32_t word1 = 0;
};

// One Scrp primitive block within an object.
struct FrontendPrimitive {
    std::uint32_t shapeHash = 0;                // Sh word0
    std::vector<FrontendSubRecord> records;     // Sh, Sc?, then FI/To/Kd groups, EV?
    std::vector<FrontendImageRef> images;       // every FI record, in order
    std::vector<std::uint32_t> transformWords;  // every To word, in order
};

// One Ri/Ru/Rt triple from a MsgR/PkgR route list.
struct FrontendRoute {
    std::uint32_t idRi = 0;
    std::uint32_t hashRu = 0;
    std::uint32_t valueRt = 0;
};

// An Mi/MC header plus the route triples that follow it.
struct FrontendMessageBlock {
    std::uint32_t hashMi = 0;
    std::uint32_t declaredCount = 0;  // MC word: route triples in this block
    std::vector<FrontendRoute> routes;
    std::vector<FrontendSubRecord> extraRecords;  // anything else (e.g. rare Rs)
};

// One FOb widget/object. Decoded scalars are first occurrences of their
// ObjD subrecords; everything is also kept verbatim in descriptorRecords.
struct FrontendObject {
    std::uint32_t typeOt = 0;              // Ot word (widget type id)
    std::uint32_t hashOh = 0;              // Oh word
    std::uint32_t hashOP = 0;              // OP word0 (other objects reference it via PA)
    std::optional<std::uint32_t> paramPA;  // PA word when present (4 bytes in FrontB)
    std::optional<std::uint32_t>
        resourceIndex;                    // OP word3: index into the screen's resources (RsNm)
    std::vector<std::byte> stateSA;       // SA payload verbatim (68/84 bytes in FrontB)
    std::optional<std::uint32_t> hashSH;  // SH word (hash candidate, kept raw)
    std::optional<std::uint32_t> ifWord;  // If word when present
    std::optional<std::uint32_t> sbWord;  // Sb word when present
    std::optional<std::uint32_t> sjWord;  // Sj word when present
    std::optional<std::uint32_t> slWord;  // Sl word when present
    std::optional<std::uint32_t> swWord;  // Sw word when present
    std::optional<std::string> text;      // St payload decoded from UTF-16LE when present

    std::vector<FrontendSubRecord> descriptorRecords;  // every ObjD subrecord
    std::vector<FrontendPrimitive> primitives;         // Scrp blocks in order
    std::vector<FrontendMessageBlock> messages;        // MsgR blocks
    bool hasMessages = false;                          // an MsgR block is present under this object

    // Aggregated across primitives, in file order.
    std::vector<std::uint32_t> shapeHashes;     // Sh word0 of each primitive
    std::vector<FrontendImageRef> imageRefs;    // every FI across primitives
    std::vector<std::uint32_t> transformWords;  // every To word across primitives
};

// One 24-byte RsRq request record (first three words decoded).
struct FrontendResourceRequest {
    std::uint32_t hash = 0;
    std::uint32_t nameOffset = 0;  // offset into the RsNm payload
    std::uint32_t thirdWord = 0;
};

struct FrontendScreen {
    std::string name;                    // PkHd name, e.g. "MainMenu.fng"
    std::string sourcePath;              // PkHd source path
    std::uint32_t resourceCount = 0;     // PkHd word2 (== resources.size() in FrontB)
    std::uint32_t pkhdWord3 = 0;         // PkHd word3, undecoded
    std::vector<std::string> resources;  // RsNm NUL-separated list
    std::vector<FrontendResourceRequest> resourceRequests;  // RsRq records
    std::optional<std::uint32_t> buttonWord;                // Butn payload word at the Obj root
    std::vector<std::byte> typeData;                        // TypS payload verbatim
    std::vector<FrontendObject> objects;                    // FOb objects in order
    std::vector<FrontendMessageBlock> packageMessages;      // PkgR blocks
    std::vector<FrontendSubRecord> targetRecords;           // Targ subrecords (Tc/Mt)
};

// One 16-byte FNTF glyph record. Atlas rect is (atlasX, atlasY, width,
// height) in the font's bitmap; advance is the pen step.
struct FrontendGlyph {
    std::uint16_t code = 0;       // +0 char code
    std::uint8_t width = 0;       // +2 ink width in atlas pixels
    std::uint8_t height = 0;      // +3 ink height in atlas pixels
    std::uint16_t atlasX = 0;     // +4 atlas origin x
    std::uint16_t atlasY = 0;     // +6 atlas origin y
    std::int8_t bearingX = 0;     // +9 signed bearing (byte +8 is 0 in FrontB)
    std::uint8_t topOffset = 0;   // +10 ink top offset from the glyph cell top
    std::uint8_t unknown11 = 0;   // +11 undecoded
    std::uint16_t unknown12 = 0;  // +12 undecoded
    std::uint16_t advance = 0;    // +14 advance width
};

struct FrontendFont {
    std::string name;                   // internal font name (first name block)
    std::string binName;                // companion .bin file name (first block)
    std::string bitmapName;             // atlas bitmap file name (second block)
    std::vector<FrontendGlyph> glyphs;  // FNTF glyph records
};

struct FrontendData {
    std::map<std::string, FrontendScreen> screens;  // keyed by PkHd name
    std::vector<DecodedTexture> textures;           // 0x33300000 bundles via parseTextures
    std::vector<FrontendFont> fonts;                // 0x30201 packages
    int skippedScreenChunks = 0;  // 0x30210 leaves with unsupported/undecodable codec
};

// One car available in the frontend vehicle lists (from FE_ATTRIB):
// collection name (lowercase car key), manufacturer and region
// collection names, and list cost.
struct FrontendVehicle {
    std::string name;
    std::string manufacturer;
    std::string region;
    std::int32_t cost = 0;
};

// Parses one 0x30201 font package payload (also used for GLOBALA.BUN fonts).
std::optional<FrontendFont> parseFont(std::span<const std::byte> payload);

// Reads the vehicle inventory from GLOBAL/FE_ATTRIB.bin using class
// definitions from GLOBAL/attributes.bin (multi-pack VPAK): the
// vehicles root's region -> manufacturer -> car collection tree.
std::vector<FrontendVehicle> loadFrontendVehicles(const fs::IFileSystem& fileSystem);

// One EA TRAX soundtrack entry (ticker lines are title, artist, album).
struct MusicTrack {
    std::string title;
    std::string artist;
    std::string album;
};

// Reads the TRAX track list from a GLOBAL/attributes.bin VPAK image, in
// load order. Declared here (not vpak.hpp) because the frontend runner,
// which includes this header, owns the ticker consumer. The track
// collections are StringKey-layout collections whose root ("default")
// carries the field-name strings Artist1/SongName1/Song1/Defplay1 at the
// same layout slots the track collections carry their values; children
// of that root, in layout order, are the tracks. Falls back to scanning
// the string blob after the field-name anchor when the VPAK structure
// is not recognised (best effort: reused/empty strings are then missed).
std::vector<MusicTrack> loadMusicTracks(std::span<const std::byte> vpakData);

// Synthesizes texture records for Ot1 objects whose Oh hash is not a
// texture record hash (editor variant instances): the record is cloned
// from the texture named by the object's OP resource (RsNm entry), with
// hash set to Oh. Called by loadFrontend; sources are the FrontB
// textures plus GLOBAL/GlobalB.lzc and GLOBAL/GLOBALA.BUN.
void synthesizeVariantTextures(FrontendData& data, const fs::IFileSystem& fileSystem);

// Loads FRONTEND/FrontB.lzc from the game filesystem: decompresses the
// JDLZ wrapper, parses the inner chunk stream, decodes its texture
// bundles, 0x30201 font packages and 0x30210 screens. Returns nullopt
// when the file is missing or yields no screens, fonts or textures.
// Screen leaves whose codec is not JDLZ are skipped and counted.
std::optional<FrontendData> loadFrontend(const fs::IFileSystem& fileSystem);

}  // namespace nfsmw::assets
