// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <array>
#include <core/math.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace nfsmw::assets {

// VLT32 name hash (used for class/collection/field keys).
std::uint32_t vltHash(const std::string& name);

// Per-car physics parameters read from the tuning database. Axle pairs
// are (front, rear); gear ratios are indexed by gear id (0 reverse,
// 1 neutral, 2 first, ...). Torque values are ft*lb as stored.
struct CarTuning {
    float massKg = 1400.0f;
    // engine
    std::vector<float> torqueCurve;
    float idleRpm = 900.0f;
    float redLineRpm = 7000.0f;
    float maxRpm = 8000.0f;
    float flywheelMass = 10.0f;
    std::vector<float> engineBraking;
    // transmission
    std::vector<float> gearRatios;
    std::vector<float> gearEfficiency;
    float finalGear = 3.5f;
    std::array<float, 3> differential{0, 0, 0};  // front, rear, centre lock factors
    float torqueSplit = 0.0f;                    // share of drive torque to the front axle
    float torqueConverter = 0.0f;
    float clutchSlip = 0.7f;
    float shiftSpeed = 0.25f;
    // chassis
    float wheelBase = 2.6f;
    float frontAxle = 1.3f;  // metres ahead of the origin
    float frontWeightBias = 50.0f;
    std::array<float, 2> trackWidth{1.5f, 1.5f};
    float dragCoefficient = 0.35f;
    float aeroCoefficient = 0.25f;
    float aeroCg = 50.0f;
    std::array<float, 2> travel{6.5f, 6.5f};         // inches
    std::array<float, 2> rideHeight{8.5f, 8.5f};     // inches
    std::array<float, 2> springStiffness{430, 420};  // lb/in
    std::array<float, 2> springProgression{9, 9};    // per metre
    std::array<float, 2> shockStiffness{65, 60};     // lb*s/in, compression
    std::array<float, 2> shockExtStiffness{80, 80};  // lb*s/in, extension
    std::array<float, 2> shockValving{24, 24};       // in/s
    std::array<float, 2> shockDigression{0.3f, 0.3f};
    float shockBlowout = 8.0f;                        // multiple of vehicle weight
    std::array<float, 2> swaybarStiffness{300, 320};  // lb/in
    float rollCenter = 9.0f;                          // inches
    // tires + brakes
    std::array<float, 2> rimSize{18, 18};         // inches
    std::array<float, 2> sectionWidth{315, 315};  // mm
    std::array<float, 2> aspectRatio{30, 30};     // percent
    std::array<float, 2> gripScale{1, 1};
    std::array<float, 2> staticGrip{2.0f, 2.0f};
    std::array<float, 2> dynamicGrip{1.8f, 1.8f};
    float steeringFactor = 1.0f;
    float steerSpeed = 180.0f;  // ecar SteerSpeed (constant 180 in all 92 cars)
    std::vector<float> yawControl;
    float yawSpeed = 0.4f;
    std::array<float, 2> brakes{300, 500};  // ft*lb per axle
    float ebrake = 800.0f;                  // ft*lb
    std::array<float, 2> brakeLock{1.0f, 3.6f};
    // rigid body
    float gravity = -9.81f;
    std::array<float, 2> wallFriction{0.55f, 0.3f};
    std::array<float, 2> groundFriction{0.55f, 0.45f};
    float objElasticityZ = 0.05f;
    // wheel centres in body space (x forward, y left, z up), metres
    std::array<std::array<float, 4>, 4> tireOffsets{};
    bool found = false;
};

struct SimSurface {
    float lateralGrip = 1.0f;
    float driveGrip = 1.0f;
    float rollingResistance = 1.0f;
    float groundFriction = 1.0f;
    float muTotal = 1.0f;  // GROUND_FRICTION (ellipse-cap coefficient)
    float worldFriction = 1.0f;  // WORLD_FRICTION (constant 1.0 in all surfaces)
};

// Reads car tuning from an attributes.bin VPAK image: finds the
// <lowercaseCar> collection in class "pvehicle", follows its RefSpec
// fields to engine/chassis/transmission/tires/brakes siblings and
// decodes their physics fields. Returns nullopt when the car
// collection or the VPAK structure cannot be understood.
std::optional<CarTuning> loadCarTuning(std::span<const std::byte> vpakData,
                                       const std::string& carLowercase);

// One timeofdaylighting preset (atmosphere/material lighting state).
struct TimeOfDayPreset {
    std::array<float, 3> ambient{};
    std::array<float, 3> diffuse{};
    std::array<float, 3> specular{};
    std::array<float, 3> fogSky{};
    std::array<float, 3> fogHaze{};
    float fogSkyScale = 1.0f;
    float fogHazeScale = 0.0f;
    float fogSunFalloff = 0.0f;
    float fogDistanceScale = 4.0f;
    float fogInScatter = 0.0f;
    float carSpecScale = 1.0f;
    bool found = false;
};

// Reads the dusk_sunny timeofdaylighting preset (career-start sunset).
TimeOfDayPreset loadTimeOfDayPreset(std::span<const std::byte> vpakData);

// The dry-family high/low preset pair (sunny + dusk_sunny): the
// runtime blends between them by a dusk factor derived from sun
// height instead of applying either endpoint raw.
struct TimeOfDayPair {
    TimeOfDayPreset high{};
    TimeOfDayPreset low{};
    bool found = false;
};
TimeOfDayPair loadTimeOfDayPair(std::span<const std::byte> vpakData);

// All four named gameplay presets (dry/cloudy x high/low sun): the
// runtime blends bilinearly by cloud and dusk factors.
struct TimeOfDayQuad {
    TimeOfDayPreset sunny{};
    TimeOfDayPreset duskSunny{};
    TimeOfDayPreset overcast{};
    TimeOfDayPreset duskOvercast{};
    bool found = false;
};
TimeOfDayQuad loadTimeOfDayQuad(std::span<const std::byte> vpakData);

struct VisualTreatment {
    std::array<float, 3> tint{1, 1, 1};
    float colourIntensity = 0.0f;
    float blackIntensity = 0.0f;
    float desaturation = 1.0f;  // source-colour coefficient
    // Post spline curves: cubic-Bezier control ordinates (the four y
    // components of each 4x4 matrix field; x components are unused
    // editor data). Evaluated on scene luminance in the post pass:
    // blackY weights the desaturated term, colourY weights the
    // tinted colour-bloom term.
    std::array<float, 4> blackY{0.0f, 0.333f, 0.667f, 1.0f};
    std::array<float, 4> colourY{0.0f, 0.333f, 0.667f, 1.0f};
    bool splineFound = false;
    bool found = false;
};

// Reads the visuallook preset with the strongest colour bloom.
VisualTreatment loadVisualTreatment(std::span<const std::byte> vpakData);

// Player spawn at the first career garage (safehouse 1 respawn
// marker in gameplay.bin's multipack vaults, schema from
// attributes.bin): world position and heading (radians, atan2
// convention). Nullopt when the record cannot be found/decoded.
struct GarageSpawn {
    core::Vec3 position{};
    float yawRad = 0.0f;
};
std::optional<GarageSpawn> loadFirstGarageSpawn(std::span<const std::byte> gameplayData,
                                                std::span<const std::byte> attributesData);

// All respawn-marker positions usable as minimap POIs (safehouses,
// car lots, chop shops) from the same gameplay.bin scan.
// kind: 0 safehouse, 1 car lot, 2 chop shop.
struct MinimapPoiPos {
    core::Vec3 position{};
    int kind = 0;
};
std::vector<MinimapPoiPos> loadMinimapPois(std::span<const std::byte> gameplayData,
                                           std::span<const std::byte> attributesData);

// Reads every simsurface collection keyed by its collection hash.
std::unordered_map<std::uint32_t, SimSurface> loadSimSurfaces(std::span<const std::byte> vpakData);

}  // namespace nfsmw::assets
