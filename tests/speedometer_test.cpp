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
    MetricsSample update(float) override { return sample; }
};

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

} /* namespace */

int main()
{
    try {
        test_peak_restore_preserves_untouched_pixels();
        test_peak_move_preserves_lit_arc();
        test_arc_dirty_areas_stay_separate();
        test_non_finite_samples_are_clamped_to_zero();
        std::cout << "speedometer tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
