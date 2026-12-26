#ifndef WINTER_SNOW_GLOBE_H
#define WINTER_SNOW_GLOBE_H

#include <cstdint>

#include "display_mode.h"
#include "scene.h"

namespace winter {

class SnowGlobeMode final : public DisplayMode {
public:
    SnowGlobeMode() = default;
    ~SnowGlobeMode() override;

    bool create(lv_obj_t * parent) override;
    void destroy() override;
    void tick() override;
    void press() override;
    void set_suspended(bool suspended) override;

private:
    static constexpr int32_t kWidth = 360;
    static constexpr int32_t kHeight = 360;
    static constexpr int32_t kFixedOne = 256;
    static constexpr int32_t kCalmFlakeCount = 64;
    static constexpr int32_t kFlakeCount = 640;
    /* Only calm frames use individual rectangles. Storm and fade-out frames
     * submit one bounded globe area, so the extra storm flakes do not require
     * a correspondingly large invalidation array. */
    static constexpr int32_t kMaxCalmDirtyRects = kCalmFlakeCount * 2;
    static constexpr int32_t kStormDuration = 300;
    static constexpr int32_t kMaxStormRemaining = 360;
    static constexpr int32_t kStormExtension = 120;
    static constexpr int32_t kSceneCenterX = 180;
    static constexpr int32_t kSceneCenterY = 180;
    static constexpr int32_t kSnowRadius = 179;

    struct Flake {
        int32_t x = 0;
        int32_t y = 0;
        int32_t vx = 0;
        int32_t vy = 0;
        int32_t fall_speed = 0;
        int32_t phase = 0;
        int32_t sway = 0;
        int16_t draw_x = 0;
        int16_t draw_y = 0;
        int16_t previous_x = 0;
        int16_t previous_y = 0;
        uint8_t size = 1;
        uint8_t alpha = 255;
        uint8_t depth = 0;
        uint8_t opacity = 255;
        uint8_t previous_opacity = 255;
        uint8_t birth = 0;
        uint8_t retire = 0;
        uint8_t turbulence_rate = 1;
        uint16_t color = 0;
    };

    lv_obj_t * parent_ = nullptr;
    lv_obj_t * image_ = nullptr;
    lv_timer_t * timer_ = nullptr;
    uint16_t * background_ = nullptr;
    uint16_t * frame_ = nullptr;
    lv_image_dsc_t image_descriptor_{};
    Flake flakes_[kFlakeCount]{};
    int16_t sine_[256]{};
    int16_t storm_curve_[kStormDuration + 1]{};
    uint8_t masks_[6][25]{};
    lv_area_t dirty_[kMaxCalmDirtyRects]{};
    uint8_t dirty_count_ = 0;
    uint32_t tick_count_ = 0;
    uint32_t random_state_ = 0x6d2b79f5u;
    int32_t storm_age_ = 0;
    int32_t storm_remaining_ = 0;
    bool storm_was_active_ = false;
    bool created_ = false;
    bool suspended_ = false;

    static void timer_callback(lv_timer_t * timer);

    bool initialize_scene();
    void initialize_flakes();
    void initialize_masks();
    uint32_t random();
    int16_t sine(int32_t index) const;
    void respawn(Flake & flake, bool scattered = false);
    void launch_from_bottom(Flake & flake);
    int32_t storm_strength() const;
    int32_t storm_opacity(int32_t index) const;
    void update_flakes();
    void composite_flakes();
    void restore_flake(const Flake & flake, int16_t x, int16_t y);
    void draw_flake(const Flake & flake);
    void add_dirty(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
    void submit_dirty_areas();
    bool flake_position_changed(const Flake & flake) const;
};

} /* namespace winter */

#endif /* WINTER_SNOW_GLOBE_H */
