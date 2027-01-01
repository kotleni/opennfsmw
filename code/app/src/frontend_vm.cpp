// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/frontend_vm.hpp>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace nfsmw::app {
namespace {

constexpr std::uint16_t kTagSh = 0x6853;  // 'Sh'
constexpr std::uint16_t kTagSc = 0x6353;  // 'Sc'
constexpr std::uint16_t kTagFI = 0x4946;  // 'FI'
constexpr std::uint16_t kTagTo = 0x6f54;  // 'To'
constexpr std::uint16_t kTagKd = 0x644b;  // 'Kd'
constexpr std::uint16_t kTagEV = 0x5645;  // 'EV'
constexpr std::uint32_t kHashInit = 0x1744b3u;

float wordFloat(std::uint32_t w) {
    float f;
    std::memcpy(&f, &w, 4);
    return f;
}

float saFloat(const assets::FrontendObject& obj, size_t word) {
    size_t off = word * 4;
    if (off + 4 > obj.stateSA.size()) return 0.0f;
    float f;
    std::memcpy(&f, obj.stateSA.data() + off, 4);
    return f;
}

int32_t signExtend24(std::uint32_t v) {
    v &= 0xFFFFFFu;
    return (v & 0x800000u) ? static_cast<int32_t>(v | 0xFF000000u) : static_cast<int32_t>(v);
}

void evalTrackInto(const FETrack& track, int32_t tMs, FEPropStore& props) {
    const size_t nWords = track.base.size();
    if (nWords == 0) return;
    // Compute effective output words (as float components for vec/quat,
    // ints for colour) into a small scratch by type.
    float fv[4] = {0, 0, 0, 0};
    int iv[4] = {0, 0, 0, 0};
    bool isColour = track.type == 6;
    auto keyFloats = [&](const std::vector<std::uint32_t>& words, float* dst) {
        for (size_t i = 0; i < nWords && i < 4; ++i) dst[i] = wordFloat(words[i]);
    };
    auto keyInts = [&](const std::vector<std::uint32_t>& words, int* dst) {
        for (size_t i = 0; i < nWords && i < 4; ++i) dst[i] = static_cast<int32_t>(words[i]);
    };
    int32_t t = tMs;
    int loopMode = track.flags & 7;
    if (loopMode == 1 && track.durMs > 0) {
        t %= track.durMs;
        if (t < 0) t += track.durMs;
    } else if (loopMode == 2 && track.durMs > 0) {
        int32_t period = 2 * track.durMs;
        int32_t tt = t % period;
        if (tt < 0) tt += period;
        t = tt > track.durMs ? period - tt : tt;
    }
    if (track.kind == 0 || track.extra.empty()) {
        // Step kind: latest key with time <= t (key0 before everything),
        // values verbatim. Interpolated single-key: constant base.
        if (track.kind == 0 && !track.extra.empty()) {
            const FEKey* chosen = nullptr;
            for (const auto& k : track.extra)
                if (k.timeMs <= t) chosen = &k;
            if (chosen) {
                if (isColour)
                    keyInts(chosen->words, iv);
                else
                    keyFloats(chosen->words, fv);
            } else if (isColour) {
                keyInts(track.base, iv);
            } else {
                keyFloats(track.base, fv);
            }
        } else {
            if (isColour)
                keyInts(track.base, iv);
            else
                keyFloats(track.base, fv);
            if (track.kind != 0 && !track.extra.empty()) {
                // Single-segment hold handled below via extra logic.
                float baseF[4] = {0, 0, 0, 0};
                int baseI[4] = {0, 0, 0, 0};
                if (isColour)
                    keyInts(track.base, baseI);
                else
                    keyFloats(track.base, baseF);
                const FEKey& d = track.extra.front();
                if (isColour) {
                    int dv[4] = {0, 0, 0, 0};
                    keyInts(d.words, dv);
                    for (size_t i = 0; i < nWords && i < 4; ++i) iv[i] = baseI[i] + dv[i];
                } else {
                    float dv[4] = {0, 0, 0, 0};
                    keyFloats(d.words, dv);
                    for (size_t i = 0; i < nWords && i < 4; ++i) fv[i] = baseF[i] + dv[i];
                }
                // fallthrough to write below
                goto writeOut;
            }
        }
    } else {
        // Interpolated: B + lerp(Dk, Dk+1, frac); before first extra key
        // hold B+D1; after last hold B+Dlast.
        float baseF[4] = {0, 0, 0, 0};
        int baseI[4] = {0, 0, 0, 0};
        if (isColour)
            keyInts(track.base, baseI);
        else
            keyFloats(track.base, baseF);
        const FEKey* d0 = &track.extra.front();
        const FEKey* d1 = nullptr;
        float frac = 1.0f;
        if (t >= track.extra.back().timeMs) {
            d0 = &track.extra.back();
        } else if (t > track.extra.front().timeMs) {
            for (size_t k = 0; k + 1 < track.extra.size(); ++k) {
                if (track.extra[k].timeMs <= t && t < track.extra[k + 1].timeMs) {
                    d0 = &track.extra[k];
                    d1 = &track.extra[k + 1];
                    int32_t span = d1->timeMs - d0->timeMs;
                    frac = span > 0 ? static_cast<float>(t - d0->timeMs) / static_cast<float>(span)
                                    : 1.0f;
                    break;
                }
            }
        }
        if (track.type == 5) {
            // Quaternion: q0 = B+D0, q1 = B+D1 (or B+D0), slerp.
            float qa[4] = {0, 0, 1, 0}, qb[4] = {0, 0, 1, 0};
            float dv[4] = {0, 0, 0, 0};
            keyFloats(d0->words, dv);
            for (size_t i = 0; i < nWords && i < 4; ++i) qa[i] = baseF[i] + dv[i];
            if (d1) {
                keyFloats(d1->words, dv);
                for (size_t i = 0; i < nWords && i < 4; ++i) qb[i] = baseF[i] + dv[i];
            } else {
                for (size_t i = 0; i < 4; ++i) qb[i] = qa[i];
            }
            auto normalizeQ = [](float* q) {
                float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
                if (len < 1e-9f) {
                    q[0] = q[1] = q[2] = 0.0f;
                    q[3] = 1.0f;
                    return;
                }
                for (int i = 0; i < 4; ++i) q[i] /= len;
            };
            normalizeQ(qa);
            normalizeQ(qb);
            float dot = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
            if (dot < 0.0f) {
                for (int i = 0; i < 4; ++i) qb[i] = -qb[i];
                dot = -dot;
            }
            if (dot > 0.9995f) {
                for (int i = 0; i < 4; ++i) fv[i] = qa[i] + (qb[i] - qa[i]) * frac;
            } else {
                float theta = std::acos(std::clamp(dot, -1.0f, 1.0f));
                float sinT = std::sin(theta);
                float wa = std::sin((1.0f - frac) * theta) / sinT;
                float wb = std::sin(frac * theta) / sinT;
                for (int i = 0; i < 4; ++i) fv[i] = qa[i] * wa + qb[i] * wb;
            }
        } else if (isColour) {
            int d0v[4] = {0, 0, 0, 0}, d1v[4] = {0, 0, 0, 0};
            keyInts(d0->words, d0v);
            if (d1)
                keyInts(d1->words, d1v);
            else
                for (int i = 0; i < 4; ++i) d1v[i] = d0v[i];
            for (size_t i = 0; i < nWords && i < 4; ++i) {
                int delta =
                    d0v[i] +
                    static_cast<int>(std::lround((d1v[i] - d0v[i]) * static_cast<double>(frac)));
                iv[i] = baseI[i] + delta;
            }
        } else {
            float d0v[4] = {0, 0, 0, 0}, d1v[4] = {0, 0, 0, 0};
            keyFloats(d0->words, d0v);
            if (d1)
                keyFloats(d1->words, d1v);
            else
                for (int i = 0; i < 4; ++i) d1v[i] = d0v[i];
            for (size_t i = 0; i < nWords && i < 4; ++i)
                fv[i] = baseF[i] + d0v[i] + (d1v[i] - d0v[i]) * frac;
        }
    }
writeOut:
    switch (track.to) {
        case 0:
            for (int i = 0; i < 4; ++i)
                props.colour[i] = isColour ? iv[i] : (int)std::lround(fv[i]);
            break;
        case 7:
            for (int i = 0; i < 3; ++i) props.pos[i] = fv[i];
            break;
        case 10:
            for (int i = 0; i < 4; ++i) props.quat[i] = fv[i];
            break;
        case 14:
            for (int i = 0; i < 3; ++i) props.sizeScale[i] = fv[i];
            break;
        case 17:
            props.uvOff[0] = fv[0];
            props.uvOff[1] = fv[1];
            break;
        case 19:
            props.uvRep[0] = fv[0];
            props.uvRep[1] = fv[1];
            break;
        default:
            break;
    }
}

}  // namespace

void FrontendVM::build(const assets::FrontendScreen& screen) {
    states_.clear();
    objs_.clear();
    fired_.clear();
    states_.reserve(screen.objects.size());
    objs_.reserve(screen.objects.size());
    for (const auto& obj : screen.objects) {
        FEPropStore props;
        for (int i = 0; i < 4; ++i)
            props.colour[i] = obj.stateSA.size() > (size_t)i * 4
                                  ? static_cast<unsigned char>(obj.stateSA[(size_t)i * 4])
                                  : 255;
        for (int i = 0; i < 3; ++i) props.pos[i] = saFloat(obj, 7 + i);
        for (int i = 0; i < 4; ++i) props.quat[i] = saFloat(obj, 10 + i);
        for (int i = 0; i < 3; ++i) props.sizeScale[i] = saFloat(obj, 14 + i);
        props.uvOff[0] = saFloat(obj, 17);
        props.uvOff[1] = saFloat(obj, 18);
        float ru = saFloat(obj, 19), rv = saFloat(obj, 20);
        props.uvRep[0] = ru == 0.0f ? 1.0f : ru;
        props.uvRep[1] = rv == 0.0f ? 1.0f : rv;

        std::vector<FEState> states;
        for (const auto& prim : obj.primitives) {
            FEState state;
            std::uint32_t scHash = 0;
            bool haveSc = false;
            const assets::FrontendSubRecord* fiRec = nullptr;
            auto beginTrack = [&](const assets::FrontendSubRecord& toRec) {
                FETrack track;
                std::uint32_t fiw = fiRec->word(0);
                track.type = static_cast<std::uint8_t>(fiw & 0xFF);
                track.valueBytes = static_cast<std::uint8_t>((fiw >> 8) & 0xFF);
                track.kind = static_cast<std::uint8_t>((fiw >> 16) & 0xFF);
                track.flags = static_cast<std::uint8_t>((fiw >> 24) & 0xFF);
                track.durMs = signExtend24(fiRec->word(1));
                track.to = static_cast<std::uint8_t>(toRec.word(0) & 0xFF);
                state.tracks.push_back(std::move(track));
            };
            for (const auto& rec : prim.records) {
                if (rec.tag == kTagSh) {
                    state.hash = rec.word(0);
                    state.durMs = static_cast<int32_t>(rec.word(1));
                    state.loopMode = static_cast<int>(rec.word(2) & 3);
                } else if (rec.tag == kTagSc) {
                    scHash = rec.word(0);
                    haveSc = true;
                } else if (rec.tag == kTagFI) {
                    fiRec = &rec;
                } else if (rec.tag == kTagTo) {
                    if (fiRec) beginTrack(rec);
                } else if (rec.tag == kTagKd) {
                    if (!fiRec || state.tracks.empty()) continue;
                    FETrack& track = state.tracks.back();
                    std::uint32_t fiw = fiRec->word(0);
                    if (track.valueBytes == 0)
                        track.valueBytes = static_cast<std::uint8_t>((fiw >> 8) & 0xFF);
                    size_t stride = static_cast<size_t>(track.valueBytes) + 4;
                    if (stride < 4) continue;
                    auto words = rec.words();
                    size_t nKeys = (rec.data.size()) / stride;
                    size_t nWords = track.valueBytes / 4;
                    for (size_t k = 0; k < nKeys; ++k) {
                        size_t base = k * stride / 4;
                        if (base >= words.size()) break;
                        FEKey key;
                        key.timeMs = static_cast<int32_t>(words[base]);
                        for (size_t w = 0; w < nWords && base + 1 + w < words.size(); ++w)
                            key.words.push_back(words[base + 1 + w]);
                        if (k == 0) {
                            track.base = key.words;
                        } else {
                            track.extra.push_back(std::move(key));
                        }
                    }
                } else if (rec.tag == kTagEV) {
                    auto words = rec.words();
                    for (size_t w = 0; w + 2 < words.size(); w += 3) {
                        FEState::EV ev;
                        ev.msg = words[w];
                        ev.rt = static_cast<int32_t>(words[w + 1]);
                        ev.timeMs = static_cast<int32_t>(words[w + 2]);
                        state.evs.push_back(ev);
                    }
                }
            }
            if (state.hash != 0 || !state.tracks.empty() || haveSc) {
                int32_t durOverride = 0;
                (void)durOverride;
                states.push_back(std::move(state));
                if (haveSc) {
                    // resolved after all states parsed (below)
                    states.back().durMs = states.back().durMs;
                    // stash sc hash in loopMode-independent way via map below
                }
                // store sc hash temporarily in durMs-independent slot:
                // use a side table via lambda capture workaround: encode in evs? Instead
                // resolve in second pass using prims order (done below).
                (void)scHash;
            }
        }
        // Resolve Sc follow-ons (second pass over primitives in order).
        {
            size_t si = 0;
            for (const auto& prim : obj.primitives) {
                bool isState = false;
                for (const auto& rec : prim.records)
                    if (rec.tag == kTagSh) isState = true;
                if (!isState) continue;
                if (si >= states.size()) break;
                std::uint32_t scHash = 0;
                bool haveSc = false;
                for (const auto& rec : prim.records)
                    if (rec.tag == kTagSc) {
                        scHash = rec.word(0);
                        haveSc = true;
                    }
                if (haveSc) {
                    for (size_t j = 0; j < states.size(); ++j) {
                        if (states[j].hash == scHash) {
                            states[si].scIdx = static_cast<int>(j);
                            break;
                        }
                    }
                }
                ++si;
            }
        }
        FEObjState fe;
        fe.opId = obj.hashOP;
        fe.props = props;
        int initIdx = -1;
        for (size_t j = 0; j < states.size(); ++j)
            if (states[j].hash == kHashInit) initIdx = static_cast<int>(j);
        if (initIdx < 0 && !states.empty()) initIdx = 0;
        fe.curState = initIdx;
        if (initIdx >= 0) {
            const FEState& st = states[static_cast<size_t>(initIdx)];
            for (const auto& track : st.tracks) evalTrackInto(track, 0, fe.props);
        }
        states_.push_back(std::move(states));
        objs_.push_back(std::move(fe));
    }
}

std::uint32_t FrontendVM::stateHash(size_t objIdx) const {
    if (objIdx >= objs_.size() || objIdx >= states_.size()) return 0;
    int cs = objs_[objIdx].curState;
    if (cs < 0 || cs >= static_cast<int>(states_[objIdx].size())) return 0;
    return states_[objIdx][static_cast<size_t>(cs)].hash;
}

void FrontendVM::enterState(FEObjState& obj, size_t statePos, int elapsedMs) {
    (void)obj;
    (void)statePos;
    (void)elapsedMs;
}

void FrontendVM::evalState(FEObjState& obj, const FEState& state, int elapsedMs) const {
    for (const auto& track : state.tracks) evalTrackInto(track, elapsedMs, obj.props);
}

void FrontendVM::update(int32_t dtMs) {
    if (dtMs <= 0) return;
    for (size_t oi = 0; oi < objs_.size(); ++oi) {
        FEObjState& obj = objs_[oi];
        if (obj.curState < 0) continue;
        auto& objStates = states_[oi];
        FEState& state = objStates[static_cast<size_t>(obj.curState)];
        int prev = state.elapsedMs;
        state.elapsedMs += dtMs;
        auto fireEV = [&](int fromMs, int toMs) {
            for (const auto& ev : state.evs) {
                int t = ev.timeMs;
                bool crossed = (fromMs < t && t <= toMs) || (fromMs == prev && t == fromMs);
                if (crossed) fired_.push_back({ev.msg, ev.rt, oi});
            }
        };
        if (state.elapsedMs >= state.durMs && state.durMs >= 0) {
            if (state.scIdx >= 0) {
                int carry = state.elapsedMs - state.durMs;
                fireEV(prev, state.durMs);
                evalState(obj, state, state.durMs);
                obj.curState = state.scIdx;
                FEState& next = objStates[static_cast<size_t>(obj.curState)];
                next.elapsedMs = carry;
                evalState(obj, next, carry);
                continue;
            }
            if (state.loopMode == 1 && state.durMs > 0) {
                fireEV(prev, state.durMs);
                state.elapsedMs %= state.durMs;
                fireEV(0, state.elapsedMs);
            } else if (state.loopMode == 2 && state.durMs > 0) {
                state.elapsedMs %= (2 * state.durMs);
            } else {
                fireEV(prev, state.elapsedMs);
                state.elapsedMs = state.durMs + 1;
            }
        } else {
            fireEV(prev, state.elapsedMs);
        }
        evalState(obj, objStates[static_cast<size_t>(obj.curState)],
                  objStates[static_cast<size_t>(obj.curState)].elapsedMs);
    }
}

bool FrontendVM::quiescent() const {
    for (size_t oi = 0; oi < objs_.size(); ++oi) {
        int cs = objs_[oi].curState;
        if (cs < 0) continue;
        const FEState& st = states_[oi][static_cast<size_t>(cs)];
        if (st.loopMode != 0) return false;
        if (st.elapsedMs <= st.durMs) return false;
        if (st.scIdx >= 0) return false;
    }
    return true;
}

void FrontendVM::settle(int maxSteps) {
    for (int i = 0; i < maxSteps; ++i) {
        if (quiescent()) break;
        update(16);
    }
}

std::vector<FrontendVM::FiredEV> FrontendVM::takeFiredEVs() {
    std::vector<FiredEV> out;
    out.swap(fired_);
    return out;
}

}  // namespace nfsmw::app
