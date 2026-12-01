#include "wheel_math.hpp"

#include <algorithm>
#include <cmath>

namespace ww {

float sector_center_angle_rad(int sector_index) {
    const int wrapped = ((sector_index % kSectorCount) + kSectorCount) % kSectorCount;
    return -kPi * 0.5f + static_cast<float>(wrapped) * (kTwoPi / static_cast<float>(kSectorCount));
}

int vector_to_sector(float dx, float dy, float deadzone_dip) {
    const float dist_sq = dx * dx + dy * dy;
    const float dz = std::max(0.0f, deadzone_dip);
    if (dist_sq < dz * dz) {
        return -1;
    }

    // Shift angle so sector 0 sits centered at 12 o'clock (-pi/2) with +/- pi/8 width.
    const float angle = std::atan2(dy, dx);
    const float sector_step = kTwoPi / static_cast<float>(kSectorCount);
    float shifted = angle + kPi * 0.5f + sector_step * 0.5f;
    shifted = std::fmod(shifted, kTwoPi);
    if (shifted < 0.0f) {
        shifted += kTwoPi;
    }

    const int sector = static_cast<int>(std::floor(shifted / sector_step)) % kSectorCount;
    return sector;
}

int resolve_hover_selection(
    float dx,
    float dy,
    float deadzone_dip,
    int page_item_count,
    int current_local_index
) {
    if (page_item_count <= 0) {
        return -1;
    }

    const int clamped_count = std::min(page_item_count, kSectorCount);
    const int raw_sector = vector_to_sector(dx, dy, deadzone_dip);
    if (raw_sector < 0) {
        return (current_local_index >= 0 && current_local_index < clamped_count)
            ? current_local_index
            : -1;
    }

    if (raw_sector < clamped_count) {
        return raw_sector;
    }

    return (current_local_index >= 0 && current_local_index < clamped_count)
        ? current_local_index
        : -1;
}

int resolve_hover_selection_hysteresis(
    float dx,
    float dy,
    float deadzone_dip,
    int page_item_count,
    int current_local_index,
    float hysteresis_rad
) {
    if (page_item_count <= 0) {
        return -1;
    }

    const int clamped_count = std::min(page_item_count, kSectorCount);
    const float dist_sq = dx * dx + dy * dy;
    const float dz = std::max(0.0f, deadzone_dip);
    if (dist_sq < dz * dz) {
        return (current_local_index >= 0 && current_local_index < clamped_count)
            ? current_local_index
            : -1;
    }

    if (current_local_index >= 0 && current_local_index < clamped_count) {
        const float angle = std::atan2(dy, dx);
        const float center = sector_center_angle_rad(current_local_index);
        const float diff = std::remainder(angle - center, kTwoPi);
        const float half_sector = kTwoPi / (2.0f * static_cast<float>(kSectorCount));
        if (std::fabs(diff) <= half_sector + std::max(0.0f, hysteresis_rad)) {
            return current_local_index;
        }
    }

    const int raw_sector = vector_to_sector(dx, dy, deadzone_dip);
    if (raw_sector >= 0 && raw_sector < clamped_count) {
        return raw_sector;
    }

    return (current_local_index >= 0 && current_local_index < clamped_count)
        ? current_local_index
        : -1;
}

RadialStick update_radial_stick(RadialStick stick, float delta_x, float delta_y, float max_radius) {
    RadialStick next{stick.x + delta_x, stick.y + delta_y};
    if (max_radius <= 0.0f) {
        return {0.0f, 0.0f};
    }
    const float len_sq = next.x * next.x + next.y * next.y;
    if (len_sq > max_radius * max_radius) {
        const float len = std::sqrt(len_sq);
        const float scale = max_radius / len;
        next.x *= scale;
        next.y *= scale;
    }
    return next;
}

int step_sub_index(int current_sub, int delta, int sub_count) {
    if (sub_count <= 1) {
        return 0;
    }
    const int base = (current_sub >= 0 && current_sub < sub_count) ? current_sub : 0;
    return ((base + delta) % sub_count + sub_count) % sub_count;
}

int total_pages(int total_items) {
    if (total_items <= 0) {
        return 1;
    }
    return (total_items + kSectorCount - 1) / kSectorCount;
}

PageSlice page_slice(int total_items, int page_index) {
    if (total_items <= 0) {
        return {0, 0};
    }
    const int pages = total_pages(total_items);
    const int clamped_page = std::clamp(page_index, 0, pages - 1);
    const int start = clamped_page * kSectorCount;
    const int count = std::min(kSectorCount, total_items - start);
    return {start, count};
}

int step_global_selection(int current_global, int delta, int total_items) {
    if (total_items <= 0) {
        return -1;
    }
    if (current_global < 0 || current_global >= total_items) {
        return delta >= 0 ? 0 : (total_items - 1);
    }
    const int next = ((current_global + delta) % total_items + total_items) % total_items;
    return next;
}

float exp_smooth(float current, float target, float lambda, float dt_sec) {
    const float dt = std::clamp(dt_sec, 0.0f, 0.1f);
    const float alpha = 1.0f - std::exp(-std::max(0.0f, lambda) * dt);
    return current + (target - current) * alpha;
}

float ease_out_cubic(float t) {
    const float clamped = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - clamped;
    return 1.0f - inv * inv * inv;
}

}  // namespace ww
