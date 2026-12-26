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
constexpr uint32_t kMaxTimerElapsedMs = 250;
constexpr float kGaugeStart = 150.0f;
constexpr float kGaugeSweep = 240.0f;
constexpr float kNeedleLength = 116.0f;
constexpr float kHubRadius = 20.0f;
constexpr lv_area_t kDecodeArea{108, 214, 252, 246};
constexpr lv_area_t kPrefillArea{124, 272, 236, 297};
constexpr int32_t kNeedleBandPixels = 360 / kNeedleBandCount;

struct Point {
    float x;
    float y;
};

struct PolygonMask {
    uint8_t * pixels;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};

void reset_needle_bands(NeedleBandMask & bands)
{
    for(int32_t i = 0; i < kNeedleBandCount; ++i) {
        bands.x_band_y_min[i] = 360;
        bands.x_band_y_max[i] = -1;
        bands.y_band_x_min[i] = 360;
        bands.y_band_x_max[i] = -1;
    }
}

float clamp_float(float value, float minimum, float maximum)
{
    if(!std::isfinite(value)) return minimum;
    return std::max(minimum, std::min(maximum, value));
}

float finite_or_zero(float value)
{
    return std::isfinite(value) ? value : 0.0f;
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
    area.x1 = std::max<int32_t>(0, static_cast<int32_t>(std::floor(min_x)));
    area.y1 = std::max<int32_t>(0, static_cast<int32_t>(std::floor(min_y)));
    area.x2 = std::min<int32_t>(359, static_cast<int32_t>(std::ceil(max_x)));
    area.y2 = std::min<int32_t>(359, static_cast<int32_t>(std::ceil(max_y)));
    return area;
}

lv_area_t calculate_segment_area(int32_t index)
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

bool areas_overlap(const lv_area_t & a, const lv_area_t & b)
{
    return a.x1 <= b.x2 + 2 && b.x1 <= a.x2 + 2 &&
           a.y1 <= b.y2 + 2 && b.y1 <= a.y2 + 2;
}

bool area_contains(const lv_area_t & outer, const lv_area_t & inner)
{
    return outer.x1 <= inner.x1 && outer.y1 <= inner.y1 &&
           outer.x2 >= inner.x2 && outer.y2 >= inner.y2;
}

template<std::size_t Count>
void fill_polygon(uint16_t * pixels, const Point (&points)[Count],
                  Color color, uint8_t alpha, PolygonMask * mask = nullptr,
                  NeedleBandMask * bands = nullptr, const lv_area_t * clip = nullptr)
{
    static_assert(Count >= 3, "a polygon needs at least three points");
    if(alpha == 0) return;
    float min_x = points[0].x;
    float max_x = points[0].x;
    float min_y = points[0].y;
    float max_y = points[0].y;
    for(std::size_t i = 1; i < Count; ++i) {
        min_x = std::min(min_x, points[i].x);
        max_x = std::max(max_x, points[i].x);
        min_y = std::min(min_y, points[i].y);
        max_y = std::max(max_y, points[i].y);
    }
    lv_area_t area = clipped_area(min_x - 1.0f, min_y - 1.0f, max_x + 1.0f, max_y + 1.0f);
    if(clip != nullptr) {
        area.x1 = std::max(area.x1, clip->x1);
        area.y1 = std::max(area.y1, clip->y1);
        area.x2 = std::min(area.x2, clip->x2);
        area.y2 = std::min(area.y2, clip->y2);
    }
    if(area.x1 > area.x2 || area.y1 > area.y2) return;

    /* Evaluate each polygon edge once per sub-row instead of once for every
     * subsample. The crossing parity is identical to the original point-in-
     * polygon test, including its 2x2 antialiasing coverage. */
    for(int32_t y = area.y1; y <= area.y2; ++y) {
        float intersections[2][Count];
        std::size_t intersection_counts[2]{};
        for(int sy = 0; sy < 2; ++sy) {
            const float py = y + 0.25f + sy * 0.5f;
            for(std::size_t i = 0, j = Count - 1; i < Count; j = i++) {
                const Point & a = points[i];
                const Point & b = points[j];
                if((a.y > py) != (b.y > py)) {
                    intersections[sy][intersection_counts[sy]++] =
                        (b.x - a.x) * (py - a.y) / (b.y - a.y) + a.x;
                }
            }
            for(std::size_t i = 1; i < intersection_counts[sy]; ++i) {
                const float value = intersections[sy][i];
                std::size_t j = i;
                while(j > 0 && intersections[sy][j - 1] > value) {
                    intersections[sy][j] = intersections[sy][j - 1];
                    --j;
                }
                intersections[sy][j] = value;
            }
        }

        for(int32_t x = area.x1; x <= area.x2; ++x) {
            int inside = 0;
            for(int sy = 0; sy < 2; ++sy) {
                for(int sx = 0; sx < 2; ++sx) {
                    const float px = x + 0.25f + sx * 0.5f;
                    bool hit = false;
                    for(std::size_t i = 0; i < intersection_counts[sy]; ++i) {
                        if(px < intersections[sy][i]) hit = !hit;
                    }
                    if(hit) ++inside;
                }
            }
            if(inside != 0) {
                if(bands != nullptr) {
                    const int32_t x_band = x * kNeedleBandCount / 360;
                    bands->x_band_y_min[x_band] = std::min(bands->x_band_y_min[x_band],
                                                           static_cast<int16_t>(y));
                    bands->x_band_y_max[x_band] = std::max(bands->x_band_y_max[x_band],
                                                           static_cast<int16_t>(y));
                    const int32_t y_band = y * kNeedleBandCount / 360;
                    bands->y_band_x_min[y_band] = std::min(bands->y_band_x_min[y_band],
                                                           static_cast<int16_t>(x));
                    bands->y_band_x_max[y_band] = std::max(bands->y_band_x_max[y_band],
                                                           static_cast<int16_t>(x));
                }
                blend_pixel(&pixels[y * 360 + x], color,
                            static_cast<uint8_t>(static_cast<uint16_t>(alpha) * inside / 4));
                if(mask != nullptr && x >= mask->x && x < mask->x + mask->width &&
                   y >= mask->y && y < mask->y + mask->height) {
                    mask->pixels[(y - mask->y) * mask->width + x - mask->x] = 1;
                }
            }
        }
    }
}

} /* namespace */

SpeedometerMode::SpeedometerMode(MetricsProvider & provider) : provider_(&provider) {}

SpeedometerMode::~SpeedometerMode()
{
    destroy();
}

void SpeedometerMode::set_metrics_provider(MetricsProvider & provider)
{
    if(!created_ && provider_ != nullptr) provider_ = &provider;
}

void SpeedometerMode::destroy()
{
    if(provider_ != nullptr) provider_->set_active(false);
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
    suspended_ = false;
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
    decode_reading_value_ = 0.0f;
    decode_reading_velocity_ = 0.0f;
    prefill_value_ = 0.0f;
    illumination_ = 0.0f;
    thinking_illumination_ = 0.0f;
    thinking_phase_ = 0.0f;
    tick_count_ = 0;
    startup_tick_ = 0;
    startup_active_ = true;
    numeric_update_pending_ = false;
    timer_remainder_ = 0.0f;
    target_ = MetricsSample{};
    /* Keep peak_value_ across view recreation; only a new mode object (the
     * device or simulator restart) starts with no recorded peak. */
    peak_hold_ticks_ = 0;
    drawn_peak_value_ = -1.0f;
    drawn_peak_alpha_ = 0;
    std::memset(drawn_peak_mask_, 0, sizeof(drawn_peak_mask_));
    drawn_needle_value_ = -1.0f;
    reset_needle_bands(drawn_needle_bands_);
    drawn_decode_tenths_ = -1;
    drawn_prefill_value_ = -1;
    drawn_thinking_intensity_ = 0;
    dirty_count_ = 0;
    std::memset(previous_segment_intensity_, 0, sizeof(previous_segment_intensity_));
    initialize_sine();
    render_arc();
    render_numbers();
    render_needle();
    render_peak();
    render_thinking_light(true);
    submit_dirty();
    const lv_area_t full_area{0, 0, kWidth - 1, kHeight - 1};
    lv_obj_invalidate_area(image_, &full_area);
    last_timer_tick_ = lv_tick_get();
    if(suspended_) lv_timer_pause(timer_);
    else lv_timer_ready(timer_);
    if(provider_ != nullptr && !suspended_) provider_->set_active(true);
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
    const float pitch = kGaugeSweep / kSegmentCount;
    for(int32_t i = 0; i < kSegmentCount; ++i) {
        const float center = kGaugeStart + (i + 0.5f) * pitch;
        segment_areas_[i] = calculate_segment_area(i);
        for(int32_t type = 0; type < 2; ++type) {
            const float half_width = type == 0 ? 1.45f : 1.75f;
            float * directions = segment_directions_[i][type];
            const Point lower = polar(center - half_width, 1.0f);
            const Point upper = polar(center + half_width, 1.0f);
            directions[0] = lower.x;
            directions[1] = lower.y;
            directions[2] = upper.x;
            directions[3] = upper.y;
        }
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
    target_.thinking = false;
    ++startup_tick_;
    if(startup_tick_ >= kStartupTicks) {
        startup_active_ = false;
        target_ = MetricsSample{};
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

void SpeedometerMode::update_decode_reading(float target)
{
    /* The digital decode digits track the same spring as the needle, but they
     * are not limited to the gauge scale: a reading above the scale maximum
     * must keep counting. Saturating the target at the display capacity also
     * bounds the spring state, so the animation arithmetic cannot overflow
     * for extreme samples. */
    target = clamp_float(target, 0.0f, kDecodeDisplayMaximum);
    const float acceleration = (target - decode_reading_value_) * 88.0f -
                               decode_reading_velocity_ * 15.0f;
    decode_reading_velocity_ += acceleration * kTickSeconds;
    decode_reading_value_ += decode_reading_velocity_ * kTickSeconds;
    if(decode_reading_value_ < 0.0f) {
        decode_reading_value_ = 0.0f;
        decode_reading_velocity_ = std::max(0.0f, decode_reading_velocity_);
    }
}

void SpeedometerMode::update_prefill(float target)
{
    /* Only the lower bound is enforced. The arc segments saturate at full
     * illumination on their own, and the digital digits must still show
     * readings above the gauge maximum. */
    target = target > 0.0f ? target : 0.0f;
    const float response = target > prefill_value_ ? 0.32f : 0.20f;
    prefill_value_ += (target - prefill_value_) * response;
    if(std::fabs(target - prefill_value_) < 0.5f) prefill_value_ = target;
    const float desired_illumination = target > 0.0f ? 1.0f : 0.0f;
    illumination_ += (desired_illumination - illumination_) * 0.08f;
}

void SpeedometerMode::update_thinking(bool active)
{
    float desired = 0.0f;
    if(active) {
        thinking_phase_ += kTickSeconds / kThinkingBreathSeconds;
        if(thinking_phase_ >= 1.0f) thinking_phase_ -= 1.0f;
        const float wave = 0.5f - 0.5f * std::cos(thinking_phase_ * 2.0f *
                                                  static_cast<float>(kPi));
        desired = 0.72f + 0.28f * wave;
    }
    else {
        thinking_phase_ = 0.0f;
    }

    const float response = desired > thinking_illumination_ ? 0.22f : 0.12f;
    thinking_illumination_ += (desired - thinking_illumination_) * response;
    if(std::fabs(desired - thinking_illumination_) < 0.002f)
        thinking_illumination_ = desired;
}

void SpeedometerMode::update_peak(float value)
{
    value = finite_or_zero(value);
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
    /* The animated value is no longer limited to the gauge scale. Keep the
     * graphical mapping saturated: every socket is fully lit once the
     * reading reaches the scale maximum. */
    float position = prefill_value_ * 60.0f / kPrefillMaximum;
    if(!std::isfinite(position)) position = static_cast<float>(kSegmentCount);
    float fraction = position - index;
    fraction = clamp_float(fraction, 0.0f, 1.0f);
    const float brightness = 0.72f + 0.28f * illumination_;
    return static_cast<uint8_t>(clamp_float(fraction * brightness * 255.0f, 0.0f, 255.0f));
}

lv_area_t SpeedometerMode::segment_area(int32_t index) const
{
    return segment_areas_[index];
}

bool SpeedometerMode::segment_contains(int32_t index, int32_t x, int32_t y, bool core_only) const
{
    const float dx = x + 0.5f - 180.0f;
    const float dy = y + 0.5f - 180.0f;
    const float radius = std::sqrt(dx * dx + dy * dy);
    return segment_contains(index, dx, dy, radius, core_only);
}

bool SpeedometerMode::segment_contains(int32_t index, float dx, float dy, float radius,
                                       bool core_only) const
{
    if(core_only ? (radius < 159.0f || radius > 170.0f) : (radius < 155.0f || radius > 175.0f))
        return false;

    const float * directions = segment_directions_[index][core_only ? 0 : 1];
    const float lower_cross = directions[0] * dy - directions[1] * dx;
    const float upper_cross = directions[2] * dy - directions[3] * dx;
    return lower_cross >= 0.0f && upper_cross <= 0.0f;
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

void SpeedometerMode::add_needle_bands(const NeedleBandMask & bands, bool split_x)
{
    /* Fixed bands are disjoint, so LVGL cannot join them into the large box
     * produced by one needle bounding rectangle. Each rectangle is tight to
     * the actual rasterized pixels in its band. */
    for(int32_t band = 0; band < kNeedleBandCount; ++band) {
        if(split_x) {
            if(bands.x_band_y_min[band] > bands.x_band_y_max[band]) continue;
            const int32_t x1 = band * kNeedleBandPixels;
            const lv_area_t area{x1, bands.x_band_y_min[band],
                                 std::min<int32_t>(x1 + kNeedleBandPixels - 1, 359),
                                 bands.x_band_y_max[band]};
            add_dirty(area);
        }
        else {
            if(bands.y_band_x_min[band] > bands.y_band_x_max[band]) continue;
            const int32_t y1 = band * kNeedleBandPixels;
            const lv_area_t area{bands.y_band_x_min[band], y1,
                                 bands.y_band_x_max[band],
                                 std::min<int32_t>(y1 + kNeedleBandPixels - 1, 359)};
            add_dirty(area);
        }
    }
}

void SpeedometerMode::add_dirty(const lv_area_t & area)
{
    if(area.x1 > area.x2 || area.y1 > area.y2 || image_ == nullptr) return;
    for(uint8_t i = 0; i < dirty_count_; ++i) {
        if(area_contains(dirty_[i], area)) return;
    }

    /* Keep adjacent arc boxes separate. Joining their padded overlaps can
     * turn the whole ring into one large invalidation rectangle. */
    uint8_t kept = 0;
    for(uint8_t i = 0; i < dirty_count_; ++i) {
        if(area_contains(area, dirty_[i])) continue;
        if(kept != i) dirty_[kept] = dirty_[i];
        ++kept;
    }
    dirty_count_ = kept;
    if(dirty_count_ < kMaxDirtyRects) dirty_[dirty_count_++] = area;
    else lv_obj_invalidate_area(image_, &area);
}

void SpeedometerMode::submit_dirty()
{
    if(image_ == nullptr) return;
    for(uint8_t i = 0; i < dirty_count_; ++i) lv_obj_invalidate_area(image_, &dirty_[i]);
    dirty_count_ = 0;
}

bool SpeedometerMode::render_arc()
{
    bool changed = false;
    for(int32_t i = 0; i < kSegmentCount; ++i) {
        if(segment_intensity(i) == previous_segment_intensity_[i]) continue;
        render_arc_segment(i);
        changed = true;
    }
    return changed;
}

void SpeedometerMode::render_arc_segment(int32_t index, const lv_area_t * clip)
{
    const uint8_t intensity = segment_intensity(index);
    const lv_area_t area = segment_area(index);
    lv_area_t render_area = area;
    if(clip != nullptr) {
        render_area.x1 = std::max(area.x1, clip->x1);
        render_area.y1 = std::max(area.y1, clip->y1);
        render_area.x2 = std::min(area.x2, clip->x2);
        render_area.y2 = std::min(area.y2, clip->y2);
        if(render_area.x1 > render_area.x2 || render_area.y1 > render_area.y2) return;
    }
    const Color tint = instrument_prefill_segment_color(static_cast<uint8_t>(index));
    const Color rim = instrument_prefill_segment_color(static_cast<uint8_t>(index), true);
    for(int32_t y = render_area.y1; y <= render_area.y2; ++y) {
        for(int32_t x = render_area.x1; x <= render_area.x2; ++x) {
            const float dx = x + 0.5f - 180.0f;
            const float dy = y + 0.5f - 180.0f;
            const float radius = std::sqrt(dx * dx + dy * dy);
            if(!segment_contains(index, dx, dy, radius, false)) continue;
            frame_[y * 360 + x] = background_[y * 360 + x];
            if(intensity == 0) continue;
            if(segment_contains(index, dx, dy, radius, true)) {
                const float edge = std::min(radius - 159.0f, 170.0f - radius);
                const uint8_t alpha = static_cast<uint8_t>(intensity *
                    clamp_float(edge + 0.7f, 0.0f, 1.0f));
                blend_pixel(&frame_[y * 360 + x], tint, alpha);
                if(radius >= 169.0f) blend_pixel(&frame_[y * 360 + x], rim, intensity);
            }
            else {
                /* A restrained outer glow is part of the illuminated segment,
                 * not a runtime full-screen blur. */
                blend_pixel(&frame_[y * 360 + x], tint,
                            static_cast<uint8_t>(intensity * 0.20f));
            }
        }
    }
    if(clip == nullptr) {
        previous_segment_intensity_[index] = intensity;
        add_dirty(area);
    }
    else {
        add_dirty(render_area);
    }
}

void SpeedometerMode::render_arc_segments_in_area(const lv_area_t & area)
{
    for(int32_t i = 0; i < kSegmentCount; ++i) {
        if(areas_overlap(area, segment_area(i))) render_arc_segment(i, &area);
    }
}

void SpeedometerMode::draw_needle(float value, NeedleBandMask * bands,
                                  const lv_area_t * clip)
{
    if(bands != nullptr) reset_needle_bands(*bands);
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
    fill_polygon(frame_, shadow, Color{0, 0, 0}, 190, nullptr, bands, clip);
    fill_polygon(frame_, body, Color{238, 82, 15}, 255, nullptr, bands, clip);
    fill_polygon(frame_, highlight, Color{255, 184, 60}, 255, nullptr, bands, clip);
}

void SpeedometerMode::restore_needle(float value)
{
    /* Restore the whole bounds so antialiased shadow pixels cannot be left
     * behind. Numeric wells are composited again by the caller. */
    restore_area(needle_area(value));
}

void SpeedometerMode::render_needle()
{
    if(drawn_needle_value_ >= 0.0f &&
       std::fabs(drawn_needle_value_ - needle_value_) < 0.005f) return;
    const bool has_needle = drawn_needle_value_ >= 0.0f;
    if(has_needle) {
        restore_needle(drawn_needle_value_);
        /* The old needle may have crossed a numeric well. Restore only the
         * wells whose contents were covered before drawing the new needle. */
        if(areas_overlap(drawn_needle_area_, kDecodeArea))
            draw_decode_value(drawn_decode_tenths_);
        if(areas_overlap(drawn_needle_area_, kPrefillArea))
            draw_prefill_value(drawn_prefill_value_);
    }

    NeedleBandMask new_bands;
    draw_needle(needle_value_, &new_bands);
    const lv_area_t new_area = needle_area(needle_value_);
    const bool split_x = new_area.x2 - new_area.x1 >= new_area.y2 - new_area.y1;
    NeedleBandMask dirty_bands = new_bands;
    if(has_needle) {
        for(int32_t i = 0; i < kNeedleBandCount; ++i) {
            if(split_x) {
                dirty_bands.x_band_y_min[i] = std::min(dirty_bands.x_band_y_min[i],
                                                       drawn_needle_bands_.x_band_y_min[i]);
                dirty_bands.x_band_y_max[i] = std::max(dirty_bands.x_band_y_max[i],
                                                       drawn_needle_bands_.x_band_y_max[i]);
            }
            else {
                dirty_bands.y_band_x_min[i] = std::min(dirty_bands.y_band_x_min[i],
                                                       drawn_needle_bands_.y_band_x_min[i]);
                dirty_bands.y_band_x_max[i] = std::max(dirty_bands.y_band_x_max[i],
                                                       drawn_needle_bands_.y_band_x_max[i]);
            }
        }
    }
    add_needle_bands(dirty_bands, split_x);
    drawn_needle_area_ = new_area;
    drawn_needle_bands_ = new_bands;
    instrument_restore_hub(frame_, background_);
    add_dirty(clipped_area(180.0f - kHubRadius - 1.0f, 180.0f - kHubRadius - 1.0f,
                           180.0f + kHubRadius + 1.0f, 180.0f + kHubRadius + 1.0f));
    drawn_needle_value_ = needle_value_;
}

void SpeedometerMode::draw_peak(float value, uint8_t alpha, const lv_area_t & area)
{
    std::memset(drawn_peak_mask_, 0, sizeof(drawn_peak_mask_));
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
    const int32_t width = area.x2 - area.x1 + 1;
    const int32_t height = area.y2 - area.y1 + 1;
    if(width <= 0 || height <= 0 || width > kPeakMaskSize || height > kPeakMaskSize) return;
    PolygonMask mask{drawn_peak_mask_, area.x1, area.y1, width, height};
    fill_polygon(frame_, marker, Color{255, 157, 60}, alpha, &mask);
}

void SpeedometerMode::restore_peak()
{
    if(drawn_peak_alpha_ == 0 || frame_ == nullptr || background_ == nullptr) return;
    const lv_area_t area = drawn_peak_area_;
    const int32_t width = area.x2 - area.x1 + 1;
    const int32_t height = area.y2 - area.y1 + 1;
    if(width <= 0 || height <= 0 || width > kPeakMaskSize || height > kPeakMaskSize) return;
    for(int32_t y = area.y1; y <= area.y2; ++y) {
        for(int32_t x = area.x1; x <= area.x2; ++x) {
            if(drawn_peak_mask_[(y - area.y1) * width + x - area.x1] != 0)
                frame_[y * 360 + x] = background_[y * 360 + x];
        }
    }
    add_dirty(area);
    /* The marker's antialiased pixels can share a socket's glow bounds. Put
     * those sockets back after restoring the marker, before drawing its new
     * position. */
    render_arc_segments_in_area(area);
    drawn_peak_alpha_ = 0;
    drawn_peak_value_ = -1.0f;
    std::memset(drawn_peak_mask_, 0, sizeof(drawn_peak_mask_));
}

void SpeedometerMode::render_peak(bool force)
{
    uint8_t alpha = 0;
    if(peak_value_ > 0.0f) {
        if(peak_hold_ticks_ > kPeakFadeTicks) {
            alpha = kPeakHighlightAlpha;
        }
        else {
            /* Fade the highlight to a visible resting level instead of
             * removing the marker when the hold timer expires. */
            const int32_t hold = std::max<int32_t>(0, peak_hold_ticks_);
            alpha = static_cast<uint8_t>(kPeakAlpha +
                (kPeakHighlightAlpha - kPeakAlpha) * hold / kPeakFadeTicks);
        }
    }
    if(!force && drawn_peak_alpha_ == alpha &&
       (alpha == 0 || std::fabs(drawn_peak_value_ - peak_value_) < 0.005f)) return;
    if(drawn_peak_alpha_ != 0) restore_peak();
    if(alpha != 0) {
        drawn_peak_area_ = peak_area(peak_value_);
        draw_peak(peak_value_, alpha, drawn_peak_area_);
        add_dirty(drawn_peak_area_);
    }
    drawn_peak_value_ = peak_value_;
    drawn_peak_alpha_ = alpha;
}

void SpeedometerMode::draw_decode_value(int32_t decode_tenths)
{
    draw_instrument_decode_value(frame_, background_, static_cast<uint32_t>(
        std::clamp<int32_t>(decode_tenths, 0, kDecodeDisplayMaximumTenths)));
    drawn_decode_tenths_ = decode_tenths;
}

void SpeedometerMode::draw_prefill_value(int32_t prefill_integer)
{
    draw_instrument_prefill_value(frame_, background_, static_cast<uint32_t>(
        std::clamp<int32_t>(prefill_integer, 0, kPrefillDisplayMaximum)));
    drawn_prefill_value_ = prefill_integer;
}

void SpeedometerMode::render_numbers()
{
    /* The digits show the measured readings, not the gauge-limited needle
     * position. Float clamping keeps the conversion in range even for
     * extreme samples; the wells fit at most the capacity digits. */
    const int32_t decode_tenths = static_cast<int32_t>(
        clamp_float(decode_reading_value_, 0.0f, kDecodeDisplayMaximum) * 10.0f + 0.5f);
    const int32_t prefill_integer = static_cast<int32_t>(
        clamp_float(prefill_value_, 0.0f, static_cast<float>(kPrefillDisplayMaximum)) + 0.5f);
    const bool decode_changed = decode_tenths != drawn_decode_tenths_;
    const bool prefill_changed = prefill_integer != drawn_prefill_value_;
    if(!decode_changed && !prefill_changed) return;

    const bool has_needle = drawn_needle_value_ >= 0.0f;
    const bool decode_overlap = has_needle && areas_overlap(drawn_needle_area_, kDecodeArea);
    const bool prefill_overlap = has_needle && areas_overlap(drawn_needle_area_, kPrefillArea);

    /* Restore and composite the needle that is actually on screen. If it
     * covers a well, that well must be redrawn even when only the other
     * well's value changed. */
    const bool composite_needle = decode_overlap || prefill_overlap;
    const bool redraw_decode = decode_changed || decode_overlap;
    const bool redraw_prefill = prefill_changed || prefill_overlap;

    if(redraw_decode) add_dirty(kDecodeArea);
    if(redraw_prefill) add_dirty(kPrefillArea);
    if(composite_needle) {
        restore_needle(drawn_needle_value_);
        const bool split_x = drawn_needle_area_.x2 - drawn_needle_area_.x1 >=
                             drawn_needle_area_.y2 - drawn_needle_area_.y1;
        add_needle_bands(drawn_needle_bands_, split_x);
    }

    if(redraw_decode) draw_decode_value(decode_tenths);
    if(redraw_prefill) draw_prefill_value(prefill_integer);

    if(composite_needle) {
        draw_needle(drawn_needle_value_);
        instrument_restore_hub(frame_, background_);
        add_dirty(clipped_area(180.0f - kHubRadius - 1.0f, 180.0f - kHubRadius - 1.0f,
                               180.0f + kHubRadius + 1.0f, 180.0f + kHubRadius + 1.0f));
    }
}

void SpeedometerMode::render_thinking_light(bool force)
{
    uint8_t intensity = 0;
    if(thinking_illumination_ > 0.0f) {
        const float scaled = clamp_float(thinking_illumination_ * 255.0f + 0.5f, 1.0f, 255.0f);
        intensity = static_cast<uint8_t>(scaled);
    }
    /* An illuminated lamp is recomposited on every call because the needle
     * may have moved even when the quantized brightness did not change. */
    if(!force && intensity == 0 && drawn_thinking_intensity_ == 0) return;

    const lv_area_t area{kInstrumentThinkingLightWell.x, kInstrumentThinkingLightWell.y,
                         kInstrumentThinkingLightWell.x + kInstrumentThinkingLightWell.width - 1,
                         kInstrumentThinkingLightWell.y + kInstrumentThinkingLightWell.height - 1};
    /* The upper-left well can be crossed by the needle. Rebuild just this
     * well with the needle below the warning light, rather than letting a
     * needle move erase the lamp or leaving a rectangular hole in the needle. */
    restore_area(area);
    if(drawn_needle_value_ >= 0.0f &&
       areas_overlap(needle_area(drawn_needle_value_), area)) {
        draw_needle(drawn_needle_value_, nullptr, &area);
    }
    instrument_draw_thinking_light_overlay(frame_, intensity);
    drawn_thinking_intensity_ = intensity;
    add_dirty(area);
}

void SpeedometerMode::render_dynamic()
{
    const bool arc_changed = render_arc();
    /* Arc restoration can overlap the peak marker. Redraw the marker when an
     * arc segment changed instead of leaving a hole in the indicator. */
    render_peak(arc_changed);
    render_needle();
}

void SpeedometerMode::advance()
{
    const MetricsSample sample = provider_ != nullptr ? provider_->update(kTickSeconds)
                                                       : MetricsSample{};
    if(startup_active_) update_startup();
    else target_ = sample;
    target_.decode_tok_s = finite_or_zero(target_.decode_tok_s);
    target_.prefill_tok_s = finite_or_zero(target_.prefill_tok_s);
    update_needle(target_.decode_tok_s);
    update_decode_reading(target_.decode_tok_s);
    update_prefill(target_.prefill_tok_s);
    update_thinking(!startup_active_ && target_.thinking);
    if(!startup_active_) update_peak(target_.decode_tok_s);
    ++tick_count_;
    if(tick_count_ % kNumericIntervalTicks == 0) numeric_update_pending_ = true;
}

void SpeedometerMode::render_frame()
{
    render_dynamic();
    if(numeric_update_pending_) {
        render_numbers();
        numeric_update_pending_ = false;
    }
    /* While thinking, recomposite the small well after every needle/number
     * update so the lamp remains above the moving needle. */
    render_thinking_light(thinking_illumination_ > 0.0f ||
                          (!startup_active_ && target_.thinking));
    submit_dirty();
}

void SpeedometerMode::set_suspended(bool suspended)
{
    if(suspended_ == suspended) return;
    suspended_ = suspended;
    if(provider_ != nullptr && created_) provider_->set_active(!suspended);
    if(timer_ == nullptr) return;
    if(suspended_) {
        lv_timer_pause(timer_);
    }
    else {
        /* Do not catch up a night's worth of animation time on wake-up. */
        last_timer_tick_ = lv_tick_get();
        lv_timer_resume(timer_);
        lv_timer_reset(timer_);
        lv_timer_ready(timer_);
    }
}

void SpeedometerMode::tick()
{
    if(!created_ || suspended_) return;
    advance();
    render_frame();
}

void SpeedometerMode::advance_timer(uint32_t elapsed_ms)
{
    if(!created_ || suspended_ || elapsed_ms == 0) return;
    /* Normal callbacks use the measured LVGL tick. The clamp only prevents a
     * pathological stall from causing an unbounded catch-up loop. */
    const uint32_t clamped_ms = std::min(elapsed_ms, kMaxTimerElapsedMs);
    timer_remainder_ += static_cast<float>(clamped_ms) / 1000.0f;
    int32_t steps = 0;
    while(timer_remainder_ >= kTickSeconds) {
        advance();
        timer_remainder_ -= kTickSeconds;
        ++steps;
    }
    if(steps != 0) render_frame();
}

void SpeedometerMode::press()
{
    /* Reserved for a future short-press action. */
}

void SpeedometerMode::timer_callback(lv_timer_t * timer)
{
    auto * self = static_cast<SpeedometerMode *>(lv_timer_get_user_data(timer));
    if(self == nullptr) return;
    const uint32_t now = lv_tick_get();
    self->advance_timer(lv_tick_elaps(self->last_timer_tick_));
    self->last_timer_tick_ = now;
}

} /* namespace winter */
