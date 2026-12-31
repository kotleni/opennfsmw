// SPDX-License-Identifier: GPL-2.0-only
// The only TU that includes miniaudio.h (implementation lives here).
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include <audio/audio_engine.hpp>
#include <core/log.hpp>
#include <format>

namespace nfsmw::audio {
namespace {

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

    void play(SoundEvent) override { ++playCount_; }  // sample mapping lands in milestone

    std::uint64_t playCount() const override { return playCount_; }

   private:
    ma_engine engine_{};
    bool ready_ = false;
    float volume_ = 1.0f;
    std::uint64_t playCount_ = 0;
};

}  // namespace

std::unique_ptr<IAudioEngine> createMiniaudioEngine() {
    return std::make_unique<MiniaudioEngine>();
}

}  // namespace nfsmw::audio
