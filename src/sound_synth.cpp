#include "sound_synth.hpp"

#include <algorithm>
#include <cmath>

namespace ww {

namespace {

constexpr float kTwoPiAudio = 6.28318530717958647692f;

int16_t float_to_pcm16(float sample) {
    const float clamped = std::clamp(sample, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lround(clamped * 32767.0f));
}

float smooth_tail_fade(int i, int total, int fade_samples) {
    const int rem = total - 1 - i;
    if (rem >= fade_samples) {
        return 1.0f;
    }
    if (rem <= 0) {
        return 0.0f;
    }
    return static_cast<float>(rem) / static_cast<float>(fade_samples);
}

}  // namespace

std::vector<int16_t> synthesize_sound(SoundKind kind) {
    std::vector<int16_t> out;

    switch (kind) {
        case SoundKind::Tick: {
            // Ultra-crisp 14ms tactile radial click.
            const int n = (kSampleRate * 14) / 1000;
            out.resize(n);
            for (int i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
                const float attack = std::min(1.0f, static_cast<float>(i) / 10.0f);
                const float env = attack * std::exp(-t * 360.0f);
                const float impulse = (i < 6) ? (1.0f - static_cast<float>(i) / 6.0f) * 0.45f : 0.0f;
                const float tone = 0.65f * std::sin(kTwoPiAudio * 2400.0f * t)
                    + 0.35f * std::sin(kTwoPiAudio * 4100.0f * t);
                const float sample = (impulse + tone * env) * 0.54f * smooth_tail_fade(i, n, 48);
                out[i] = float_to_pcm16(sample);
            }
            break;
        }
        case SoundKind::Open: {
            // Soft 28ms upward latch chirp with subtle click.
            const int n = (kSampleRate * 28) / 1000;
            out.resize(n);
            float phase = 0.0f;
            for (int i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
                const float progress = static_cast<float>(i) / static_cast<float>(n);
                const float freq = 650.0f + (1350.0f - 650.0f) * progress;
                phase += kTwoPiAudio * freq / static_cast<float>(kSampleRate);
                const float attack = std::min(1.0f, static_cast<float>(i) / 36.0f);
                const float env = attack * std::exp(-t * 110.0f);
                const float click = std::exp(-t * 500.0f) * std::sin(kTwoPiAudio * 2100.0f * t) * 0.25f;
                const float sample = (std::sin(phase) * env + click) * 0.38f * smooth_tail_fade(i, n, 96);
                out[i] = float_to_pcm16(sample);
            }
            break;
        }
        case SoundKind::Equip: {
            // Crisp 38ms metallic attack paired with firm low body.
            const int n = (kSampleRate * 38) / 1000;
            out.resize(n);
            float low_phase = 0.0f;
            for (int i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
                const float progress = static_cast<float>(i) / static_cast<float>(n);
                const float low_freq = 720.0f + (480.0f - 720.0f) * progress;
                low_phase += kTwoPiAudio * low_freq / static_cast<float>(kSampleRate);
                const float attack = std::min(1.0f, static_cast<float>(i) / 14.0f);
                const float hi_env = attack * std::exp(-t * 260.0f);
                const float lo_env = attack * std::exp(-t * 95.0f);
                const float hi = std::sin(kTwoPiAudio * 2600.0f * t) * hi_env * 0.45f;
                const float lo = std::sin(low_phase) * lo_env * 0.65f;
                const float sample = (hi + lo) * 0.58f * smooth_tail_fade(i, n, 120);
                out[i] = float_to_pcm16(sample);
            }
            break;
        }
        case SoundKind::ModeSwitch: {
            // Clean 24ms double-detent pulse at 0ms and 9ms.
            const int n = (kSampleRate * 24) / 1000;
            const int second_start = (kSampleRate * 9) / 1000;
            out.resize(n);
            for (int i = 0; i < n; ++i) {
                const float t1 = static_cast<float>(i) / static_cast<float>(kSampleRate);
                const float e1 = std::min(1.0f, static_cast<float>(i) / 12.0f) * std::exp(-t1 * 320.0f);
                float s = std::sin(kTwoPiAudio * 1800.0f * t1) * e1 * 0.65f;
                if (i >= second_start) {
                    const int j = i - second_start;
                    const float t2 = static_cast<float>(j) / static_cast<float>(kSampleRate);
                    const float e2 = std::min(1.0f, static_cast<float>(j) / 12.0f) * std::exp(-t2 * 340.0f);
                    s += std::sin(kTwoPiAudio * 2800.0f * t2) * e2 * 0.8f;
                }
                const float sample = s * 0.48f * smooth_tail_fade(i, n, 80);
                out[i] = float_to_pcm16(sample);
            }
            break;
        }
        case SoundKind::Cancel: {
            // Muted 20ms downward tick.
            const int n = (kSampleRate * 20) / 1000;
            out.resize(n);
            float phase = 0.0f;
            for (int i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
                const float progress = static_cast<float>(i) / static_cast<float>(n);
                const float freq = 900.0f + (420.0f - 900.0f) * progress;
                phase += kTwoPiAudio * freq / static_cast<float>(kSampleRate);
                const float attack = std::min(1.0f, static_cast<float>(i) / 18.0f);
                const float env = attack * std::exp(-t * 170.0f);
                const float sample = std::sin(phase) * env * 0.35f * smooth_tail_fade(i, n, 72);
                out[i] = float_to_pcm16(sample);
            }
            break;
        }
        case SoundKind::Count:
        default:
            break;
    }

    if (!out.empty()) {
        out.back() = 0;
    }
    return out;
}

}  // namespace ww
