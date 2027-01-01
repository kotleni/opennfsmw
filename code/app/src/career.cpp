// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <app/career.hpp>

namespace nfsmw::app {
namespace {

// Challenge order: Blacklist rank 15 down to rank 1. Display names
// and aliases from the game's own English label table (the ACH_*
// defeat strings carry each rival's spot); rival cars are not
// encoded here yet.
constexpr BlacklistRival kBlacklistOrder[] = {
    {"ho_seun", "Ho Seun", "Sonny", 15},
    {"vince_kilic", "Vince Kilic", "Taz", 14},
    {"victor_vasquez", "Victor Vasquez", "Vic", 13},
    {"isabel_diaz", "Isabel Diaz", "Izzy", 12},
    {"lou_park", "Lou Park", "Big Lou", 11},
    {"eugene_james", "Eugene James", "Earl", 10},
    {"kira_nazakato", "Kira Nazakato", "Kaze", 9},
    {"karl_smit", "Karl Smit", "Baron", 8},
    {"jade_barrett", "Jade Barrett", "Jewels", 7},
    {"hector_domingo", "Hector Domingo", "Ming", 6},
    {"wes_allen", "Wes Allen", "Webster", 5},
    {"joe_vega", "Joe Vega", "JV", 4},
    {"ronald_mccrea", "Ronald McCrea", "Ronnie", 3},
    {"toru_sato", "Toru Sato", "Bull", 2},
    {"clarence_callahan", "Clarence Callahan", "Razor", 1},
};

}  // namespace

CareerProgress::CareerProgress(Profile& profile) : profile_(profile) {}

Profile& CareerProgress::profile() { return profile_; }

const Profile& CareerProgress::profile() const { return profile_; }

const std::vector<BlacklistRival>& CareerProgress::blacklistOrder() {
    static const std::vector<BlacklistRival> order(std::begin(kBlacklistOrder),
                                                   std::end(kBlacklistOrder));
    return order;
}

const BlacklistRival* CareerProgress::rivalByKey(std::string_view key) {
    for (const BlacklistRival& rival : blacklistOrder()) {
        if (key == rival.key) return &rival;
    }
    return nullptr;
}

int CareerProgress::rivalIndex(std::string_view key) {
    const auto& order = blacklistOrder();
    for (size_t i = 0; i < order.size(); ++i) {
        if (key == order[i].key) return static_cast<int>(i);
    }
    return -1;
}

bool CareerProgress::isRivalDefeated(std::string_view key) const {
    return std::find(profile_.blacklistDefeated.begin(), profile_.blacklistDefeated.end(), key) !=
           profile_.blacklistDefeated.end();
}

bool CareerProgress::isRivalDefeated(int index) const {
    const auto& order = blacklistOrder();
    if (index < 0 || static_cast<size_t>(index) >= order.size()) return false;
    return isRivalDefeated(order[static_cast<size_t>(index)].key);
}

int CareerProgress::defeatedCount() const {
    int count = 0;
    for (const BlacklistRival& rival : blacklistOrder()) {
        if (isRivalDefeated(rival.key)) ++count;
    }
    return count;
}

int CareerProgress::rivalsRemaining() const {
    return static_cast<int>(blacklistOrder().size()) - defeatedCount();
}

std::optional<BlacklistRival> CareerProgress::nextRival() const {
    for (const BlacklistRival& rival : blacklistOrder()) {
        if (!isRivalDefeated(rival.key)) return rival;
    }
    return std::nullopt;
}

bool CareerProgress::canChallenge(int index) const {
    const auto& order = blacklistOrder();
    if (index < 0 || static_cast<size_t>(index) >= order.size()) return false;
    if (isRivalDefeated(index)) return false;
    for (int i = 0; i < index; ++i) {
        if (!isRivalDefeated(i)) return false;
    }
    return true;
}

bool CareerProgress::canChallenge(std::string_view key) const {
    return canChallenge(rivalIndex(key));
}

void CareerProgress::recordRaceResult(bool won, int cashDelta,
                                      std::optional<std::string_view> rivalKey) {
    ++profile_.raceEntries;
    if (won) ++profile_.raceWins;
    profile_.cash = std::max(0, profile_.cash + cashDelta);
    if (won && rivalKey && rivalByKey(*rivalKey) != nullptr && !isRivalDefeated(*rivalKey)) {
        profile_.blacklistDefeated.emplace_back(*rivalKey);
    }
}

bool CareerProgress::applyMilestoneBit(unsigned bit) {
    if (bit >= 64) return false;
    std::uint64_t mask = std::uint64_t{1} << bit;
    if ((profile_.milestones & mask) != 0) return false;
    profile_.milestones |= mask;
    return true;
}

bool CareerProgress::hasMilestoneBit(unsigned bit) const {
    return bit < 64 && (profile_.milestones & (std::uint64_t{1} << bit)) != 0;
}

void CareerProgress::clearMilestoneBit(unsigned bit) {
    if (bit >= 64) return;
    profile_.milestones &= ~(std::uint64_t{1} << bit);
}

}  // namespace nfsmw::app
