#pragma once

#include <cstdint>
#include <vector>

namespace ww {

constexpr int kSampleRate = 48000;

enum class SoundKind {
    Tick = 0,
    Open,
    Equip,
    ModeSwitch,
    Cancel,
    Count
};

std::vector<int16_t> synthesize_sound(SoundKind kind);

}  // namespace ww
