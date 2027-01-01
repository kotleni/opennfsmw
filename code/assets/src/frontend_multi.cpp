// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <assets/frontend.hpp>
#include <assets/texture.hpp>
#include <cctype>
#include <format>
#include <fs/archive.hpp>
#include <unordered_map>
#include <unordered_set>

namespace nfsmw::assets {
namespace {

// Script hash over the name with case folded to upper, separators kept
// (texture record hashes use this form, e.g. "MW_GRIT_01").
std::uint32_t scriptHashUpper(const std::string& text) {
    std::uint32_t hash = 0xFFFFFFFFu;
    for (char ch : text) {
        auto c = static_cast<unsigned char>(ch);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        hash = hash * 33u + c;
    }
    return hash;
}

std::string upperOf(const std::string& text) {
    std::string out = text;
    for (char& ch : out) {
        auto c = static_cast<unsigned char>(ch);
        if (c >= 'a' && c <= 'z') ch = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

// Resource file name ("MW_GRIT_01.tga") as a texture-record stem.
std::string resourceStem(const std::string& resource) {
    size_t slash = resource.find_last_of("\\/");
    std::string base = slash == std::string::npos ? resource : resource.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return upperOf(base);
}

}  // namespace

void synthesizeVariantTextures(FrontendData& data, const fs::IFileSystem& fileSystem) {
    // Clone sources: the FrontB textures already in the data, plus the
    // shared global bundles (same sources the app merges separately).
    // Stable copies: data.textures grows below, so source pointers must
    // not reference it (or the sets while the outer vector reallocates).
    std::vector<std::vector<DecodedTexture>> sourceSets;
    sourceSets.reserve(3);
    sourceSets.push_back(data.textures);
    if (auto bytes = fileSystem.read("GLOBAL/GlobalB.lzc")) {
        if (auto archive = fs::openArchiveFromMemory(*bytes, "GlobalB.lzc"))
            sourceSets.push_back(parseTextures(*archive));
    }
    if (auto archive = fs::openArchive(fileSystem, "GLOBAL/GLOBALA.BUN"))
        sourceSets.push_back(parseTextures(*archive));

    std::vector<const DecodedTexture*> sources;
    for (const auto& set : sourceSets)
        for (const auto& tex : set) sources.push_back(&tex);

    std::unordered_set<std::uint32_t> knownHashes;
    std::unordered_map<std::string, const DecodedTexture*> byName;
    std::unordered_map<std::uint32_t, const DecodedTexture*> byHash;
    for (const DecodedTexture* tex : sources) {
        knownHashes.insert(tex->hash);
        byName.emplace(upperOf(tex->name), tex);
        byHash.emplace(tex->hash, tex);
    }

    std::unordered_set<std::uint32_t> cloned;
    for (auto& [screenName, screen] : data.screens) {
        (void)screenName;
        for (const auto& obj : screen.objects) {
            if (obj.typeOt != 1 || obj.hashOh == 0 || knownHashes.count(obj.hashOh) ||
                cloned.count(obj.hashOh))
                continue;
            if (!obj.resourceIndex || *obj.resourceIndex >= screen.resources.size()) continue;
            const std::string& resource = screen.resources[*obj.resourceIndex];
            if (resource == "(Multi-Textured Image)") continue;  // type 7: no file resource
            size_t dot = resource.find_last_of('.');
            if (dot != std::string::npos && upperOf(resource.substr(dot)) == ".FFN") continue;
            std::string stem = resourceStem(resource);
            const DecodedTexture* source = nullptr;
            if (auto it = byName.find(stem); it != byName.end()) source = it->second;
            if (!source) {
                if (auto it = byHash.find(scriptHashUpper(stem)); it != byHash.end())
                    source = it->second;
            }
            if (!source) continue;
            DecodedTexture clone = *source;
            clone.hash = obj.hashOh;
            clone.name = std::format("{}#{:08x}", source->name, obj.hashOh);
            data.textures.push_back(std::move(clone));
            cloned.insert(obj.hashOh);
            knownHashes.insert(obj.hashOh);
        }
    }
}

}  // namespace nfsmw::assets
