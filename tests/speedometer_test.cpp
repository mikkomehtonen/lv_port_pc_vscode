#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

/* Include dependencies before changing access only for the class under test. */
#include "display_mode.h"
#include "instrument_scene.h"
#include "scene.h"
#include "simulated_metrics.h"
#define private public
#include "speedometer.h"
#undef private

#include "platform.h"

namespace {

using winter::MetricsProvider;
using winter::MetricsSample;
using winter::SimulatedMetricsProvider;
using winter::SpeedometerMode;

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

struct TestProvider final : MetricsProvider {
    MetricsSample sample{};
    int updates = 0;
    MetricsSample update(float) override
    {
        ++updates;
        return sample;
    }
};

std::vector<uint16_t> flushed_screen;

void display_flush_cb(lv_display_t * display, const lv_area_t * area, uint8_t * px_map)
{
    lv_area_t flushed = *area;
    lv_area_move(&flushed, -lv_display_get_offset_x(display), -lv_display_get_offset_y(display));
    const uint32_t stride = lv_display_get_buf_active(display)->header.stride;
    const int32_t width = lv_area_get_width(&flushed);
    const int32_t height = lv_area_get_height(&flushed);
    for(int32_t y = 0; y < height; ++y) {
        const uint8_t * source = px_map + static_cast<uint32_t>(y) * stride;
        std::memcpy(flushed_screen.data() + (flushed.y1 + y) * 360 + flushed.x1,
                    source, static_cast<std::size_t>(width) * sizeof(uint16_t));
    }
    lv_display_flush_ready(display);
}

struct Fixture {
    explicit Fixture(MetricsProvider & provider) : mode(provider)
    {
        mode.background_ = static_cast<uint16_t *>(winter::platform_alloc(mode.kFrameBytes));
        mode.frame_ = static_cast<uint16_t *>(winter::platform_alloc(mode.kFrameBytes));
        expect(mode.background_ != nullptr && mode.frame_ != nullptr, "framebuffer allocation failed");
        std::memset(mode.background_, 0, mode.kFrameBytes);
        std::memset(mode.frame_, 0, mode.kFrameBytes);
        mode.created_ = true;
        mode.initialize_sine();
    }

    ~Fixture() { mode.destroy(); }

    SpeedometerMode mode;
};

void test_peak_restore_preserves_untouched_pixels()
{
    SimulatedMetricsProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.peak_value_ = 100.0f;
    mode.peak_hold_ticks_ = mode.kPeakHoldTicks;
    mode.render_peak();
    expect(mode.drawn_peak_alpha_ != 0, "peak marker was not drawn");

    const lv_area_t area = mode.drawn_peak_area_;
    int32_t test_x = -1;
    int32_t test_y = -1;
    for(int32_t y = area.y1; y <= area.y2 && test_x < 0; ++y) {
        for(int32_t x = area.x1; x <= area.x2; ++x) {
            const int32_t mask_index = (y - area.y1) * (area.x2 - area.x1 + 1) + x - area.x1;
            if(mode.drawn_peak_mask_[mask_index] != 0) continue;
            bool in_arc = false;
            for(int32_t segment = 0; segment < mode.kSegmentCount; ++segment) {
                if(mode.segment_contains(segment, x, y) || mode.segment_contains(segment, x, y, true))
                    in_arc = true;
            }
            if(!in_arc) {
                test_x = x;
                test_y = y;
                break;
            }
        }
    }
    expect(test_x >= 0, "could not find an untouched pixel in the peak bounds");
    const uint16_t sentinel = winter::pack_color(winter::Color{201, 102, 53});
    mode.frame_[test_y * 360 + test_x] = sentinel;

    mode.peak_hold_ticks_ = 0;
    mode.render_peak(true);
    expect(mode.frame_[test_y * 360 + test_x] == sentinel,
           "peak restoration erased a pixel outside the marker");
}

void test_peak_move_preserves_lit_arc()
{
    SimulatedMetricsProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.prefill_value_ = mode.kPrefillMaximum * 0.5f;
    mode.illumination_ = 1.0f;
    mode.render_arc();
    const std::vector<uint16_t> arc_only(mode.frame_, mode.frame_ + 360 * 360);

    mode.peak_value_ = 50.0f;
    mode.peak_hold_ticks_ = mode.kPeakHoldTicks;
    mode.render_peak();
    const lv_area_t old_area = mode.drawn_peak_area_;
    mode.peak_value_ = 400.0f;
    mode.render_peak();

    for(int32_t y = old_area.y1; y <= old_area.y2; ++y) {
        for(int32_t x = old_area.x1; x <= old_area.x2; ++x) {
            const int32_t pixel = y * 360 + x;
            if(arc_only[pixel] != mode.background_[pixel])
                expect(mode.frame_[pixel] == arc_only[pixel],
                       "moving the peak erased an illuminated arc pixel");
        }
    }
}

void test_peak_persists_with_visible_fade_floor()
{
    SimulatedMetricsProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;

    mode.update_peak(200.0f);
    expect(mode.peak_value_ == 200.0f && mode.peak_hold_ticks_ == mode.kPeakHoldTicks,
           "a new decode peak was not recorded");
    mode.render_peak();
    const uint8_t highlighted = mode.drawn_peak_alpha_;
    expect(highlighted == mode.kPeakHighlightAlpha, "new peak was not highlighted");
    const lv_area_t original_area = mode.drawn_peak_area_;

    uint8_t previous = highlighted;
    for(int32_t hold = mode.kPeakFadeTicks; hold >= 0; --hold) {
        mode.peak_hold_ticks_ = hold;
        mode.render_peak();
        expect(mode.drawn_peak_alpha_ <= previous, "peak fade increased brightness");
        previous = mode.drawn_peak_alpha_;
    }
    expect(previous == mode.kPeakAlpha && previous > 0,
           "expired peak marker did not retain a visible brightness");
    expect(mode.drawn_peak_value_ == 200.0f, "peak value changed while fading");

    mode.update_peak(100.0f);
    mode.render_peak();
    expect(mode.peak_value_ == 200.0f && mode.drawn_peak_alpha_ == mode.kPeakAlpha,
           "a lower reading replaced or hid the recorded peak");
    expect(mode.drawn_peak_area_.x1 == original_area.x1 &&
           mode.drawn_peak_area_.y1 == original_area.y1 &&
           mode.drawn_peak_area_.x2 == original_area.x2 &&
           mode.drawn_peak_area_.y2 == original_area.y2,
           "a lower reading moved the peak marker");

    mode.update_peak(300.0f);
    expect(mode.peak_value_ == 300.0f && mode.peak_hold_ticks_ == mode.kPeakHoldTicks,
           "a new peak did not restart the highlight timer");
    mode.render_peak();
    const lv_area_t moved_area = mode.peak_area(300.0f);
    expect(mode.drawn_peak_alpha_ == mode.kPeakHighlightAlpha &&
           mode.drawn_peak_value_ == 300.0f &&
           mode.drawn_peak_area_.x1 == moved_area.x1 &&
           mode.drawn_peak_area_.y1 == moved_area.y1 &&
           mode.drawn_peak_area_.x2 == moved_area.x2 &&
           mode.drawn_peak_area_.y2 == moved_area.y2,
           "new peak did not move and highlight the marker");
}

void test_peak_ignores_idle_prefill_and_invalid_decode()
{
    TestProvider provider;
    provider.sample = {200.0f, 10000.0f};
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.startup_active_ = false;

    mode.advance();
    expect(mode.peak_value_ == 200.0f, "valid decode sample was not recorded");

    provider.sample = {0.0f, 1000000.0f};
    mode.advance();
    expect(mode.peak_value_ == 200.0f, "idle decode or prefill changed the peak");

    provider.sample = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
    mode.advance();
    expect(mode.peak_value_ == 200.0f && mode.target_.decode_tok_s == 0.0f,
           "NaN decode sample affected the peak");

    provider.sample = {std::numeric_limits<float>::infinity(), 0.0f};
    mode.advance();
    expect(mode.peak_value_ == 200.0f && mode.target_.decode_tok_s == 0.0f,
           "infinite decode sample affected the peak");

    provider.sample = {-50.0f, 500000.0f};
    mode.advance();
    expect(mode.peak_value_ == 200.0f, "negative decode sample affected the peak");

    provider.sample = {100.0f, 500000.0f};
    mode.advance();
    expect(mode.peak_value_ == 200.0f, "lower decode or prefill sample affected the peak");

    provider.sample = {300.0f, 0.0f};
    mode.advance();
    expect(mode.peak_value_ == 300.0f && mode.peak_hold_ticks_ == mode.kPeakHoldTicks,
           "valid increased decode sample did not update the peak");
}

void test_arc_dirty_areas_stay_separate()
{
    SimulatedMetricsProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.image_ = reinterpret_cast<lv_obj_t *>(&mode);
    mode.dirty_count_ = 0;
    for(int32_t segment = 0; segment < mode.kSegmentCount; ++segment)
        mode.add_dirty(mode.segment_area(segment));

    expect(mode.dirty_count_ == mode.kSegmentCount,
           "adjacent arc dirty rectangles were merged");
    for(int32_t segment = 0; segment < mode.kSegmentCount; ++segment) {
        const lv_area_t expected = mode.segment_area(segment);
        bool found = false;
        for(uint8_t i = 0; i < mode.dirty_count_; ++i) {
            const lv_area_t & actual = mode.dirty_[i];
            if(actual.x1 == expected.x1 && actual.y1 == expected.y1 &&
               actual.x2 == expected.x2 && actual.y2 == expected.y2) found = true;
        }
        expect(found, "an arc dirty rectangle was lost or enlarged");
    }
    mode.image_ = nullptr;
}

void test_non_finite_samples_are_clamped_to_zero()
{
    TestProvider provider;
    provider.sample = {std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity()};
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.startup_active_ = false;
    mode.tick();
    expect(std::isfinite(mode.target_.decode_tok_s) && mode.target_.decode_tok_s == 0.0f,
           "NaN decode sample was not sanitized");
    expect(std::isfinite(mode.target_.prefill_tok_s) && mode.target_.prefill_tok_s == 0.0f,
           "infinite prefill sample was not sanitized");
    expect(std::isfinite(mode.needle_value_) && std::isfinite(mode.prefill_value_),
           "non-finite animation state");
    expect(std::isfinite(mode.peak_value_) && mode.peak_value_ == 0.0f,
           "non-finite peak state");

    provider.sample = {std::numeric_limits<float>::infinity(),
                       std::numeric_limits<float>::quiet_NaN()};
    mode.tick();
    expect(mode.target_.decode_tok_s == 0.0f && mode.target_.prefill_tok_s == 0.0f,
           "second non-finite sample was not sanitized");
    expect(std::isfinite(mode.peak_value_), "peak became non-finite");
}

void test_timer_accumulates_elapsed_time_with_bounded_catch_up()
{
    TestProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.startup_active_ = false;
    mode.tick_count_ = 0;
    mode.timer_remainder_ = 0.0f;

    mode.advance_timer(16);
    expect(mode.tick_count_ == 0 && provider.updates == 0,
           "short timer interval advanced the animation");
    mode.advance_timer(18);
    expect(mode.tick_count_ == 1 && provider.updates == 1,
           "accumulated timer interval did not advance exactly one step");
    mode.advance_timer(100);
    expect(mode.tick_count_ == 4 && provider.updates == 4,
           "timer did not catch up with fixed steps");

    mode.timer_remainder_ = 0.0f;
    const int32_t before_stall = mode.tick_count_;
    mode.advance_timer(1000);
    expect(mode.tick_count_ == before_stall + 7,
           "long stall was not bounded to the catch-up limit");
    expect(provider.updates == mode.tick_count_, "timer updated metrics more than once per step");
}

void test_numeric_update_leaves_unchanged_well_untouched()
{
    SimulatedMetricsProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.image_ = reinterpret_cast<lv_obj_t *>(&mode);
    mode.dirty_count_ = 0;
    mode.drawn_needle_value_ = -1.0f;
    mode.drawn_decode_tenths_ = 0;
    mode.drawn_prefill_value_ = 0;
    mode.needle_value_ = 100.0f;
    mode.decode_reading_value_ = 100.0f;
    mode.prefill_value_ = 0.0f;

    constexpr int32_t sentinel_x = 130;
    constexpr int32_t sentinel_y = 280;
    const uint16_t sentinel = winter::pack_color(winter::Color{201, 102, 53});
    mode.frame_[sentinel_y * 360 + sentinel_x] = sentinel;
    mode.render_numbers();

    expect(mode.frame_[sentinel_y * 360 + sentinel_x] == sentinel,
           "unchanged numeric well was redrawn");
    expect(mode.drawn_decode_tenths_ == 1000 && mode.drawn_prefill_value_ == 0,
           "numeric values were not tracked independently");
    bool decode_dirty = false;
    bool prefill_dirty = false;
    for(uint8_t i = 0; i < mode.dirty_count_; ++i) {
        const lv_area_t & area = mode.dirty_[i];
        if(area.x1 == 108 && area.y1 == 214 && area.x2 == 252 && area.y2 == 246)
            decode_dirty = true;
        if(area.x1 == 124 && area.y1 == 272 && area.x2 == 236 && area.y2 == 297)
            prefill_dirty = true;
    }
    expect(decode_dirty && !prefill_dirty, "numeric invalidation was not selective");
    mode.image_ = nullptr;
}

void test_digital_readings_exceed_scale_maximums()
{
    TestProvider provider;
    /* Both rates exceed their gauge scale maximums (500 / 20000 tok/s). */
    provider.sample = {750.0f, 45000.0f};
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.startup_active_ = false;

    for(int i = 0; i < 240; ++i) mode.advance();

    /* Graphical indicators stay clamped to the gauge scale. */
    expect(mode.needle_value_ <= mode.kDecodeMaximum + 0.001f,
           "needle animation exceeded the gauge scale");
    expect(mode.segment_intensity(0) == mode.segment_intensity(30) &&
           mode.segment_intensity(30) == mode.segment_intensity(59) &&
           mode.segment_intensity(0) > 200,
           "prefill arc did not saturate above the gauge scale");

    /* Digital displays retain the measured throughput. */
    mode.render_numbers();
    expect(mode.drawn_decode_tenths_ == 7500,
           "decode digits were clamped to the gauge scale");
    expect(mode.drawn_prefill_value_ == 45000,
           "prefill digits were clamped to the gauge scale");

    /* The stored peak retains the measured rate, while its marker is drawn
     * at the clamped gauge position. */
    expect(mode.peak_value_ == 750.0f, "stored peak did not retain the measured rate");
    mode.peak_hold_ticks_ = mode.kPeakHoldTicks;
    mode.render_peak();
    const lv_area_t clamped = mode.peak_area(mode.kDecodeMaximum);
    expect(mode.drawn_peak_value_ == 750.0f &&
           mode.drawn_peak_area_.x1 == clamped.x1 && mode.drawn_peak_area_.y1 == clamped.y1 &&
           mode.drawn_peak_area_.x2 == clamped.x2 && mode.drawn_peak_area_.y2 == clamped.y2,
           "peak marker was not drawn at the clamped gauge position");

    /* In-range readings keep displaying and animating exactly as before. */
    provider.sample = {250.0f, 12000.0f};
    for(int i = 0; i < 240; ++i) mode.advance();
    mode.render_numbers();
    expect(mode.drawn_decode_tenths_ == 2500 && mode.drawn_prefill_value_ == 12000,
           "in-range digital readings changed");
    expect(std::fabs(mode.needle_value_ - 250.0f) < 0.5f,
           "in-range needle animation changed");
}

void test_numeric_capacity_saturates_and_fits_wells()
{
    /* The widest displayable strings fit inside the fixed wells. */
    expect(winter::instrument_text_width("9999.9", winter::kInstrumentDecodeNumericScale) <=
               winter::kInstrumentDecodeWell.width,
           "decode capacity digits do not fit the decode well");
    expect(winter::instrument_text_width("999999", winter::kInstrumentPrefillNumericScale) <=
               winter::kInstrumentPrefillWell.width,
           "prefill capacity digits do not fit the prefill well");

    TestProvider provider;
    /* Far beyond both display capacities. */
    provider.sample = {1000000.0f, 1000000000.0f};
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    mode.startup_active_ = false;

    for(int i = 0; i < 240; ++i) mode.advance();
    mode.render_numbers();

    /* Readings saturate at the well capacity instead of wrapping in the
     * former uint16 API or clamping to the gauge scale. Both capacities
     * exceed 65535, which also guards against truncation. */
    expect(mode.drawn_decode_tenths_ == 99999,
           "decode digits did not saturate at the display capacity");
    expect(mode.drawn_prefill_value_ == 999999,
           "prefill digits did not saturate at the display capacity");
}

void test_thinking_light_breathes_and_restores_unlit_artwork()
{
    TestProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    winter::render_instrument_scene(mode.background_);
    std::memcpy(mode.frame_, mode.background_, mode.kFrameBytes);
    mode.startup_active_ = false;

    expect(winter::instrument_text_width("THINK", winter::kInstrumentThinkingLightTextScale) == 58,
           "THINK label geometry changed unexpectedly");
    mode.render_thinking_light(true);
    expect(std::memcmp(mode.frame_, mode.background_, mode.kFrameBytes) == 0,
           "initial unlit warning light did not preserve the baked artwork");

    provider.sample = {250.0f, 0.0f, true};
    uint8_t previous = 0;
    bool saw_illumination = false;
    bool saw_breathing = false;
    for(int frame = 0; frame < 180; ++frame) {
        mode.advance();
        mode.render_thinking_light();
        saw_illumination = saw_illumination || mode.drawn_thinking_intensity_ != 0;
        saw_breathing = saw_breathing ||
                        (previous != 0 && mode.drawn_thinking_intensity_ != previous);
        previous = mode.drawn_thinking_intensity_;
    }
    expect(saw_illumination && saw_breathing,
           "active THINK lamp did not illuminate with a breathing intensity");
    bool changed_pixel = false;
    const winter::InstrumentRect & well = winter::kInstrumentThinkingLightWell;
    for(int y = well.y; y < well.y + well.height; ++y) {
        for(int x = well.x; x < well.x + well.width; ++x) {
            const int pixel = y * 360 + x;
            changed_pixel = changed_pixel || mode.frame_[pixel] != mode.background_[pixel];
        }
    }
    expect(changed_pixel, "THINK illumination did not change the warning-light well");

    provider.sample.thinking = false;
    for(int frame = 0; frame < 240; ++frame) {
        mode.advance();
        mode.render_thinking_light();
    }
    expect(mode.drawn_thinking_intensity_ == 0,
           "inactive THINK lamp did not return to zero intensity");
    expect(std::memcmp(mode.frame_, mode.background_, mode.kFrameBytes) == 0,
           "turning THINK off did not restore the exact unlit artwork");
}

void test_thinking_light_composites_over_needle()
{
    TestProvider provider;
    Fixture fixture(provider);
    SpeedometerMode & mode = fixture.mode;
    winter::render_instrument_scene(mode.background_);
    std::memcpy(mode.frame_, mode.background_, mode.kFrameBytes);
    mode.startup_active_ = false;

    /* At 150 tok/s the needle crosses the upper-left warning-light well. */
    mode.needle_value_ = 150.0f;
    mode.drawn_needle_value_ = -1.0f;
    mode.render_needle();
    const std::vector<uint16_t> needle_only(mode.frame_, mode.frame_ + 360 * 360);
    mode.thinking_illumination_ = 1.0f;
    mode.render_thinking_light(true);

    bool preserved_needle = false;
    bool drew_light = false;
    const winter::InstrumentRect & well = winter::kInstrumentThinkingLightWell;
    for(int y = well.y; y < well.y + well.height; ++y) {
        for(int x = well.x; x < well.x + well.width; ++x) {
            const int pixel = y * 360 + x;
            if(needle_only[pixel] == mode.background_[pixel]) continue;
            preserved_needle = preserved_needle || mode.frame_[pixel] == needle_only[pixel];
            drew_light = drew_light || mode.frame_[pixel] != needle_only[pixel];
        }
    }
    expect(preserved_needle && drew_light,
           "warning-light compositing erased the needle or failed to draw the lamp");

    /* Moving the needle away must restore the well to background plus light. */
    mode.needle_value_ = 250.0f;
    mode.render_needle();
    mode.render_thinking_light(true);
    std::vector<uint16_t> expected(mode.background_, mode.background_ + 360 * 360);
    winter::instrument_draw_thinking_light(expected.data(), mode.background_, 255);
    for(int y = well.y; y < well.y + well.height; ++y) {
        for(int x = well.x; x < well.x + well.width; ++x) {
            const int pixel = y * 360 + x;
            expect(mode.frame_[pixel] == expected[pixel],
                   "moving the needle left stale pixels in the warning-light well");
        }
    }
}

void expect_display_matches(lv_display_t * display, SpeedometerMode & mode, int frame)
{
    lv_refr_now(display);
    for(int i = 0; i < 360 * 360; ++i) {
        if(flushed_screen[i] != mode.frame_[i]) {
            std::cerr << "display mismatch at frame " << frame << ", pixel " << i << '\n';
            throw std::runtime_error("invalidated pixels did not reach the display");
        }
    }
}

void test_display_invalidation_preserves_every_frame()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 90 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, display_flush_cb);
    flushed_screen.assign(360 * 360, 0);

    SimulatedMetricsProvider provider;
    SpeedometerMode mode(provider);
    expect(mode.create(lv_screen_active()), "speedometer creation failed");
    lv_timer_pause(mode.timer_);
    expect_display_matches(display, mode, -1);
    for(int frame = 0; frame < 300; ++frame) {
        if(frame == 150)
            provider.set_scenario(SimulatedMetricsProvider::Scenario::Maximum);
        if(frame == 210)
            provider.set_scenario(SimulatedMetricsProvider::Scenario::Thinking);
        if(frame == 280)
            provider.set_scenario(SimulatedMetricsProvider::Scenario::Idle);
        mode.tick();
        expect_display_matches(display, mode, frame);
    }

    mode.destroy();
    lv_display_delete(display);
    lv_deinit();
}

} /* namespace */

int main()
{
    try {
        test_peak_restore_preserves_untouched_pixels();
        test_peak_move_preserves_lit_arc();
        test_peak_persists_with_visible_fade_floor();
        test_peak_ignores_idle_prefill_and_invalid_decode();
        test_arc_dirty_areas_stay_separate();
        test_non_finite_samples_are_clamped_to_zero();
        test_timer_accumulates_elapsed_time_with_bounded_catch_up();
        test_numeric_update_leaves_unchanged_well_untouched();
        test_digital_readings_exceed_scale_maximums();
        test_numeric_capacity_saturates_and_fits_wells();
        test_thinking_light_breathes_and_restores_unlit_artwork();
        test_thinking_light_composites_over_needle();
        test_display_invalidation_preserves_every_frame();
        std::cout << "speedometer tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
