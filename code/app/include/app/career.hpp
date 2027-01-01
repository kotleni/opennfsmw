// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <app/profile.hpp>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace nfsmw::app {

// One Blacklist rival. `key` is the stable slug stored in profiles;
// `rank` is the Blacklist position (15 = first challenge, 1 = last).
// Names/aliases are factual game data (see docs/FORMATS.md notes in
// the save-format research report); internal codenames differ for
// two rivals (tony_ho = Ho Seun, pierre_dupont = Eugene James).
struct BlacklistRival {
    const char* key = "";
    const char* name = "";
    const char* aka = "";
    int rank = 0;
};

// Pure career-progression logic over a Profile: race results, cash,
// sequential Blacklist gating and milestone bits. No UI, no I/O --
// the caller loads/saves the Profile (see profile.hpp). Designed
// against this interface only, so race mode can drive it without
// either side depending on the other's internals.
class CareerProgress {
   public:
    explicit CareerProgress(Profile& profile);

    Profile& profile();
    const Profile& profile() const;

    // The 15 rivals in challenge order (rank 15 first, rank 1 last).
    static const std::vector<BlacklistRival>& blacklistOrder();
    static const BlacklistRival* rivalByKey(std::string_view key);
    static int rivalIndex(std::string_view key);  // -1 when unknown

    bool isRivalDefeated(std::string_view key) const;
    bool isRivalDefeated(int index) const;
    int defeatedCount() const;
    int rivalsRemaining() const;
    std::optional<BlacklistRival> nextRival() const;  // first undefeated

    // Sequential gating: rival `index` (0-based, challenge order) can
    // be challenged when it is not yet defeated and every earlier
    // rival is defeated.
    bool canChallenge(int index) const;
    bool canChallenge(std::string_view key) const;

    // Records one finished race: always counts an entry, counts a
    // win when `won`, applies `cashDelta` (prize positive, costs
    // negative; total cash never drops below zero). On a win with a
    // known `rivalKey`, that rival is marked defeated (once).
    void recordRaceResult(bool won, int cashDelta,
                          std::optional<std::string_view> rivalKey = std::nullopt);

    // Milestone bitmask helpers. Bits >= 64 are ignored.
    bool applyMilestoneBit(unsigned bit);
    bool hasMilestoneBit(unsigned bit) const;
    void clearMilestoneBit(unsigned bit);

   private:
    Profile& profile_;
};

}  // namespace nfsmw::app
