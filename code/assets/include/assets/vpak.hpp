// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nfsmw::assets {

// VaultLib VLT32 name hash (used for class/collection/field keys).
std::uint32_t vltHash(const std::string& name);

struct CarTuning {
    float massKg = 1400.0f;
    std::vector<float> torqueCurve;  // torque per rpm index (unknown units, curve shape)
    float maxRpm = 8000.0f;
    float redLineRpm = 7000.0f;
    std::vector<float> gearRatios;  // [0]=reverse?, then forward gears (0 entries are spacers)
    float finalGear = 3.5f;
    float wheelBase = 2.6f;
    float frontWeightBias = 50.0f;  // percent
    float rimFrontInches = 18.0f;
    float rimRearInches = 18.0f;
    bool found = false;
};

// Reads car tuning from an attributes.bin VPAK image: finds the
// <lowercaseCar> collection in class "pvehicle", follows its RefSpec
// fields to engine/chassis/transmission/tires siblings and decodes
// MASS, TORQUE, MAX_RPM, RED_LINE, GEAR_RATIO, FINAL_GEAR,
// WHEEL_BASE, FRONT_WEIGHT_BIAS, RIM_SIZE. Returns nullopt when the
// car collection or the VPAK structure cannot be understood.
std::optional<CarTuning> loadCarTuning(std::span<const std::byte> vpakData,
                                       const std::string& carLowercase);

}  // namespace nfsmw::assets
