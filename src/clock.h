#ifndef WINTER_CLOCK_H
#define WINTER_CLOCK_H

#include <cstddef>
#include <cstdint>

#include "clock_scene.h"
#include "display_mode.h"

namespace winter {

struct ClockTime {
    int hour = 12;
    int minute = 0;
    /* Milliseconds within the current minute, including the fractional second. */
    uint32_t millisecond = 0;
};

struct ClockHandAngles {
    uint32_t hour = 0;
    uint32_t minute = 0;
    uint32_t second = 0;
};

class ClockMode final : public DisplayMode {
public:
    ClockMode() = default;
    ~ClockMode() override;

    bool create(lv_obj_t * parent) override;
    void destroy() override;
    void tick() override;
    void press() override;
    void set_suspended(bool suspended) override;

private:
    static constexpr int32_t kWidth = kClockWidth;
    static constexpr int32_t kHeight = kClockHeight;
    static constexpr int32_t kBytesPerPixel = 2;
    static constexpr int32_t kFrameBytes = kWidth * kHeight * kBytesPerPixel;
    static constexpr uint32_t kAnimationStepUs = 33333;
    static constexpr uint32_t kMaxTimerElapsedMs = 250;
    static constexpr uint32_t kMasterRotationUs = 12000000;
    static constexpr uint32_t kBalancePeriodUs = 500000;
    static constexpr uint32_t kMasterStep =
        static_cast<uint32_t>((static_cast<uint64_t>(kAnimationStepUs) * kClockFullTurn) /
                              kMasterRotationUs);
    static constexpr uint32_t kBalanceStep =
        static_cast<uint32_t>((static_cast<uint64_t>(kAnimationStepUs) * kClockFullTurn) /
                              kBalancePeriodUs);
    static constexpr int32_t kDirtyCellSize = 24;
    static constexpr int32_t kDirtyCellColumns = (kWidth + kDirtyCellSize - 1) / kDirtyCellSize;
    static constexpr int32_t kDirtyCellRows = (kHeight + kDirtyCellSize - 1) / kDirtyCellSize;
    static constexpr int32_t kDirtyCellCount = kDirtyCellColumns * kDirtyCellRows;
#ifdef LV_INV_BUF_SIZE
    static_assert(kDirtyCellCount < LV_INV_BUF_SIZE,
                  "Clock dirty grid must leave room in LVGL's invalidation buffer");
#endif

    lv_obj_t * parent_ = nullptr;
    lv_obj_t * image_ = nullptr;
    lv_timer_t * timer_ = nullptr;
    uint16_t * background_ = nullptr;
    uint16_t * frame_ = nullptr;
    ClockSprite gears_[kClockGearCount]{};
    ClockSprite balance_sprite_{};
    const ClockOverlayPixel * overlay_pixels_ = nullptr;
    std::size_t overlay_count_ = 0;
    lv_image_dsc_t image_descriptor_{};

    int16_t sine_[kClockSineCount]{};
    bool sine_ready_ = false;
    uint32_t movement_angle_ = 0;
    uint32_t balance_phase_ = 0;
    uint32_t gear_angles_[kClockGearCount]{};
    int32_t gear_zero_angles_[kClockGearCount]{};
    int32_t gear_offsets_[kClockGearCount]{};
    int32_t balance_angle_ = 0;
    ClockTime time_{};
    bool time_valid_ = false;
    ClockHandAngles hand_angles_{};

    uint32_t timer_remainder_us_ = 0;
    uint32_t last_timer_tick_ = 0;
    uint32_t tick_count_ = 0;
    int16_t dirty_x1_[kDirtyCellCount]{};
    int16_t dirty_y1_[kDirtyCellCount]{};
    int16_t dirty_x2_[kDirtyCellCount]{};
    int16_t dirty_y2_[kDirtyCellCount]{};
    bool created_ = false;
    bool suspended_ = false;

    static void timer_callback(lv_timer_t * timer);

    bool initialize_scene();
    bool initialize_sprites();
    bool build_overlay_pixels();
    void initialize_sine();
    void initialize_gear_phases();
    void update_time();
    void compute_gear_angles();
    void render_frame();
    void reset_dirty();
    void add_dirty_pixel(int32_t x, int32_t y);
    void submit_dirty();
    void advance_timer(uint32_t elapsed_ms);

    static bool read_system_time(ClockTime & time);
    static ClockHandAngles calculate_hand_angles(int hour, int minute,
                                                  uint32_t millisecond);
    static uint32_t linked_gear_angle(uint32_t parent_angle, uint8_t parent_teeth,
                                      uint8_t teeth, int32_t offset);
};

} /* namespace winter */

#endif /* WINTER_CLOCK_H */
