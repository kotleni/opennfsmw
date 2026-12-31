// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <memory>

namespace nfsmw::audio {

// Semantic sound triggers. Drivers map these to real banks/samples once
// the game audio assets are parsed; until then triggers are
// counted by the driver.
enum class SoundEvent { UiClick, EngineStart, EngineStop, Collision, Count };

struct AudioDesc {
    float masterVolume = 1.0f;
};

class IAudioEngine {
   public:
    virtual ~IAudioEngine() = default;
    virtual bool init(const AudioDesc& desc) = 0;  // false = no device; engine runs silent
    virtual void shutdown() = 0;
    virtual bool isReady() const = 0;
    virtual void setMasterVolume(float volume) = 0;
    virtual float masterVolume() const = 0;
    virtual void play(SoundEvent event) = 0;
    virtual std::uint64_t playCount() const = 0;
};

std::unique_ptr<IAudioEngine> createMiniaudioEngine();

}  // namespace nfsmw::audio
