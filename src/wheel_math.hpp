#pragma once

namespace ww {

constexpr int kSectorCount = 8;
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kOuterRadiusDip = 216.0f;
constexpr float kInnerRadiusDip = 104.0f;
constexpr float kIconRadiusDip = 156.0f;
constexpr float kDeadzoneDip = 24.0f;
constexpr float kSectorHysteresisRad = 3.5f * kPi / 180.0f;
constexpr float kRadialStickMaxDip = 96.0f;

struct RadialStick {
    float x = 0.0f;
    float y = 0.0f;
};

struct PageSlice {
    int start = 0;
    int count = 0;
};

enum class WheelMode {
    Apps = 0,
    Pinned = 1
};

float sector_center_angle_rad(int sector_index);
int vector_to_sector(float dx, float dy, float deadzone_dip);
int resolve_hover_selection(
    float dx,
    float dy,
    float deadzone_dip,
    int page_item_count,
    int current_local_index
);
int resolve_hover_selection_hysteresis(
    float dx,
    float dy,
    float deadzone_dip,
    int page_item_count,
    int current_local_index,
    float hysteresis_rad = kSectorHysteresisRad
);
RadialStick update_radial_stick(RadialStick stick, float delta_x, float delta_y, float max_radius);
int step_sub_index(int current_sub, int delta, int sub_count);
int total_pages(int total_items);
PageSlice page_slice(int total_items, int page_index);
int step_global_selection(int current_global, int delta, int total_items);
float exp_smooth(float current, float target, float lambda, float dt_sec);
float ease_out_cubic(float t);

}  // namespace ww
