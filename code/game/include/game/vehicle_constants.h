// SPDX-License-Identifier: GPL-2.0-only
#pragma once

// Vehicle model constants that are NOT tuning data: values recovered
// from the original binary's .data globals / decompiled routines
// (see docs/FORMATS.md vehicle sections), plus unit conversions.
// Everything here was previously scattered as literals across the
// vehicle translation units. Per-car tuning values live in
// VehicleParams (loaded from attributes.bin) instead.

namespace nfsmw::game {

// Unit conversions (exact definitions).
inline constexpr float kInch = 0.0254f;
inline constexpr float kFtLb = 1.3558f;
inline constexpr float kRadPerRpm = 0.10471976f;  // 2pi/60
inline constexpr float kLbInToNm = 175.1268f;     // lbf per inch, in N/m (and N*s/m)
inline constexpr float kMphPerMs = 2.23694f;

// Steering-rate model tables (binary globals; arguments are signed
// m/s over a 0..160 m/s domain via idx = v * 0.05625).
inline constexpr float kGripTable[10] = {0.833f, 0.958f, 1.008f,  1.0167f, 1.033f,
                                         1.033f, 1.033f, 1.0167f, 1.0f,    1.0f};
inline constexpr float kRange[10] = {40, 20, 10, 5.5f, 4.5f, 3.25f, 2.9f, 2.9f, 2.9f, 2.9f};
inline constexpr float kSpeedCoef[10] = {1, 1, 1, 0.56f, 0.5f, 0.35f, 0.3f, 0.3f, 0.3f};
inline constexpr float kRangeCoef[6] = {1, 1, 1.1f, 1.2f, 1.25f, 1.35f};
inline constexpr float kRateA[6] = {1, 1.05f, 1.1f, 1.2f, 1.3f, 1.4f};
inline constexpr float kDerivTable[6] = {1, 1.05f, 1.1f, 1.5f, 2.2f, 3.1f};
// Steering input shaping curve (21 points over [-1, 1]).
inline constexpr float kShape[21] = {
    -1,     -0.712f, -0.453f, -0.303f, -0.216f, -0.148f, -0.116f, -0.08f, -0.061f, -0.034f, 0,
    0.034f, 0.061f,  0.08f,   0.116f,  0.148f,  0.216f,  0.303f,  0.453f, 0.712f,  1};
inline constexpr float kTractionTable[10] = {0.909f, 1.045f, 1.09f, 1.09f,  1.09f,
                                             1.09f,  1.09f,  1.09f, 1.045f, 1.0f};

// Tire lateral-curve families: rows by slip-angle segment, columns
// by load (tonnes-ish scaled in lateralCurve). Binary tables.
inline constexpr float kFamilies[7][6] = {{0, 0, 0, 0, 0, 0},
                                          {0, 1.2f, 2.3f, 3.0f, 3.0f, 2.8f},
                                          {0, 1.7f, 3.2f, 4.3f, 5.1f, 5.2f},
                                          {0, 1.8f, 3.5f, 4.9f, 5.8f, 6.1f},
                                          {0, 1.83f, 3.6f, 5.0f, 5.96f, 6.4f},
                                          {0, 1.86f, 3.7f, 5.1f, 6.13f, 6.7f},
                                          {0, 1.9f, 3.8f, 5.2f, 6.3f, 7.1f}};
// Drift-assist rear-grip reduction table (binary 0x6a9760).
inline constexpr float kDriftRear[10] = {1.1f, 0.95f, 0.87f, 0.77f, 0.67f,
                                         0.6f, 0.51f, 0.43f, 0.37f, 0.34f};

}  // namespace nfsmw::game
