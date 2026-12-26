#ifndef WINTER_SPEEDOMETER_H
#define WINTER_SPEEDOMETER_H

#include <cstdint>

#include "display_mode.h"
#include "instrument_scene.h"
#include "metrics.h"

namespace winter {

constexpr int32_t kNeedleBandCount = 8;

/* Tight pixel bounds for fixed vertical and horizontal bands. The unused
 * axis is retained so old and new needle orientations can be combined. */
struct NeedleBandMask {
    int16_t x_band_y_min[kNeedleBandCount];
    int16_t x_band_y_max[kNeedleBandCount];
    int16_t y_band_x_min[kNeedleBandCount];
    int16_t y_band_x_max[kNeedleBandCount];
};

/* The view depends only on the metrics interface. A network or inference
 * provider can be substituted without changing the renderer. */
class SpeedometerMode final : public DisplayMode {
public:
    explicit SpeedometerMode(MetricsProvider & provider);
    ~SpeedometerMode() override;

    /* Configuration is normally selected before create(). Changing providers
     * while visible is rejected by leaving the current provider in place. */
    void set_metrics_provider(MetricsProvider & provider);

    bool create(lv_obj_t * parent) override;
    void destroy() override;
    void tick() override;
    /* Short presses are intentionally reserved for a future view action. */
    void press() override;
    void set_suspended(bool suspended) override;

private:
    static constexpr int32_t kWidth = 360;
    static constexpr int32_t kHeight = 360;
    static constexpr int32_t kCenterX = 180;
    static constexpr int32_t kCenterY = 180;
    static constexpr int32_t kSegmentCount = 60;
    static constexpr int32_t kMaxDirtyRects = 160;
    static constexpr int32_t kStartupTicks = 72;
    static constexpr int32_t kNumericIntervalTicks = 5;
    static constexpr int32_t kPeakHoldTicks = 120;
    static constexpr int32_t kPeakFadeTicks = 30;
    static constexpr uint8_t kPeakHighlightAlpha = 180;
    static constexpr uint8_t kPeakAlpha = 90;
    static constexpr int32_t kPeakMaskSize = 20;
    static constexpr float kThinkingBreathSeconds = 2.4f;
    static constexpr int32_t kBytesPerPixel = 2;
    static constexpr int32_t kFrameBytes = kWidth * kHeight * kBytesPerPixel;
    static constexpr float kDecodeMaximum = RADAR360_DECODE_MAX_TOK_S;
    static constexpr float kPrefillMaximum = RADAR360_PREFILL_MAX_TOK_S;
    /* Digital readings are not limited to the gauge scales; only the fixed
     * display wells limit them. These mirror the instrument scene capacities
     * so the animated values can saturate before integer conversion. */
    static constexpr float kDecodeDisplayMaximum =
        static_cast<float>(kInstrumentDecodeMaxDisplayTenths) / 10.0f;
    static constexpr int32_t kDecodeDisplayMaximumTenths =
        static_cast<int32_t>(kInstrumentDecodeMaxDisplayTenths);
    static constexpr int32_t kPrefillDisplayMaximum =
        static_cast<int32_t>(kInstrumentPrefillMaxDisplayValue);

    lv_obj_t * parent_ = nullptr;
    lv_obj_t * image_ = nullptr;
    lv_timer_t * timer_ = nullptr;
    uint16_t * background_ = nullptr;
    uint16_t * frame_ = nullptr;
    lv_image_dsc_t image_descriptor_{};
    MetricsProvider * provider_;

    MetricsSample target_{};
    float needle_value_ = 0;
    float needle_velocity_ = 0;
    /* Unclamped twin of the needle spring that feeds the digital decode
     * digits, so out-of-scale readings keep counting past the gauge end. */
    float decode_reading_value_ = 0;
    float decode_reading_velocity_ = 0;
    float prefill_value_ = 0;
    float illumination_ = 0;
    float thinking_illumination_ = 0;
    float thinking_phase_ = 0;
    int32_t tick_count_ = 0;
    int32_t startup_tick_ = 0;
    bool startup_active_ = true;
    bool created_ = false;
    bool suspended_ = false;
    bool numeric_update_pending_ = false;
    uint32_t last_timer_tick_ = 0;
    float timer_remainder_ = 0.0f;

    /* The highest valid decode reading lives as long as this mode object.
     * View destruction and night-mode suspension must not clear it. */
    float peak_value_ = 0;
    int32_t peak_hold_ticks_ = 0;
    float drawn_peak_value_ = -1;
    uint8_t drawn_peak_alpha_ = 0;
    lv_area_t drawn_peak_area_{};
    uint8_t drawn_peak_mask_[kPeakMaskSize * kPeakMaskSize]{};
    float drawn_needle_value_ = -1;
    lv_area_t drawn_needle_area_{};
    NeedleBandMask drawn_needle_bands_{};
    int32_t drawn_decode_tenths_ = -1;
    int32_t drawn_prefill_value_ = -1;
    uint8_t drawn_thinking_intensity_ = 0;
    uint8_t previous_segment_intensity_[kSegmentCount]{};
    float segment_directions_[kSegmentCount][2][4]{};
    lv_area_t segment_areas_[kSegmentCount]{};

    lv_area_t dirty_[kMaxDirtyRects]{};
    uint8_t dirty_count_ = 0;
    int16_t sine_[1024]{};

    static void timer_callback(lv_timer_t * timer);

    bool initialize_scene();
    void initialize_sine();
    void update_startup();
    void update_needle(float target);
    void update_decode_reading(float target);
    void update_prefill(float target);
    void update_thinking(bool active);
    void update_peak(float value);
    void advance();
    void advance_timer(uint32_t elapsed_ms);
    void render_frame();
    void render_dynamic();
    bool render_arc();
    void render_arc_segment(int32_t index, const lv_area_t * clip = nullptr);
    void render_arc_segments_in_area(const lv_area_t & area);
    void render_needle();
    void draw_decode_value(int32_t decode_tenths);
    void draw_prefill_value(int32_t prefill_integer);
    void render_numbers();
    void render_thinking_light(bool force = false);
    void render_peak(bool force = false);
    void draw_needle(float value, NeedleBandMask * bands = nullptr,
                     const lv_area_t * clip = nullptr);
    void draw_peak(float value, uint8_t alpha, const lv_area_t & area);
    void restore_peak();
    uint8_t segment_intensity(int32_t index) const;
    bool segment_contains(int32_t index, int32_t x, int32_t y, bool core_only = false) const;
    bool segment_contains(int32_t index, float dx, float dy, float radius,
                          bool core_only) const;
    lv_area_t segment_area(int32_t index) const;
    lv_area_t needle_area(float value) const;
    lv_area_t peak_area(float value) const;
    void gauge_direction(float angle, float & x, float & y) const;
    void restore_needle(float value);
    void restore_area(const lv_area_t & area);
    void add_needle_bands(const NeedleBandMask & bands, bool split_x);
    void add_dirty(const lv_area_t & area);
    void submit_dirty();
};

} /* namespace winter */

#endif /* WINTER_SPEEDOMETER_H */
