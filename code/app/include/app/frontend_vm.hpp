// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <assets/frontend.hpp>
#include <cstdint>
#include <vector>

namespace nfsmw::app {

// Runtime property store for one frontend object (seeded from SA,
// driven by Scrp state tracks). Colour channels are ints (may exceed
// 0..255 mid-animation; clamped at render).
struct FEPropStore {
    int colour[4] = {255, 255, 255, 255};
    float pos[3] = {0, 0, 0};
    float quat[4] = {0, 0, 0, 1};
    float sizeScale[3] = {1, 1, 1};  // Ot1: size xy (+0 unused); Ot2/Ot5: scale
    float uvOff[2] = {0, 0};
    float uvRep[2] = {1, 1};
};

struct FEKey {
    int32_t timeMs = 0;
    std::vector<std::uint32_t> words;  // raw value words (stride-4)
};

struct FETrack {
    std::uint8_t type = 0;  // 1 int, 2 float, 3 vec2, 4 vec3, 5 quat, 6 colour
    std::uint8_t valueBytes = 0;
    std::uint8_t kind = 0;  // 0 step, 1/3 interpolated
    std::uint8_t flags = 0;
    int32_t durMs = 0;
    std::uint8_t to = 0;              // property id (To record)
    std::vector<std::uint32_t> base;  // key0 values
    std::vector<FEKey> extra;         // delta keys
};

struct FEState {
    std::uint32_t hash = 0;
    int32_t durMs = 0;
    int loopMode = 0;  // Sh w2 & 3
    int scIdx = -1;
    int elapsedMs = 0;
    std::vector<FETrack> tracks;
    struct EV {
        std::uint32_t msg = 0;
        int32_t rt = 0;
        int32_t timeMs = 0;
    };
    std::vector<EV> evs;
};

struct FEObjState {
    std::uint32_t opId = 0;
    int curState = -1;  // index into VM states for this object (-1 none)
    FEPropStore props;
    bool enabled = true;
};

// Per-screen Scrp VM: INIT applied at build, Sc follow-ons chained on
// update, tracks evaluated into the property store (binary 0x5c17e0
// semantics, simplified: no rebase offset on state entry).
class FrontendVM {
   public:
    void build(const assets::FrontendScreen& screen);
    void update(int32_t dtMs);
    // Step in 16ms increments until every object is quiescent or the
    // step budget is spent (looping states never finish).
    void settle(int maxSteps = 250);
    bool quiescent() const;
    const FEPropStore& props(size_t objIdx) const { return objs_[objIdx].props; }
    std::uint32_t stateHash(size_t objIdx) const;
    size_t size() const { return objs_.size(); }
    // EV messages fired during updates (cleared by caller).
    struct FiredEV {
        std::uint32_t msg = 0;
        int32_t rt = 0;
        size_t sender = 0;
    };
    std::vector<FiredEV> takeFiredEVs();

   private:
    void enterState(FEObjState& obj, size_t statePos, int elapsedMs);
    void evalState(FEObjState& obj, const FEState& state, int elapsedMs) const;
    std::vector<std::vector<FEState>> states_;  // per object
    std::vector<FEObjState> objs_;
    std::vector<FiredEV> fired_;
};

}  // namespace nfsmw::app
