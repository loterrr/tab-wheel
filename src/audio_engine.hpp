#pragma once

#include "com_ptr.hpp"
#include "sound_synth.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>

#include <array>

namespace ww {

class AudioEngine {
public:
    AudioEngine() = default;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool init(HWND hwnd);
    void shutdown();
    void play(SoundKind kind);

    void set_enabled(bool enabled) { enabled_ = enabled; }
    bool is_enabled() const { return enabled_; }

private:
    static constexpr int kVoicesPerKind = 2;
    static constexpr int kKindCount = static_cast<int>(SoundKind::Count);

    struct SoundBank {
        std::array<ComPtr<IDirectSoundBuffer>, kVoicesPerKind> voices;
        int next_voice = 0;
    };

    bool create_sound_bank(SoundKind kind);

    ComPtr<IDirectSound8> ds_;
    std::array<SoundBank, kKindCount> banks_{};
    bool initialized_ = false;
    bool enabled_ = true;
};

}  // namespace ww
