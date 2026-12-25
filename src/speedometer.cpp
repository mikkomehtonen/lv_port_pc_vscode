#include "speedometer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "platform.h"
#include "scene.h"

#ifdef ESP_PLATFORM
#include "instrument_background.h"
#endif

namespace winter {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr float kTickSeconds = 1.0f / 30.0f;
constexpr float kGaugeStart = 150.0f;
constexpr float kGaugeSweep = 240.0f;
constexpr float kNeedleLength = 116.0f;
constexpr float kHubRadius = 20.0f;

struct Point {
    float x;
    float y;
};

float clamp_float(float value, float minimum, float maximum)
{
    return std::max(minimum, std::min(maximum, value));
}

float smooth_step(float value)
{
    value = clamp_float(value, 0.0f, 1.0f);
    return value * value * (3.0f - 2.0f * value);
}

Point polar(float angle, float radius)
{
    const double radians = angle * kPi / 180.0;
    return Point{static_cast<float>(std::cos(radians) * radius),
                 static_cast<float>(std::sin(radians) * radius)};
}

lv_area_t clipped_area(float min_x, float min_y, float max_x, float max_y)
{
    lv_area_t area;
    area.x1 = std::max(0, static_cast<int32_t>(std::floor(min_x)));
    area.y1 = std::max(0, static_cast<int32_t>(std::floor(min_y)));
    area.x2 = std::min(359, static_cast<int32_t>(std::ceil(max_x)));
    area.y2 = std::min(359, static_cast<int32_t>(std::ceil(max_y)));
    return area;
}

bool areas_overlap(const lv_area_t & a, const lv_area_t & b)
{
    return a.x1 <= b.x2 + 2 && b.x1 <= a.x2 + 2 &&
           a.y1 <= b.y2 + 2 && b.y1 <= a.y2 + 2;
}

lv_area_t join_areas(const lv_area_t & a, const lv_area_t & b)
{
    return lv_area_t{std::min(a.x1, b.x1), std::min(a.y1, b.y1),
                     std::max(a.x2, b.x2), std::max(a.y2, b.y2)};
}

bool in_numeric_well(int32_t x, int32_t y)
{
    return (x >= 108 && x <= 252 && y >= 214 && y <= 246) ||
           (x >= 124 && x <= 236 && y >= 272 && y <= 297);
}

void fill_polygon(uint16_t * pixels, const Point * points, std::size_t count,
                  Color color, uint8_t alpha, bool preserve_numeric = false)
{
    if(count < 3 || alpha == 0) return;
    float min_x = points[0].x;
    float max_x = points[0].x;
    float min_y = points[0].y;
    float max_y = points[0].y;
    for(std::size_t i = 1; i < count; ++i) {
        min_x = std::min(min_x, points[i].x);
        max_x = std::max(max_x, points[i].x);
        min_y = std::min(min_y, points[i].y);
        max_y = std::max(max_y, points[i].y);
    }
    const lv_area_t area = clipped_area(min_x - 1.0f, min_y - 1.0f, max_x + 1.0f, max_y + 1.0f);
    if(area.x1 > area.x2 || area.y1 > area.y2) return;
    for(int32_t y = area.y1; y <= area.y2; ++y) {
        for(int32_t x = area.x1; x <= area.x2; ++x) {
            if(preserve_numeric && in_numeric_well(x, y)) continue;
            int inside = 0;
            for(int sy = 0; sy < 2; ++sy) {
                for(int sx = 0; sx < 2; ++sx) {
                    const float px = x + 0.25f + sx * 0.5f;
                    const float py = y + 0.25f + sy * 0.5f;
                    bool hit = false;
                    for(std::size_t i = 0, j = count - 1; i < count; j = i++) {
                        const Point & a = points[i];
                        const Point & b = points[j];
                        if(((a.y > py) != (b.y > py)) &&
                           (px < (b.x - a.x) * (py - a.y) / (b.y - a.y) + a.x)) {
                            hit = !hit;
                        }
                    }
                    if(hit) ++inside;
                }
            }
            if(inside != 0) {
                blend_pixel(&pixels[y * 360 + x], color,
                            static_cast<uint8_t>(static_cast<uint16_t>(alpha) * inside / 4));
            }
        }
    }
}

bool segment_contains(int32_t index, int32_t x, int32_t y, bool core_only = false)
{
    const float dx = x + 0.5f - 180.0f;
    const float dy = y + 0.5f - 180.0f;
    const float radius = std::sqrt(dx * dx + dy * dy);
    if(core_only ? (radius < 159.0f || radius > 170.0f) : (radius < 155.0f || radius > 175.0f))
        return false;
    float angle = std::atan2(dy, dx) * 180.0f / static_cast<float>(kPi);
    if(angle < 0.0f) angle += 360.0f;
    if(angle < kGaugeStart) angle += 360.0f;
    const float relative = angle - kGaugeStart;
    const float center = (index + 0.5f) * (kGaugeSweep / 60.0f);
    const float half_width = core_only ? 1.45f : 1.75f;
    return std::fabs(relative - center) <= half_width;
}

} /* namespace */

SpeedometerMode::SpeedometerMode(MetricsProvider & provider) : provider_(provider) {}

SpeedometerMode::~SpeedometerMode()
{
    destroy();
}

void SpeedometerMode::destroy()
{
    if(timer_ != nullptr) {
        lv_timer_delete(timer_);
        timer_ = nullptr;
    }
    if(image_ != nullptr) {
        lv_obj_delete(image_);
        image_ = nullptr;
    }
    platform_free(background_);
    platform_free(frame_);
    background_ = nullptr;
    frame_ = nullptr;
    created_ = false;
}

bool SpeedometerMode::create(lv_obj_t * parent)
{
    if(created_) return true;
    parent_ = parent;
    if(!initialize_scene()) {
        destroy();
        return false;
    }

    image_ = lv_image_create(parent_);
    if(image_ == nullptr) {
        destroy();
        return false;
    }
    lv_obj_set_pos(image_, 0, 0);
    lv_obj_set_size(image_, kWidth, kHeight);
    lv_obj_set_clickable(image_, false);

    image_descriptor_.header.magic = LV_IMAGE_HEADER_MAGIC;
    image_descriptor_.header.cf = LV_COLOR_FORMAT_RGB565;
    image_descriptor_.header.flags = 0;
    image_descriptor_.header.w = kWidth;
    image_descriptor_.header.h = kHeight;
    image_descriptor_.header.stride = kWidth * kBytesPerPixel;
    image_descriptor_.data_size = kFrameBytes;
    image_descriptor_.data = reinterpret_cast<const uint8_t *>(frame_);
    image_descriptor_.reserved = nullptr;
    image_descriptor_.reserved_2 = nullptr;
    lv_image_set_src(image_, &image_descriptor_);

    timer_ = lv_timer_create(timer_callback, 1000 / 30, this);
    if(timer_ == nullptr) {
        destroy();
        return false;
    }
    created_ = true;

    needle_value_ = 0.0f;
    needle_velocity_ = 0.0f;
    prefill_value_ = 0.0f;
    illumination_ = 0.0f;
    tick_count_ = 0;
    startup_tick_ = 0;
    startup_active_ = true;
    target_ = MetricsSample{};
    peak_value_ = 0.0f;
    peak_hold_ticks_ = 0;
    drawn_peak_value_ = -1.0f;
    drawn_peak_alpha_ = 0;
    drawn_needle_value_ = -1.0f;
    drawn_decode_tenths_ = -1;
    drawn_prefill_value_ = -1;
    dirty_count_ = 0;
    std::memset(previous_segment_intensity_, 0, sizeof(previous_segment_intensity_));
    initialize_sine();
    render_arc();
    render_numbers();
    render_needle();
    render_peak();
    submit_dirty();
    const lv_area_t full_area{0, 0, kWidth - 1, kHeight - 1};
    lv_obj_invalidate_area(image_, &full_area);
    lv_timer_ready(timer_);
    return true;
}

bool SpeedometerMode::initialize_scene()
{
    background_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    frame_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    if(background_ == nullptr || frame_ == nullptr) return false;
#ifdef ESP_PLATFORM
    static_assert(kFrameBytes == static_cast<int32_t>(kInstrumentBackgroundBytes),
                  "Instrument framebuffer and background asset sizes must match");
    std::memcpy(background_, kInstrumentBackground, kInstrumentBackgroundBytes);
#else
    render_instrument_scene(background_);
#endif
    std::memcpy(frame_, background_, kFrameBytes);
    return true;
}

void SpeedometerMode::initialize_sine()
{
    for(int32_t i = 0; i < 1024; ++i) {
        sine_[i] = static_cast<int16_t>(std::sin(i * 2.0 * kPi / 1024.0) * 32767.0);
    }
}

void SpeedometerMode::gauge_direction(float angle, float & x, float & y) const
{
    float normalized = std::fmod(angle, 360.0f);
    if(normalized < 0.0f) normalized += 360.0f;
    const float position = normalized * (1024.0f / 360.0f);
    const int32_t index = static_cast<int32_t>(position) & 1023;
    const int32_t next = (index + 1) & 1023;
    const float fraction = position - static_cast<int32_t>(position);
    const float sine = (sine_[index] + (sine_[next] - sine_[index]) * fraction) / 32767.0f;
    const int32_t cosine_index = (index + 256) & 1023;
    const int32_t cosine_next = (cosine_index + 1) & 1023;
    const float cosine = (sine_[cosine_index] +
                          (sine_[cosine_next] - sine_[cosine_index]) * fraction) / 32767.0f;
    x = cosine;
    y = sine;
}

void SpeedometerMode::update_startup()
{
    const float tick = static_cast<float>(startup_tick_);
    float phase = 0.0f;
    if(tick < 8.0f) phase = 0.0f;
    else if(tick < 30.0f) phase = smooth_step((tick - 8.0f) / 22.0f);
    else if(tick < 39.0f) phase = 1.0f;
    else phase = 1.0f - smooth_step((tick - 39.0f) / 32.0f);
    target_.decode_tok_s = kDecodeMaximum * phase;
    target_.prefill_tok_s = kPrefillMaximum * phase;
    ++startup_tick_;
    if(startup_tick_ >= kStartupTicks) {
        startup_active_ = false;
        target_ = MetricsSample{};
        peak_value_ = 0.0f;
        peak_hold_ticks_ = 0;
    }
}

void SpeedometerMode::update_needle(float target)
{
    target = clamp_float(target, 0.0f, kDecodeMaximum);
    /* A slightly under-damped spring gives the needle a mechanical settle
     * without the visible oscillation of an undamped animation. */
    const float acceleration = (target - needle_value_) * 88.0f - needle_velocity_ * 15.0f;
    needle_velocity_ += acceleration * kTickSeconds;
    needle_value_ += needle_velocity_ * kTickSeconds;
    if(needle_value_ < 0.0f) {
        needle_value_ = 0.0f;
        needle_velocity_ = std::max(0.0f, needle_velocity_);
    }
    else if(needle_value_ > kDecodeMaximum) {
        needle_value_ = kDecodeMaximum;
        needle_velocity_ = std::min(0.0f, needle_velocity_);
    }
}

void SpeedometerMode::update_prefill(float target)
{
    target = clamp_float(target, 0.0f, kPrefillMaximum);
    const float response = target > prefill_value_ ? 0.32f : 0.20f;
    prefill_value_ += (target - prefill_value_) * response;
    if(std::fabs(target - prefill_value_) < 0.5f) prefill_value_ = target;
    const float desired_illumination = target > 0.0f ? 1.0f : 0.0f;
    illumination_ += (desired_illumination - illumination_) * 0.08f;
}

void SpeedometerMode::update_peak(float value)
{
    if(value > peak_value_ + 0.01f) {
        peak_value_ = value;
        peak_hold_ticks_ = kPeakHoldTicks;
    }
    else if(peak_hold_ticks_ > 0) {
        --peak_hold_ticks_;
    }
}

uint8_t SpeedometerMode::segment_intensity(int32_t index) const
{
    const float position = prefill_value_ * 60.0f / kPrefillMaximum;
    float fraction = position - index;
    fraction = clamp_float(fraction, 0.0f, 1.0f);
    const float brightness = 0.72f + 0.28f * illumination_;
    return static_cast<uint8_t>(clamp_float(fraction * brightness * 255.0f, 0.0f, 255.0f));
}

lv_area_t SpeedometerMode::segment_area(int32_t index) const
{
    const float center = kGaugeStart + (index + 0.5f) * (kGaugeSweep / 60.0f);
    float min_x = 360.0f;
    float max_x = 0.0f;
    float min_y = 360.0f;
    float max_y = 0.0f;
    for(float radius : {155.0f, 175.0f}) {
        for(float offset : {-2.0f, 2.0f}) {
            const Point point = polar(center + offset, radius);
            const float x = 180.0f + point.x;
            const float y = 180.0f + point.y;
            min_x = std::min(min_x, x);
            max_x = std::max(max_x, x);
            min_y = std::min(min_y, y);
            max_y = std::max(max_y, y);
        }
    }
    return clipped_area(min_x - 1.0f, min_y - 1.0f, max_x + 1.0f, max_y + 1.0f);
}

lv_area_t SpeedometerMode::needle_area(float value) const
{
    const float angle = kGaugeStart + clamp_float(value, 0.0f, kDecodeMaximum) *
                                      kGaugeSweep / kDecodeMaximum;
    float dx = 0.0f;
    float dy = 0.0f;
    gauge_direction(angle, dx, dy);
    const float tail_x = 180.0f - dx * 15.0f;
    const float tail_y = 180.0f - dy * 15.0f;
    const float tip_x = 180.0f + dx * (kNeedleLength + 4.0f);
    const float tip_y = 180.0f + dy * (kNeedleLength + 4.0f);
    return clipped_area(std::min(tail_x, tip_x) - 7.0f, std::min(tail_y, tip_y) - 7.0f,
                        std::max(tail_x, tip_x) + 7.0f, std::max(tail_y, tip_y) + 7.0f);
}

lv_area_t SpeedometerMode::peak_area(float value) const
{
    const float angle = kGaugeStart + clamp_float(value, 0.0f, kDecodeMaximum) *
                                      kGaugeSweep / kDecodeMaximum;
    float dx = 0.0f;
    float dy = 0.0f;
    gauge_direction(angle, dx, dy);
    const float x = 180.0f + dx * 148.0f;
    const float y = 180.0f + dy * 148.0f;
    return clipped_area(x - 8.0f, y - 8.0f, x + 8.0f, y + 8.0f);
}

void SpeedometerMode::restore_area(const lv_area_t & area)
{
    if(frame_ == nullptr || background_ == nullptr) return;
    const int32_t x1 = std::max<int32_t>(0, area.x1);
    const int32_t y1 = std::max<int32_t>(0, area.y1);
    const int32_t x2 = std::min<int32_t>(359, area.x2);
    const int32_t y2 = std::min<int32_t>(359, area.y2);
    if(x1 > x2 || y1 > y2) return;
    for(int32_t y = y1; y <= y2; ++y) {
        std::memcpy(frame_ + y * 360 + x1, background_ + y * 360 + x1,
                    static_cast<std::size_t>(x2 - x1 + 1) * sizeof(uint16_t));
    }
}

void SpeedometerMode::restore_segment(int32_t index)
{
    const lv_area_t area = segment_area(index);
    for(int32_t y = area.y1; y <= area.y2; ++y) {
        for(int32_t x = area.x1; x <= area.x2; ++x) {
            if(segment_contains(index, x, y)) frame_[y * 360 + x] = background_[y * 360 + x];
        }
    }
}

void SpeedometerMode::add_dirty(const lv_area_t & area)
{
    if(area.x1 > area.x2 || area.y1 > area.y2 || image_ == nullptr) return;
    for(uint8_t i = 0; i < dirty_count_; ++i) {
        if(areas_overlap(dirty_[i], area)) {
            dirty_[i] = join_areas(dirty_[i], area);
            return;
        }
    }
    if(dirty_count_ < kMaxDirtyRects) dirty_[dirty_count_++] = area;
}

void SpeedometerMode::submit_dirty()
{
    if(image_ == nullptr) return;
    for(uint8_t i = 0; i < dirty_count_; ++i) lv_obj_invalidate_area(image_, &dirty_[i]);
    dirty_count_ = 0;
}

void SpeedometerMode::render_arc()
{
    for(int32_t i = 0; i < kSegmentCount; ++i) {
        const uint8_t intensity = segment_intensity(i);
        if(intensity == previous_segment_intensity_[i]) continue;
        const lv_area_t area = segment_area(i);
        restore_segment(i);
        if(intensity != 0) {
            for(int32_t y = area.y1; y <= area.y2; ++y) {
                for(int32_t x = area.x1; x <= area.x2; ++x) {
                    if(!segment_contains(i, x, y, true)) continue;
                    const float dx = x + 0.5f - 180.0f;
                    const float dy = y + 0.5f - 180.0f;
                    const float radius = std::sqrt(dx * dx + dy * dy);
                    const float edge = std::min(radius - 159.0f, 170.0f - radius);
                    const uint8_t alpha = static_cast<uint8_t>(intensity *
                        clamp_float(edge + 0.7f, 0.0f, 1.0f));
                    blend_pixel(&frame_[y * 360 + x], Color{70, 238, 222}, alpha);
                }
            }
            /* A restrained outer glow is part of the illuminated segment, not
             * a runtime full-screen blur. */
            for(int32_t y = area.y1; y <= area.y2; ++y) {
                for(int32_t x = area.x1; x <= area.x2; ++x) {
                    if(segment_contains(i, x, y, true) || !segment_contains(i, x, y)) continue;
                    blend_pixel(&frame_[y * 360 + x], Color{20, 125, 137},
                                static_cast<uint8_t>(intensity * 0.20f));
                }
            }
        }
        previous_segment_intensity_[i] = intensity;
        add_dirty(area);
    }
}

void SpeedometerMode::draw_needle(float value)
{
    const float angle = kGaugeStart + clamp_float(value, 0.0f, kDecodeMaximum) *
                                      kGaugeSweep / kDecodeMaximum;
    float dx = 0.0f;
    float dy = 0.0f;
    gauge_direction(angle, dx, dy);
    const float px = -dy;
    const float py = dx;
    const Point center{180.0f, 180.0f};
    const Point tail{center.x - dx * 14.0f, center.y - dy * 14.0f};
    const Point left{center.x - dx * 5.0f + px * 4.2f, center.y - dy * 5.0f + py * 4.2f};
    const Point tip{center.x + dx * kNeedleLength, center.y + dy * kNeedleLength};
    const Point right{center.x - dx * 5.0f - px * 4.2f, center.y - dy * 5.0f - py * 4.2f};
    const Point shadow[] = {
        {tail.x + 2.0f, tail.y + 3.0f}, {left.x + 2.0f, left.y + 3.0f},
        {tip.x + 2.0f, tip.y + 3.0f}, {right.x + 2.0f, right.y + 3.0f}};
    const Point body[] = {tail, left, tip, right};
    const Point highlight[] = {
        {center.x + dx * 5.0f + px * 1.1f, center.y + dy * 5.0f + py * 1.1f},
        {center.x + dx * (kNeedleLength - 7.0f) + px * 0.45f,
         center.y + dy * (kNeedleLength - 7.0f) + py * 0.45f},
        {center.x + dx * (kNeedleLength - 7.0f) - px * 0.45f,
         center.y + dy * (kNeedleLength - 7.0f) - py * 0.45f},
        {center.x + dx * 5.0f - px * 1.1f, center.y + dy * 5.0f - py * 1.1f}};
    fill_polygon(frame_, shadow, 4, Color{0, 0, 0}, 190, true);
    fill_polygon(frame_, body, 4, Color{238, 82, 15}, 255, true);
    fill_polygon(frame_, highlight, 4, Color{255, 184, 60}, 255, true);
}

void SpeedometerMode::restore_needle(float value)
{
    const float angle = kGaugeStart + clamp_float(value, 0.0f, kDecodeMaximum) *
                                      kGaugeSweep / kDecodeMaximum;
    float dx = 0.0f;
    float dy = 0.0f;
    gauge_direction(angle, dx, dy);
    const float tail_x = 180.0f - dx * 15.0f;
    const float tail_y = 180.0f - dy * 15.0f;
    const float tip_x = 180.0f + dx * (kNeedleLength + 2.0f);
    const float tip_y = 180.0f + dy * (kNeedleLength + 2.0f);
    const float vx = tip_x - tail_x;
    const float vy = tip_y - tail_y;
    const float length_squared = vx * vx + vy * vy;
    const lv_area_t area = needle_area(value);
    for(int32_t y = area.y1; y <= area.y2; ++y) {
        for(int32_t x = area.x1; x <= area.x2; ++x) {
            if(in_numeric_well(x, y)) continue;
            const float px = x + 0.5f;
            const float py = y + 0.5f;
            float t = length_squared > 0.0f ? ((px - tail_x) * vx + (py - tail_y) * vy) /
                                               length_squared : 0.0f;
            t = clamp_float(t, 0.0f, 1.0f);
            const float nearest_x = tail_x + t * vx;
            const float nearest_y = tail_y + t * vy;
            const float shadow_x = nearest_x + 2.0f;
            const float shadow_y = nearest_y + 3.0f;
            const float main_distance = (px - nearest_x) * (px - nearest_x) +
                                        (py - nearest_y) * (py - nearest_y);
            const float shadow_distance = (px - shadow_x) * (px - shadow_x) +
                                          (py - shadow_y) * (py - shadow_y);
            if(std::min(main_distance, shadow_distance) <= 8.0f * 8.0f)
                frame_[y * 360 + x] = background_[y * 360 + x];
        }
    }
}

void SpeedometerMode::render_needle()
{
    if(drawn_needle_value_ >= 0.0f &&
       std::fabs(drawn_needle_value_ - needle_value_) < 0.005f) return;
    if(drawn_needle_value_ >= 0.0f) {
        restore_needle(drawn_needle_value_);
        add_dirty(drawn_needle_area_);
    }
    draw_needle(needle_value_);
    drawn_needle_area_ = needle_area(needle_value_);
    add_dirty(drawn_needle_area_);
    instrument_restore_hub(frame_, background_);
    add_dirty(clipped_area(180.0f - kHubRadius - 1.0f, 180.0f - kHubRadius - 1.0f,
                           180.0f + kHubRadius + 1.0f, 180.0f + kHubRadius + 1.0f));
    drawn_needle_value_ = needle_value_;
}

void SpeedometerMode::draw_peak(float value, uint8_t alpha)
{
    if(alpha == 0) return;
    const float angle = kGaugeStart + clamp_float(value, 0.0f, kDecodeMaximum) *
                                      kGaugeSweep / kDecodeMaximum;
    float dx = 0.0f;
    float dy = 0.0f;
    gauge_direction(angle, dx, dy);
    const float px = -dy;
    const float py = dx;
    const float cx = 180.0f + dx * 148.0f;
    const float cy = 180.0f + dy * 148.0f;
    const Point marker[] = {
        {cx + dx * 5.0f, cy + dy * 5.0f},
        {cx + px * 3.2f, cy + py * 3.2f},
        {cx - dx * 4.0f, cy - dy * 4.0f},
        {cx - px * 3.2f, cy - py * 3.2f}};
    fill_polygon(frame_, marker, 4, Color{255, 157, 60}, alpha);
}

void SpeedometerMode::render_peak()
{
    uint8_t alpha = 0;
    if(peak_hold_ticks_ > 0 && peak_value_ > 0.0f)
        alpha = static_cast<uint8_t>(peak_hold_ticks_ > 30 ? 180 : peak_hold_ticks_ * 6);
    if(drawn_peak_alpha_ == alpha &&
       (alpha == 0 || std::fabs(drawn_peak_value_ - peak_value_) < 0.005f)) return;
    if(drawn_peak_alpha_ != 0) {
        restore_area(drawn_peak_area_);
        add_dirty(drawn_peak_area_);
    }
    if(alpha != 0) {
        draw_peak(peak_value_, alpha);
        drawn_peak_area_ = peak_area(peak_value_);
        add_dirty(drawn_peak_area_);
    }
    drawn_peak_value_ = peak_value_;
    drawn_peak_alpha_ = alpha;
}

void SpeedometerMode::render_numbers()
{
    const int32_t decode_tenths = static_cast<int32_t>(needle_value_ * 10.0f + 0.5f);
    const int32_t prefill_integer = static_cast<int32_t>(prefill_value_ + 0.5f);
    if(decode_tenths == drawn_decode_tenths_ && prefill_integer == drawn_prefill_value_) return;

    const lv_area_t decode_area{108, 214, 252, 246};
    const lv_area_t prefill_area{124, 272, 236, 297};
    add_dirty(decode_area);
    add_dirty(prefill_area);
    draw_instrument_decode_value(frame_, background_, static_cast<uint16_t>(
        std::min(decode_tenths, static_cast<int32_t>(kDecodeMaximum * 10.0f))));
    draw_instrument_prefill_value(frame_, background_, static_cast<uint16_t>(
        std::min(prefill_integer, static_cast<int32_t>(kPrefillMaximum))));
    drawn_decode_tenths_ = decode_tenths;
    drawn_prefill_value_ = prefill_integer;
}

void SpeedometerMode::render_dynamic()
{
    render_arc();
    render_peak();
    render_needle();
}

void SpeedometerMode::tick()
{
    if(!created_) return;
    const MetricsSample sample = provider_.update(kTickSeconds);
    if(startup_active_) update_startup();
    else target_ = sample;
    update_needle(target_.decode_tok_s);
    update_prefill(target_.prefill_tok_s);
    if(!startup_active_) update_peak(target_.decode_tok_s);
    ++tick_count_;
    render_dynamic();
    if(tick_count_ % kNumericIntervalTicks == 0) render_numbers();
    submit_dirty();
}

void SpeedometerMode::press()
{
    /* Reserved for a future short-press action. */
}

void SpeedometerMode::timer_callback(lv_timer_t * timer)
{
    auto * self = static_cast<SpeedometerMode *>(lv_timer_get_user_data(timer));
    if(self != nullptr) self->tick();
}

} /* namespace winter */
