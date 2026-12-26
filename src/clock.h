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
    enum class DiagnosticMode : uint8_t {
        Normal = 0,
        StaticOnly = 1,
        GearsOnly = 2,
        HandsOnly = 3,
        RefreshOnly = 4,
    };

    ClockMode() = default;
    ~ClockMode() override;

    bool create(lv_obj_t * parent) override;
    void destroy() override;
    void tick() override;
    void press() override;
    void set_suspended(bool suspended) override;
    void set_diagnostic_mode(DiagnosticMode mode)
    {
        diagnostic_mode_ = static_cast<uint8_t>(mode);
        diagnostic_static_done_ = false;
        force_redraw_ = true;
        if(timer_ != nullptr) lv_timer_ready(timer_);
    }

private:
    static constexpr int32_t kWidth = kClockWidth;
    static constexpr int32_t kHeight = kClockHeight;
    static constexpr int32_t kBytesPerPixel = 2;
    static constexpr int32_t kFrameBytes = kWidth * kHeight * kBytesPerPixel;
    static constexpr uint32_t kAnimationStepUs = 33333;
    static constexpr uint32_t kMaxTimerElapsedMs = 250;
    /* One complete back-and-forth cycle per second. At the device's 5–6 FPS,
     * the faster 500 ms cycle aliases into apparent direction reversals. */
    static constexpr uint32_t kBalancePeriodUs = 1000000;
    static constexpr uint32_t kBalanceStep =
        static_cast<uint32_t>((static_cast<uint64_t>(kAnimationStepUs) * kClockFullTurn) /
                              kBalancePeriodUs);

    /* Four-pixel damage tiles keep the common case tight. Coarser tiles are
     * used only when a frame would exceed the invalidation-area budget. */
    static constexpr int32_t kDirtyCellSize = kClockDamageCellSize;
    static constexpr int32_t kDirtyCellColumns = kClockDamageColumns;
    static constexpr int32_t kDirtyCellRows = kClockDamageRows;
    static constexpr int32_t kDirtyCellCount = kClockDamageTileCount;
    static constexpr uint32_t kMaxDirtyRects = 128;
    static constexpr uint32_t kMaxBuilderRects = 256;
    static constexpr int32_t kMergeSlackPixels = 256;
    static constexpr int32_t kFlushCoverageWords = (kWidth + 63) / 64;
#ifdef LV_INV_BUF_SIZE
    static_assert(2 * kMaxDirtyRects <= LV_INV_BUF_SIZE,
                  "Clock dirty rectangles must leave room for a pending frame");
#endif

    struct DirtyRect {
        int16_t x1 = 0;
        int16_t y1 = 0;
        int16_t x2 = 0;
        int16_t y2 = 0;
    };

    /* A read-only view of the generated delta strip. Keeping the view
     * explicit lets host tests exercise malformed data without writing flash. */
    struct GearDeltaSource {
        const uint32_t * frame_offsets;
        const uint16_t * data;
        std::size_t word_count;
        const uint16_t * palette;
        std::size_t palette_count;
    };

    struct PerformanceWindow {
        uint64_t rendered_frames = 0;
        uint64_t presented_frames = 0;
        uint64_t refresh_count = 0;
        uint64_t flush_count = 0;
        uint64_t flush_bytes = 0;
        uint64_t composition_us = 0;
        uint64_t sprite_us = 0;
        uint64_t hand_us = 0;
        uint64_t diff_us = 0;
        uint64_t invalidation_us = 0;
        uint64_t render_us = 0;
        uint64_t refresh_us = 0;
        uint64_t flush_us = 0;
        uint64_t flush_max_us = 0;
        uint64_t changed_pixels = 0;
        uint64_t dirty_pixels = 0;
        uint64_t dirty_rectangles = 0;
        uint64_t full_invalidations = 0;
        uint64_t full_flushes = 0;
        uint64_t gear_delta_bytes = 0;
        uint64_t gear_delta_tiles = 0;
    };

    lv_obj_t * parent_ = nullptr;
    lv_obj_t * image_ = nullptr;
    lv_timer_t * timer_ = nullptr;
    lv_display_t * display_ = nullptr;
    /* background_ is the current mechanical layer (dial and gears). frame_
     * adds the balance wheel, fixed overlays, hands and hub. Keeping overlays
     * out of background_ prevents translucent details from being blended twice
     * during localized recomposition. */
    uint16_t * background_ = nullptr;
    uint16_t * frame_ = nullptr;
    bool frame_swapped_ = false;
    ClockSprite gears_[kClockGearCount]{};
    ClockSprite balance_sprite_{};
    const ClockOverlayPixel * overlay_pixels_ = nullptr;
    std::size_t overlay_count_ = 0;
    lv_image_dsc_t image_descriptor_{};

    int16_t sine_[kClockSineCount]{};
    bool sine_ready_ = false;
    uint32_t movement_angle_ = 0;
    uint32_t movement_step_ = 0;
    uint32_t balance_phase_ = 0;
    int32_t gear_offsets_[kClockGearCount]{};
    int32_t balance_angle_ = 0;
    ClockTime time_{};
    bool time_valid_ = false;
    ClockHandAngles hand_angles_{};

    /* background_ stays in native RGB565 and contains only the canonical
     * dial/gears layer. Only damaged tiles are restored from it and recomposed.
     * The displayed frame remains in frame_, byte-swapped when LVGL's destination
     * uses swapped RGB565. */
    uint32_t rendered_gear_angles_[kClockGearCount]{};
    int32_t rendered_gear_frame_ = -1;
    int32_t rendered_balance_angle_ = 0;
    ClockHandAngles rendered_hand_angles_{};
    lv_area_t rendered_hand_areas_[3]{};
    bool frame_valid_ = false;
    bool force_redraw_ = false;
    bool frame_pending_ = false;

    uint8_t damage_tiles_[kDirtyCellCount]{};
    uint8_t changed_tiles_[kDirtyCellCount]{};
    DirtyRect dirty_rects_[kMaxBuilderRects]{};
    uint32_t dirty_rect_count_ = 0;
    bool damage_any_ = false;

    uint32_t timer_remainder_us_ = 0;
    uint32_t last_timer_tick_ = 0;
    uint32_t tick_count_ = 0;
    bool created_ = false;
    bool suspended_ = false;
    uint8_t diagnostic_mode_ = static_cast<uint8_t>(DiagnosticMode::Normal);
    bool diagnostic_static_done_ = false;

    PerformanceWindow performance_{};
    int64_t performance_window_started_us_ = 0;
    int64_t flush_started_us_ = 0;
    int64_t refresh_started_us_ = 0;
    uint32_t flush_area_pixels_ = 0;
    /* One bit per pixel is enough to recognize full-screen refreshes split
     * into strips. This is coverage metadata, not another framebuffer. */
    uint64_t flush_coverage_[kHeight][kFlushCoverageWords]{};
    bool refresh_has_flush_ = false;

    static void timer_callback(lv_timer_t * timer);
    static void display_event_callback(lv_event_t * event);
    static GearDeltaSource default_gear_delta_source();

    bool initialize_scene();
    bool initialize_sprites();
    bool build_overlay_pixels();
    void initialize_sine();
    void initialize_gear_phases();
    void update_time();
    void compute_balance_angle();
    void render_frame();
    void compose_full_frame();
    void compose_local_frame(const GearDeltaSource & source);
    bool apply_gear_delta(uint32_t target_frame);
    bool apply_gear_delta(uint32_t target_frame, const GearDeltaSource & source);
    uint32_t target_gear_frame() const;
    void restore_damage();
    void redraw_damage();
    void reset_dirty();
    void add_damage_area(const lv_area_t & area);
    bool area_has_damage(const lv_area_t & area) const;
    bool build_dirty_rectangles(int32_t cell_size);
    bool merge_dirty_rectangles();
    void submit_dirty();
    void advance_timer(uint32_t elapsed_ms);
    void maybe_report_performance(int64_t now_us);
    void reset_performance_window(int64_t now_us);
    void reset_flush_coverage();
    void record_flush_area(const lv_area_t & area);
    bool flush_coverage_is_full() const;

    static bool read_system_time(ClockTime & time);
    static ClockHandAngles calculate_hand_angles(int hour, int minute,
                                                  uint32_t millisecond);
    static uint32_t linked_gear_angle(uint32_t parent_angle, uint8_t parent_teeth,
                                      uint8_t teeth, int32_t offset);
};

} /* namespace winter */

#endif /* WINTER_CLOCK_H */
