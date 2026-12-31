// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend.hpp>
#include <cmath>
#include <core/log.hpp>
#include <cstring>
#include <format>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace nfsmw::app {
namespace {

std::uint32_t scriptHash(const std::string& text) {
    std::uint32_t h = 0xFFFFFFFFu;
    for (char ch : text) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        h = h * 33u + c;
    }
    return h;
}

std::string normalizeName(const std::string& name) {
    std::string out;
    for (char ch : name) {
        unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            out += static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    return out;
}

float saFloat(const assets::FrontendObject& obj, size_t word) {
    size_t off = word * 4;
    if (off + 4 > obj.stateSA.size()) return 0.0f;
    float f;
    std::memcpy(&f, obj.stateSA.data() + off, 4);
    return f;
}

core::Vec3 quatRotate(const float q[4], const core::Vec3& v) {
    core::Vec3 u{q[0], q[1], q[2]};
    core::Vec3 uv = cross(u, v);
    core::Vec3 uuv = cross(u, uv);
    return v + uv * (q[3] * 2.0f) + uuv * 2.0f;
}

void quatMultiply(const float a[4], const float b[4], float out[4]) {
    out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

struct AbsTransform {
    core::Vec3 pos;
    float quat[4] = {0, 0, 0, 1};
    float scale[3] = {1, 1, 1};
};

render::MeshData quadMesh(const core::Vec3 corners[4], const core::Vec2 uvs[4],
                          const core::Vec3& color, bool transparent) {
    render::MeshData mesh;
    mesh.transparent = transparent;
    for (int i = 0; i < 4; ++i) {
        mesh.positions.push_back(corners[i]);
        mesh.normals.push_back({0, 0, 1});
        mesh.uvs.push_back(uvs[i]);
        mesh.colors.push_back(color);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

}  // namespace

const FrontendRunner::BuiltScreen* FrontendRunner::showScreen(const std::string& name) {
    auto cached = builtByName_.find(name);
    if (cached != builtByName_.end()) return &cached->second;
    const assets::FrontendScreen* screen = nullptr;
    for (const auto& [key, value] : data_->screens) {
        if (key == name || normalizeName(key) == normalizeName(name)) {
            screen = &value;
            break;
        }
    }
    if (!screen) {
        core::logError(std::format("frontend: screen not found: {}", name));
        return nullptr;
    }
    BuiltScreen built;
    built.screen = screen;
    const auto& objs = screen->objects;
    std::unordered_map<std::uint32_t, int> indexByOp;
    for (int i = 0; i < static_cast<int>(objs.size()); ++i) indexByOp[objs[i].hashOP] = i;
    std::vector<AbsTransform> abs(objs.size());
    std::vector<char> absDone(objs.size(), 0);
    std::function<AbsTransform(int, int)> computeAbs = [&](int idx, int depth) -> AbsTransform {
        if (absDone[idx] || depth > 16) return abs[idx];
        const auto& o = objs[idx];
        AbsTransform local;
        local.pos = {saFloat(o, 7), saFloat(o, 8), saFloat(o, 9)};
        for (int k = 0; k < 4; ++k) local.quat[k] = saFloat(o, 10 + k);
        if (o.typeOt != 1) {
            local.scale[0] = saFloat(o, 14);
            local.scale[1] = saFloat(o, 15);
            float sz = saFloat(o, 16);
            local.scale[2] = objs[idx].stateSA.size() >= 68 ? sz : 1.0f;
            if (local.scale[0] == 0.0f) local.scale[0] = 1.0f;
            if (local.scale[1] == 0.0f) local.scale[1] = 1.0f;
        }
        absDone[idx] = 1;
        auto pit = o.paramPA ? indexByOp.find(*o.paramPA) : indexByOp.end();
        if (pit == indexByOp.end()) {
            abs[idx] = local;
            return local;
        }
        AbsTransform parent = computeAbs(pit->second, depth + 1);
        core::Vec3 scaled{local.pos.x * parent.scale[0], local.pos.y * parent.scale[1],
                          local.pos.z * parent.scale[2]};
        AbsTransform out;
        out.pos = parent.pos + quatRotate(parent.quat, scaled);
        quatMultiply(parent.quat, local.quat, out.quat);
        for (int k = 0; k < 3; ++k) out.scale[k] = parent.scale[k] * local.scale[k];
        abs[idx] = out;
        return out;
    };
    for (int i = 0; i < static_cast<int>(objs.size()); ++i) computeAbs(i, 0);

    std::vector<DrawItem> items;
    int unresolvedTex = 0, textItems = 0, hiddenItems = 0;
    for (int i = 0; i < static_cast<int>(objs.size()); ++i) {
        const auto& o = objs[i];
        const AbsTransform& tr = abs[i];
        // Effective alpha: INIT-state colour track (Kd tag packs 'K','d'
        // little-endian as 0x644b), else SA alpha; ancestors multiply.
        auto stateColourAlpha = [&](const assets::FrontendPrimitive& prim, int& alpha) -> bool {
            for (size_t r = 0; r + 1 < prim.records.size(); ++r) {
                if (prim.records[r].tag == 0x6f54 && prim.records[r].word(0) == 0 &&
                    prim.records[r + 1].tag == 0x644b) {
                    alpha = static_cast<int>(prim.records[r + 1].word(4) & 0xFF);
                    return true;
                }
            }
            return false;
        };
        auto ownInitAlpha = [&](const assets::FrontendObject& obj, bool ignoreSc) -> int {
            int saAlpha =
                obj.stateSA.size() > 12 ? static_cast<unsigned char>(obj.stateSA[12]) : 255;
            for (const auto& prim : obj.primitives) {
                if (prim.shapeHash != scriptHash("INIT")) continue;
                if (!ignoreSc && screen->name.find("Loading") == std::string::npos) {
                    // INIT Sc follow-on to an alpha-0 state starts hidden.
                    for (const auto& rec : prim.records) {
                        if (rec.tag != 0x6353) continue;  // 'Sc'
                        for (const auto& target : obj.primitives) {
                            int ta = 0;
                            if (target.shapeHash == rec.word(0) && stateColourAlpha(target, ta) &&
                                ta == 0)
                                return 0;
                        }
                    }
                }
                int a = 0;
                if (stateColourAlpha(prim, a)) return a;
            }
            return saAlpha;
        };
        float effAlpha = 1.0f;
        bool forceHidden = false;
        bool forceShow = false;
        {
            int cur = i;
            for (int depth = 0; depth < 16 && cur >= 0; ++depth) {
                if (forceHiddenOps_.count(objs[static_cast<size_t>(cur)].hashOP))
                    forceHidden = true;
                // MainMenu: prompt-bar variant (OP ea545) duplicates the always-on
                // Game Stats/Quit button containers at the same spot; keep buttons.
                if (screen->name == "MainMenu.fng" &&
                    objs[static_cast<size_t>(cur)].hashOP == 0xea545)
                    forceHidden = true;
                if (forceShowOp_ != 0 && objs[static_cast<size_t>(cur)].hashOP == forceShowOp_)
                    forceShow = true;
                effAlpha *= ownInitAlpha(objs[static_cast<size_t>(cur)], forceShow) / 255.0f;
                auto pit = objs[static_cast<size_t>(cur)].paramPA
                               ? indexByOp.find(*objs[static_cast<size_t>(cur)].paramPA)
                               : indexByOp.end();
                cur = pit == indexByOp.end() ? -1 : pit->second;
            }
        }
        if (o.typeOt == 1 && std::abs(saFloat(o, 14) * tr.scale[0]) >= 800.0f &&
            std::abs(saFloat(o, 15) * tr.scale[1]) >= 400.0f)
            built.hasBackdrop = true;  // fullscreen viewport slot (3D backdrop)
        built.backdropZ = tr.pos.z;
        if (forceHidden || effAlpha <= 0.001f || tr.scale[2] == 0.0f) {
            ++hiddenItems;
            continue;
        }
        core::Vec3 tint{static_cast<float>(static_cast<unsigned char>(o.stateSA[0])) / 255.0f,
                        o.stateSA.size() > 4
                            ? static_cast<float>(static_cast<unsigned char>(o.stateSA[4])) / 255.0f
                            : 1.0f,
                        o.stateSA.size() > 8
                            ? static_cast<float>(static_cast<unsigned char>(o.stateSA[8])) / 255.0f
                            : 1.0f};
        auto placeQuad = [&](const core::Vec3 corners[4], const core::Vec2 uvs[4],
                             std::uint64_t tex, bool transparent) {
            DrawItem item;
            auto mesh = quadMesh(corners, uvs, tint, transparent);
            mesh.opacity = effAlpha;
            item.mesh = renderer_->uploadMesh(mesh);
            item.texture = tex;
            item.z = tr.pos.z;
            item.typeOt = static_cast<int>(o.typeOt);
            item.order = i;
            items.push_back(item);
        };
        if (o.typeOt == 1) {
            float w = saFloat(o, 14), h = saFloat(o, 15);
            if (w == 0.0f || h == 0.0f) continue;
            float ru = saFloat(o, 19), rv = saFloat(o, 20);
            if (ru == 0.0f) ru = 1.0f;
            if (rv == 0.0f) rv = 1.0f;
            core::Vec3 local[4] = {
                {-w / 2, -h / 2, 0}, {w / 2, -h / 2, 0}, {w / 2, h / 2, 0}, {-w / 2, h / 2, 0}};
            core::Vec3 corners[4];
            for (int k = 0; k < 4; ++k) {
                core::Vec3 scaled{local[k].x * tr.scale[0], local[k].y * tr.scale[1], 0};
                corners[k] = tr.pos + quatRotate(tr.quat, scaled);
                corners[k].z = 0.0f;  // painter order controls depth, not design z
            }
            // Same corner/UV convention as the (correct) text path.
            if (o.hashOh == 0xb04669e3u) {  // MainMenu centre selected-option slot
                built.hasCentreIcon = true;
                built.centreX0 = tr.pos.x - w * tr.scale[0] * 0.5f;
                built.centreY0 = tr.pos.y - h * tr.scale[1] * 0.5f;
                built.centreX1 = tr.pos.x + w * tr.scale[0] * 0.5f;
                built.centreY1 = tr.pos.y + h * tr.scale[1] * 0.5f;
            }
            core::Vec2 uvs[4] = {{0, 0}, {ru, 0}, {ru, rv}, {0, rv}};
            std::uint64_t tex = textureForResource(*screen, o.hashOh);
            if (tex == 0) {
                ++unresolvedTex;
                // Missing texture: keep solid-fill overlays (If>=1 or dark tint
                // backdrops/boxes), skip textured images instead of solid blocks.
                bool smallQuad = std::abs(w * tr.scale[0]) <= 16.0f &&
                                 std::abs(h * tr.scale[1]) <= 16.0f &&
                                 std::max({tint.x, tint.y, tint.z}) < 0.9f;
                bool solidFill = o.ifWord.value_or(0) >= 1 || smallQuad ||
                                 std::max({tint.x, tint.y, tint.z}) < 0.35f;
                if (!solidFill) continue;
            }
            placeQuad(corners, uvs, tex, true);
        } else if (o.typeOt == 2) {
            const bool isNameField = o.hashSH && *o.hashSH == 0xd035e237u;
            std::uint32_t style = o.sjWord.value_or(0);
            int viewIdx = (style == 6) ? titleFontView_
                                       : (bodyFontView_ >= 0 ? bodyFontView_ : titleFontView_);
            if (o.text && *o.text == "Option title") {
                built.hasOptionTitle = true;
                built.optionTitlePos = tr.pos;
                built.optionTitleScale = tr.scale[0];
            }
            if (isNameField) {
                built.hasNameField = true;
                built.nameFieldPos = tr.pos;
                built.nameFieldScaleX = tr.scale[0];
                built.nameFieldScaleY = tr.scale[1];
                built.nameFieldFont = viewIdx;
            }
            if (viewIdx < 0) continue;
            const FontView& view = fontViews_[static_cast<size_t>(viewIdx)];
            if (view.texture == 0) {
                ++unresolvedTex;
                continue;
            }
            if (isNameField) continue;  // runner draws typed text there
            // Editor placeholder texts are runtime slots (option title, buttons).
            if (o.text && (*o.text == "Option title" || *o.text == "Button 1" ||
                           *o.text == "Button 2" || *o.text == "Button 3"))
                continue;
            std::string text = textForObject(o);
            if (text.empty()) continue;
            float ts = saFloat(o, 14);
            if (ts == 0.0f) ts = 1.0f;
            float tsy = saFloat(o, 15);
            if (tsy == 0.0f) tsy = ts;
            float parentScaleX = tr.scale[0] / ts;
            float parentScaleY = tr.scale[1] / tsy;
            auto findGlyph = [&](unsigned char ch) -> const assets::FrontendGlyph* {
                auto it = view.glyphs.find(ch);
                if (it != view.glyphs.end()) return it->second;
                if (ch >= 'a' && ch <= 'z') {
                    auto up = view.glyphs.find(static_cast<unsigned char>(ch - 'a' + 'A'));
                    if (up != view.glyphs.end()) return up->second;
                }
                return nullptr;
            };
            float total = 0.0f;
            for (unsigned char ch : text) {
                if (const auto* g = findGlyph(ch)) total += g->advance * ts;
            }
            float startX = tr.pos.x;
            float wrapW0 = o.swWord.value_or(0);
            if (style == 6 && wrapW0 == 0)
                startX -= total * parentScaleX;  // Sj6 label with no box: right-aligned
            else if (style == 1 || style == 5 || style == 6)
                startX -= total * 0.5f * parentScaleX;
            else if (style == 2)
                startX -= total * parentScaleX;
            float wrapW = o.swWord.value_or(0);
            float penX = startX, penY = tr.pos.y;
            render::MeshData mesh;
            mesh.transparent = true;
            mesh.opacity = effAlpha;
            for (unsigned char ch : text) {
                if (ch == '\n') {
                    penX = startX;
                    penY += view.cellH * 1.25f * ts * parentScaleY;
                    continue;
                }
                const assets::FrontendGlyph* gp = findGlyph(ch);
                if (!gp) continue;
                const auto& g = *gp;
                if (wrapW > 0 && penX + g.advance * ts * parentScaleX > startX + wrapW &&
                    penX > startX && ch == ' ') {
                    penX = startX;
                    penY += view.cellH * 1.25f * ts * parentScaleY;
                }
                float gw = g.width * ts, gh = g.height * ts;
                float x0 = penX + g.bearingX * ts * parentScaleX;
                float y0 = penY - view.cellH * ts * parentScaleY * 0.5f +
                           static_cast<float>(g.topOffset) * ts * parentScaleY;
                core::Vec3 local[4] = {
                    {x0 - tr.pos.x, y0 - tr.pos.y, 0},
                    {x0 + gw * parentScaleX - tr.pos.x, y0 - tr.pos.y, 0},
                    {x0 + gw * parentScaleX - tr.pos.x, y0 + gh * parentScaleY - tr.pos.y, 0},
                    {x0 - tr.pos.x, y0 + gh * parentScaleY - tr.pos.y, 0}};
                float u0 = g.atlasX / view.atlasW, v0 = g.atlasY / view.atlasH;
                float u1 = (g.atlasX + g.width) / view.atlasW,
                      v1 = (g.atlasY + g.height) / view.atlasH;
                core::Vec2 guv[4] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
                std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size());
                for (int k = 0; k < 4; ++k) {
                    core::Vec3 corner = tr.pos + quatRotate(tr.quat, {local[k].x, local[k].y, 0});
                    corner.z = 0.0f;
                    mesh.positions.push_back(corner);
                    mesh.normals.push_back({0, 0, 1});
                    mesh.uvs.push_back(guv[k]);
                    mesh.colors.push_back(tint);
                }
                mesh.indices.insert(mesh.indices.end(),
                                    {base, base + 1, base + 2, base, base + 2, base + 3});
                penX += g.advance * ts * parentScaleX;
            }
            if (!mesh.positions.empty()) {
                ++textItems;
                DrawItem item;
                item.mesh = renderer_->uploadMesh(mesh);
                item.texture = view.texture;
                item.z = tr.pos.z;
                item.typeOt = 2;
                item.order = i;
                items.push_back(item);
            }
        }
    }

    std::sort(items.begin(), items.end(), [](const DrawItem& a, const DrawItem& b) {
        if (a.z != b.z) return a.z > b.z;
        if (a.typeOt != b.typeOt) return a.typeOt < b.typeOt;
        return a.order < b.order;
    });
    built.items = items;

    // Focusables: bottom text buttons (by descendant text) and OPTION_n icons.
    auto descendantText = [&](int idx) {
        std::string out;
        for (int j = 0; j < static_cast<int>(objs.size()); ++j) {
            if (objs[j].typeOt == 2 && objs[j].paramPA && *objs[j].paramPA == objs[idx].hashOP) {
                std::string t = textForObject(objs[j]);
                if (!t.empty()) out += t + " ";
            }
        }
        return out;
    };
    auto objectRect = [&](int idx, float& x, float& y, float& w, float& h) {
        x = abs[idx].pos.x;
        y = abs[idx].pos.y;
        w = h = 64.0f;
        if (objs[idx].typeOt == 1) {
            w = std::max(saFloat(objs[idx], 14), 1.0f);
            h = std::max(saFloat(objs[idx], 15), 1.0f);
        } else {
            float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
            for (int j = 0; j < static_cast<int>(objs.size()); ++j) {
                int cur = j;
                bool found = false;
                for (int depth = 0; depth < 16 && cur >= 0; ++depth) {
                    if (cur == idx) found = true;
                    auto pit =
                        objs[cur].paramPA ? indexByOp.find(*objs[cur].paramPA) : indexByOp.end();
                    cur = pit == indexByOp.end() ? -1 : pit->second;
                }
                if (!found || objs[j].typeOt == 5) continue;
                float jw = objs[j].typeOt == 1 ? std::max(saFloat(objs[j], 14), 8.0f) : 120.0f;
                float jh = objs[j].typeOt == 1 ? std::max(saFloat(objs[j], 15), 8.0f) : 24.0f;
                minX = std::min(minX, abs[j].pos.x - jw * 0.5f);
                maxX = std::max(maxX, abs[j].pos.x + jw * 0.5f);
                minY = std::min(minY, abs[j].pos.y - jh * 0.5f);
                maxY = std::max(maxY, abs[j].pos.y + jh * 0.5f);
            }
            if (maxX > minX) {
                x = (minX + maxX) * 0.5f;
                y = (minY + maxY) * 0.5f;
                w = maxX - minX;
                h = maxY - minY;
            }
        }
        x -= w * 0.5f;
        y -= h * 0.5f;
    };
    auto makeFocusable = [&](int idx, int action, const std::string& target, int optionN = 0) {
        float x, y, w, h;
        objectRect(idx, x, y, w, h);
        Focusable f;
        f.objectIndex = idx;
        f.x = x;
        f.y = y;
        f.w = w;
        f.h = h;
        f.action = action;
        f.screen = target;
        f.optionN = optionN;
        float cx[4] = {x + 6, x + w - 6, x + w - 6, x + 6};
        float cy[4] = {y + 6, y + 6, y + h - 6, y + h - 6};
        for (int c = 0; c < 4; ++c) {
            float cs = std::cos(static_cast<float>(c) * 1.5707963f);
            float sn = std::sin(static_cast<float>(c) * 1.5707963f);
            core::Vec3 corners[4];
            for (int k = 0; k < 4; ++k) {
                float lx = (k == 1 || k == 2) ? 6.0f : -6.0f;
                float ly = (k >= 2) ? 6.0f : -6.0f;
                corners[k] = {cx[c] + lx * cs - ly * sn, cy[c] + lx * sn + ly * cs, 0};
            }
            core::Vec2 uvs[4] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
            f.corners[c] = renderer_->uploadMesh(quadMesh(corners, uvs, {1, 1, 1}, true));
        }
        built.focusables.push_back(f);
    };
    struct OptionHit {
        float x;
        int index;
        int n;
    };
    std::vector<OptionHit> options;
    for (int i = 0; i < static_cast<int>(objs.size()); ++i) {
        if (objs[i].typeOt == 5 && !objs[i].paramPA) {
            std::string t = descendantText(i);
            for (char& c : t) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (t.find("GAME STATS") != std::string::npos)
                makeFocusable(i, 3, "RapSheetMain.fng");
            else if (t.find("QUIT") != std::string::npos)
                makeFocusable(i, 1, "");
        }
        if (objs[i].typeOt == 1) {
            for (int n = 1; n <= 11; ++n) {
                if (objs[i].hashOh == scriptHash("OPTION_" + std::to_string(n)))
                    options.push_back({abs[i].pos.x, i, n});
            }
        }
    }
    std::sort(options.begin(), options.end(),
              [](const OptionHit& a, const OptionHit& b) { return a.x < b.x; });
    static const char* kOptionScreens[] = {"Car_Select.fng",   "",
                                           "Options.fng",      "GarageMain.fng",
                                           "RapSheetMain.fng", "SafeHouseMilestones.fng",
                                           "WorldMapMain.fng", "ChallengeSeries.fng",
                                           "Credits.fng",      "MyCarsManager.fng",
                                           "Track_Select.fng"};
    for (auto& opt : options) {
        if (opt.n == 2)
            makeFocusable(opt.index, 2, "", opt.n);
        else
            makeFocusable(opt.index, 3, kOptionScreens[opt.n - 1], opt.n);
    }
    core::logInfo(
        std::format("frontend: screen {} objects={} items={} textItems={} unresolvedTex={} "
                    "focusables={} hidden={}",
                    screen->name, objs.size(), built.items.size(), textItems, unresolvedTex,
                    built.focusables.size(), hiddenItems));
    std::string key = screen->name;
    builtByName_[key] = std::move(built);
    return &builtByName_[key];
}

}  // namespace nfsmw::app
