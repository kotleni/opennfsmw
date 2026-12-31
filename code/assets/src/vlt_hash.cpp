// SPDX-License-Identifier: GPL-2.0-only
#include <assets/vpak.hpp>

namespace nfsmw::assets {

std::uint32_t vltHash(const std::string& name) {
    if (name.empty()) return 0;
    auto mix = [](std::uint32_t& a, std::uint32_t& b, std::uint32_t& c) {
        // Jenkins lookup2 mix rounds: (a>> , b<< , c>> ) shift triples.
        constexpr std::uint32_t kShifts[9] = {13, 8, 13, 12, 16, 5, 3, 10, 15};
        for (int r = 0; r < 3; ++r) {
            a -= b;
            a -= c;
            a ^= c >> kShifts[r * 3];
            b -= c;
            b -= a;
            b ^= a << kShifts[r * 3 + 1];
            c -= a;
            c -= b;
            c ^= b >> kShifts[r * 3 + 2];
        }
    };
    std::uint32_t a = 0x9E3779B9, b = 0x9E3779B9, c = 0xABCDEF00;
    const auto* s = reinterpret_cast<const std::uint8_t*>(name.data());
    size_t len = name.size();
    size_t i = 0;
    auto le32 = [](const std::uint8_t* p) {
        return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
    };
    while (len - i >= 12) {
        a += le32(s + i);
        b += le32(s + i + 4);
        c += le32(s + i + 8);
        mix(a, b, c);
        i += 12;
    }
    c += static_cast<std::uint32_t>(len);
    std::uint8_t t[12] = {};
    for (size_t k = 0; i + k < len && k < 12; ++k) t[k] = s[i + k];
    a += static_cast<std::uint32_t>(t[0]) | (static_cast<std::uint32_t>(t[1]) << 8) |
         (static_cast<std::uint32_t>(t[2]) << 16) | (static_cast<std::uint32_t>(t[3]) << 24);
    b += static_cast<std::uint32_t>(t[4]) | (static_cast<std::uint32_t>(t[5]) << 8) |
         (static_cast<std::uint32_t>(t[6]) << 16) | (static_cast<std::uint32_t>(t[7]) << 24);
    c += (static_cast<std::uint32_t>(t[8]) << 8) | (static_cast<std::uint32_t>(t[9]) << 16) |
         (static_cast<std::uint32_t>(t[10]) << 24);
    mix(a, b, c);
    return c;
}

}  // namespace nfsmw::assets
