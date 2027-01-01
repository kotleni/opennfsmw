// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace nfsmw::audio {

// Semantic sound triggers. Drivers map these to real banks/samples once
// the game audio assets are parsed; until then triggers are
// counted by the driver.
enum class SoundEvent { UiClick, EngineStart, EngineStop, Collision, Count };

// Continuous loop voices driven per frame by gameplay state. Samples are
// supplied as encoded in-memory blobs (wav/mp3/flac/vorbis for the
// miniaudio backend); the game's own MUS/ABK codec is not decoded yet,
// so loading EA banks fails gracefully and the voice stays silent.
enum class LoopVoice { Engine, Skid, SkidLoose, Music, Count };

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
    // Replaces a voice's loop sample with an encoded in-memory blob.
    // Returns false (voice silent) when there is no device or the blob
    // cannot be decoded by the backend.
    virtual bool loadLoop(LoopVoice voice, std::span<const std::byte> encodedData) = 0;
    virtual void setLoopPitch(LoopVoice voice, float pitch) = 0;    // playback-rate multiplier
    virtual void setLoopVolume(LoopVoice voice, float volume) = 0;  // 0..1
    virtual void startLoop(LoopVoice voice) = 0;
    virtual void stopLoop(LoopVoice voice) = 0;
    virtual bool isLoopPlaying(LoopVoice voice) const = 0;
};

std::unique_ptr<IAudioEngine> createMiniaudioEngine();

}  // namespace nfsmw::audio
