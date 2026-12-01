#include "audio_engine.hpp"

#include <cstring>
#include <vector>

namespace ww {

AudioEngine::~AudioEngine() {
    shutdown();
}

bool AudioEngine::init(HWND hwnd) {
    shutdown();
    if (hwnd == nullptr) {
        return false;
    }

    if (FAILED(DirectSoundCreate8(nullptr, ds_.put(), nullptr)) || !ds_) {
        return false;
    }

    if (FAILED(ds_->SetCooperativeLevel(hwnd, DSSCL_PRIORITY))) {
        ds_.reset();
        return false;
    }

    for (int i = 0; i < kKindCount; ++i) {
        create_sound_bank(static_cast<SoundKind>(i));
    }

    initialized_ = true;
    return true;
}

void AudioEngine::shutdown() {
    for (auto& bank : banks_) {
        for (auto& voice : bank.voices) {
            if (voice) {
                voice->Stop();
                voice.reset();
            }
        }
        bank.next_voice = 0;
    }
    ds_.reset();
    initialized_ = false;
}

bool AudioEngine::create_sound_bank(SoundKind kind) {
    const std::vector<int16_t> samples = synthesize_sound(kind);
    if (samples.empty() || !ds_) {
        return false;
    }

    WAVEFORMATEX wfx = {};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = static_cast<DWORD>(kSampleRate);
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = static_cast<WORD>((wfx.nChannels * wfx.wBitsPerSample) / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    const DWORD byte_len = static_cast<DWORD>(samples.size() * sizeof(int16_t));
    DSBUFFERDESC desc = {};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DSBCAPS_GLOBALFOCUS | DSBCAPS_STATIC | DSBCAPS_CTRLVOLUME;
    desc.dwBufferBytes = byte_len;
    desc.lpwfxFormat = &wfx;

    auto& bank = banks_[static_cast<size_t>(kind)];
    for (int v = 0; v < kVoicesPerKind; ++v) {
        if (FAILED(ds_->CreateSoundBuffer(&desc, bank.voices[v].put(), nullptr)) || !bank.voices[v]) {
            continue;
        }
        void* ptr1 = nullptr;
        void* ptr2 = nullptr;
        DWORD len1 = 0;
        DWORD len2 = 0;
        if (SUCCEEDED(bank.voices[v]->Lock(0, byte_len, &ptr1, &len1, &ptr2, &len2, 0))) {
            const DWORD copy_len = len1 < byte_len ? len1 : byte_len;
            std::memcpy(ptr1, samples.data(), copy_len);
            if (ptr2 != nullptr && len2 > 0 && copy_len < byte_len) {
                const DWORD rem = byte_len - copy_len;
                std::memcpy(ptr2, reinterpret_cast<const uint8_t*>(samples.data()) + copy_len, rem < len2 ? rem : len2);
            }
            bank.voices[v]->Unlock(ptr1, len1, ptr2, len2);
        }
    }
    return true;
}

void AudioEngine::play(SoundKind kind) {
    if (!initialized_ || !enabled_) {
        return;
    }
    const size_t idx = static_cast<size_t>(kind);
    if (idx >= banks_.size()) {
        return;
    }

    auto& bank = banks_[idx];
    auto& voice = bank.voices[static_cast<size_t>(bank.next_voice)];
    bank.next_voice = (bank.next_voice + 1) % kVoicesPerKind;
    if (!voice) {
        return;
    }

    voice->Stop();
    voice->SetCurrentPosition(0);
    HRESULT hr = voice->Play(0, 0, 0);
    if (hr == DSERR_BUFFERLOST) {
        if (SUCCEEDED(voice->Restore())) {
            const std::vector<int16_t> samples = synthesize_sound(kind);
            const DWORD byte_len = static_cast<DWORD>(samples.size() * sizeof(int16_t));
            void* ptr1 = nullptr;
            void* ptr2 = nullptr;
            DWORD len1 = 0;
            DWORD len2 = 0;
            if (SUCCEEDED(voice->Lock(0, byte_len, &ptr1, &len1, &ptr2, &len2, 0))) {
                std::memcpy(ptr1, samples.data(), len1 < byte_len ? len1 : byte_len);
                voice->Unlock(ptr1, len1, ptr2, len2);
                voice->SetCurrentPosition(0);
                voice->Play(0, 0, 0);
            }
        }
    }
}

}  // namespace ww
