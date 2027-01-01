// SPDX-License-Identifier: GPL-2.0-only
// The only TU that includes miniaudio.h (implementation lives here).
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <audio/audio_engine.hpp>
#include <core/log.hpp>
#include <format>
#include <vector>

namespace nfsmw::audio {
namespace {

// Encoded loops larger than this are rejected: full-track music must go
// through a streaming source, not an in-memory decode (none of the
// current game assets are decodable yet anyway).
constexpr std::size_t kMaxLoopBytes = 128u * 1024u * 1024u;

const char* voiceName(LoopVoice voice) {
    switch (voice) {
        case LoopVoice::Engine:
            return "engine";
        case LoopVoice::Skid:
            return "skid";
        case LoopVoice::SkidLoose:
            return "skid-loose";
        case LoopVoice::Music:
            return "music";
        case LoopVoice::Count:
            break;
    }
    return "unknown";
}

class MiniaudioEngine final : public IAudioEngine {
   public:
    bool init(const AudioDesc& desc) override {
        volume_ = desc.masterVolume;
        ma_result result = ma_engine_init(nullptr, &engine_);
        if (result != MA_SUCCESS) {
            core::logWarn(std::format("audio: no playback device (ma_result {}), running silent",
                                      static_cast<int>(result)));
            return false;
        }
        ready_ = true;
        ma_engine_set_volume(&engine_, volume_);
        core::logInfo("audio: miniaudio engine ready");
        return true;
    }

    void shutdown() override {
        for (Voice& voice : voices_) unloadVoice(voice);
        if (ready_) {
            ma_engine_uninit(&engine_);
            ready_ = false;
        }
    }

    ~MiniaudioEngine() override { shutdown(); }

    bool isReady() const override { return ready_; }

    void setMasterVolume(float volume) override {
        volume_ = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
        if (ready_) ma_engine_set_volume(&engine_, volume_);
    }

    float masterVolume() const override { return volume_; }

    void play(SoundEvent) override { ++playCount_; }  // events are counted, not yet played

    std::uint64_t playCount() const override { return playCount_; }

    bool loadLoop(LoopVoice id, std::span<const std::byte> encodedData) override {
        Voice* voice = voiceAt(id);
        if (!voice) return false;
        unloadVoice(*voice);
        voice->data.assign(encodedData.begin(), encodedData.end());
        if (encodedData.size() > kMaxLoopBytes) {
            core::logWarn(
                std::format("audio: loop voice {}: {} bytes exceeds in-memory limit "
                            "(streaming not implemented), silent",
                            voiceName(id), encodedData.size()));
            return false;
        }
        if (!ready_) {
            core::logWarn(std::format(
                "audio: loop voice {}: no playback device, sample kept silent", voiceName(id)));
            return false;
        }
        ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_f32, 2, 48000);
        ma_result result = ma_decoder_init_memory(voice->data.data(), voice->data.size(),
                                                  &decoderConfig, &voice->decoder);
        if (result != MA_SUCCESS) {
            // EA MUS/ABK samples land here until their codec is implemented.
            core::logWarn(
                std::format("audio: loop voice {}: cannot decode {} bytes "
                            "(ma_result {}), silent",
                            voiceName(id), encodedData.size(), static_cast<int>(result)));
            voice->data.clear();
            return false;
        }
        voice->decoderInit = true;
        auto* source = reinterpret_cast<ma_data_source*>(&voice->decoder);
        result = ma_sound_init_from_data_source(
            &engine_, source, MA_SOUND_FLAG_LOOPING | MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
            &voice->sound);
        if (result != MA_SUCCESS) {
            core::logWarn(
                std::format("audio: loop voice {}: sound init failed (ma_result {}), "
                            "silent",
                            voiceName(id), static_cast<int>(result)));
            unloadVoice(*voice);
            return false;
        }
        voice->soundInit = true;
        voice->loaded = true;
        ma_sound_set_pitch(&voice->sound, voice->pitch);
        ma_sound_set_volume(&voice->sound, voice->volume);
        if (voice->playing) ma_sound_start(&voice->sound);
        core::logInfo(std::format("audio: loop voice {} loaded ({} bytes)", voiceName(id),
                                  encodedData.size()));
        return true;
    }

    void setLoopPitch(LoopVoice id, float pitch) override {
        Voice* voice = voiceAt(id);
        if (!voice) return;
        voice->pitch = std::clamp(pitch, 0.05f, 8.0f);
        if (voice->soundInit) ma_sound_set_pitch(&voice->sound, voice->pitch);
    }

    void setLoopVolume(LoopVoice id, float volume) override {
        Voice* voice = voiceAt(id);
        if (!voice) return;
        voice->volume = std::clamp(volume, 0.0f, 1.0f);
        if (voice->soundInit) ma_sound_set_volume(&voice->sound, voice->volume);
    }

    void startLoop(LoopVoice id) override {
        Voice* voice = voiceAt(id);
        if (!voice) return;
        voice->playing = true;
        if (voice->soundInit) ma_sound_start(&voice->sound);
    }

    void stopLoop(LoopVoice id) override {
        Voice* voice = voiceAt(id);
        if (!voice) return;
        voice->playing = false;
        if (voice->soundInit) ma_sound_stop(&voice->sound);
    }

    bool isLoopPlaying(LoopVoice id) const override {
        const Voice* voice = voiceAt(id);
        return voice && voice->playing;
    }

   private:
    struct Voice {
        std::vector<std::byte> data;  // encoded bytes backing the decoder
        ma_decoder decoder{};
        ma_sound sound{};
        bool decoderInit = false;
        bool soundInit = false;
        bool loaded = false;
        bool playing = false;  // start requested, tracked even without a device
        float pitch = 1.0f;
        float volume = 0.0f;
    };

    Voice* voiceAt(LoopVoice id) {
        auto index = static_cast<std::size_t>(id);
        return index < voices_.size() ? &voices_[index] : nullptr;
    }

    const Voice* voiceAt(LoopVoice id) const {
        auto index = static_cast<std::size_t>(id);
        return index < voices_.size() ? &voices_[index] : nullptr;
    }

    void unloadVoice(Voice& voice) {
        if (voice.soundInit) {
            ma_sound_stop(&voice.sound);
            ma_sound_uninit(&voice.sound);
            voice.soundInit = false;
        }
        if (voice.decoderInit) {
            ma_decoder_uninit(&voice.decoder);
            voice.decoderInit = false;
        }
        voice.loaded = false;
    }

    ma_engine engine_{};
    bool ready_ = false;
    float volume_ = 1.0f;
    std::uint64_t playCount_ = 0;
    std::array<Voice, static_cast<std::size_t>(LoopVoice::Count)> voices_{};
};

}  // namespace

std::unique_ptr<IAudioEngine> createMiniaudioEngine() {
    return std::make_unique<MiniaudioEngine>();
}

}  // namespace nfsmw::audio
