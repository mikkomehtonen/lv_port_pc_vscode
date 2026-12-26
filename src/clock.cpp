#include "clock.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>

#include "platform.h"

#ifdef ESP_PLATFORM
#include <sys/time.h>
#include "esphome/core/time.h"
#endif

namespace winter {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int32_t kInvalidAreaX = 0;
constexpr int32_t kInvalidAreaY = 0;
constexpr int32_t kInvalidAreaEnd = -1;

lv_area_t invalid_area()
{
    return lv_area_t{kInvalidAreaX, kInvalidAreaY, kInvalidAreaEnd, kInvalidAreaEnd};
}

bool area_valid(const lv_area_t & area)
{
    return area.x1 <= area.x2 && area.y1 <= area.y2;
}

bool area_contains(const lv_area_t & outer, const lv_area_t & inner)
{
    return outer.x1 <= inner.x1 && outer.y1 <= inner.y1 &&
           outer.x2 >= inner.x2 && outer.y2 >= inner.y2;
}

int32_t wrap_signed_angle(int32_t angle)
{
    return static_cast<int32_t>(static_cast<uint32_t>(angle) & (kClockFullTurn - 1));
}

} /* namespace */

ClockMode::~ClockMode()
{
    destroy();
}

bool ClockMode::create(lv_obj_t * parent)
{
    if(created_) return true;
    parent_ = parent;
    dirty_count_ = 0;
    timer_remainder_us_ = 0;
    tick_count_ = 0;
    time_valid_ = false;
    for(lv_area_t & area : drawn_hand_areas_) area = invalid_area();
    initialize_sine();
    initialize_gear_phases();

    if(!initialize_scene() || !initialize_sprites() || !build_overlay_pixels()) {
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
    last_timer_tick_ = lv_tick_get();
    render_frame();
    const lv_area_t full_area{0, 0, kWidth - 1, kHeight - 1};
    lv_obj_invalidate_area(image_, &full_area);
    if(suspended_) lv_timer_pause(timer_);
    else lv_timer_ready(timer_);
    return true;
}

bool ClockMode::initialize_scene()
{
    background_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    frame_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    if(background_ == nullptr || frame_ == nullptr) {
        platform_free(background_);
        platform_free(frame_);
        background_ = nullptr;
        frame_ = nullptr;
        return false;
    }
    render_clock_scene(background_);
    return true;
}

bool ClockMode::initialize_sprites()
{
    sprite_storage_ = static_cast<uint32_t *>(platform_alloc(clock_sprite_storage_bytes()));
    if(sprite_storage_ == nullptr) return false;
    return clock_build_sprites(sprite_storage_, gears_, &balance_sprite_);
}

bool ClockMode::build_overlay_pixels()
{
    /* Render the fixed details once into the temporary frame, then retain only
     * the changed pixels. Replaying this sparse list avoids repeating bridge,
     * screw and jewel geometry calculations in every animation frame. */
    std::memcpy(frame_, background_, kFrameBytes);
    draw_clock_overlays(frame_);
    std::size_t count = 0;
    for(int32_t i = 0; i < kWidth * kHeight; ++i) {
        if(frame_[i] != background_[i]) ++count;
    }
    if(count != 0) {
        overlay_pixels_ = static_cast<ClockOverlayPixel *>(
            platform_alloc(count * sizeof(ClockOverlayPixel)));
        if(overlay_pixels_ == nullptr) return false;
    }
    std::size_t output = 0;
    for(int32_t i = 0; i < kWidth * kHeight; ++i) {
        if(frame_[i] == background_[i]) continue;
        overlay_pixels_[output].x = static_cast<int16_t>(i % kWidth);
        overlay_pixels_[output].y = static_cast<int16_t>(i / kWidth);
        overlay_pixels_[output].color = frame_[i];
        ++output;
    }
    overlay_count_ = count;
    return true;
}

void ClockMode::initialize_sine()
{
    if(sine_ready_) return;
    for(int32_t i = 0; i < kClockSineCount; ++i) {
        sine_[i] = static_cast<int16_t>(std::sin(i * 2.0 * kPi / kClockSineCount) * 32767.0);
    }
    sine_ready_ = true;
}

void ClockMode::initialize_gear_phases()
{
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        gear_zero_angles_[i] = 0;
        gear_offsets_[i] = 0;
    }
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const ClockGearSpec & spec = kClockGearSpecs[i];
        if(spec.parent < 0) continue;
        const ClockGearSpec & parent = kClockGearSpecs[spec.parent];
        double degrees = std::atan2(static_cast<double>(spec.y - parent.y),
                                    static_cast<double>(spec.x - parent.x)) * 180.0 / kPi;
        if(degrees < 0.0) degrees += 360.0;
        const int32_t line_angle = static_cast<int32_t>(
            degrees * kClockFullTurn / 360.0 + 0.5) & (kClockFullTurn - 1);
        const int32_t parent_zero = gear_zero_angles_[spec.parent];
        int32_t delta = (line_angle - parent_zero) & (kClockFullTurn - 1);
        if(delta >= static_cast<int32_t>(kClockFullTurn / 2)) delta -= kClockFullTurn;
        const int32_t driven_zero = line_angle + kClockFullTurn / 2 -
            static_cast<int32_t>((static_cast<int64_t>(delta) * parent.teeth) / spec.teeth) -
            kClockFullTurn / 2 / spec.teeth;
        gear_zero_angles_[i] = wrap_signed_angle(driven_zero);
        const int32_t parent_ratio = static_cast<int32_t>(
            (static_cast<int64_t>(parent_zero) * parent.teeth) / spec.teeth);
        gear_offsets_[i] = wrap_signed_angle(gear_zero_angles_[i] + parent_ratio);
    }
}

void ClockMode::destroy()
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
    platform_free(sprite_storage_);
    platform_free(overlay_pixels_);
    background_ = nullptr;
    frame_ = nullptr;
    sprite_storage_ = nullptr;
    overlay_pixels_ = nullptr;
    overlay_count_ = 0;
    dirty_count_ = 0;
    for(lv_area_t & area : drawn_hand_areas_) area = invalid_area();
    parent_ = nullptr;
    created_ = false;
    suspended_ = false;
}

void ClockMode::update_time()
{
    ClockTime next{};
    if(read_system_time(next)) {
        time_ = next;
        time_valid_ = true;
    }
    if(!time_valid_) {
        time_ = ClockTime{};
        time_valid_ = false;
    }
    hand_angles_ = calculate_hand_angles(time_.hour, time_.minute, time_.millisecond);
}

ClockHandAngles ClockMode::calculate_hand_angles(int hour, int minute,
                                                  uint32_t millisecond)
{
    hour %= 12;
    if(hour < 0) hour += 12;
    minute = std::max(0, std::min(59, minute));
    millisecond = std::min<uint32_t>(millisecond, 59999u);

    /* All three hands derive from the same fractional-second value. The
     * ratios are exact clock ratios: second=60 units, minute=1/60 of a
     * second-hand turn, and hour=1/12 of a minute-hand turn. */
    ClockHandAngles angles;
    angles.second = millisecond * kClockFullTurn / 60000u;
    angles.minute = (static_cast<uint32_t>(minute) * kClockFullTurn + angles.second) / 60u;
    angles.hour = (static_cast<uint32_t>(hour) * kClockFullTurn + angles.minute) / 12u;
    return angles;
}

uint32_t ClockMode::linked_gear_angle(uint32_t parent_angle, uint8_t parent_teeth,
                                      uint8_t teeth, int32_t offset)
{
    const uint32_t rotated = (parent_angle * parent_teeth) / teeth;
    return (static_cast<uint32_t>(offset) - rotated) & (kClockFullTurn - 1);
}

void ClockMode::compute_gear_angles()
{
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const ClockGearSpec & spec = kClockGearSpecs[i];
        if(spec.parent < 0) {
            /* The second train runs at a calm independent rate. */
            gear_angles_[i] = i == 6 ? (movement_angle_ * 3u) / 4u : movement_angle_;
        }
        else {
            const ClockGearSpec & parent = kClockGearSpecs[spec.parent];
            gear_angles_[i] = linked_gear_angle(gear_angles_[spec.parent], parent.teeth,
                                                spec.teeth, gear_offsets_[i]);
        }
    }
    const int32_t phase = static_cast<int32_t>(balance_phase_ >> 5) & (kClockSineCount - 1);
    /* +/-35 degrees, sampled from the same table as the hands. */
    balance_angle_ = (static_cast<int32_t>(sine_[phase]) * 6371) / 32767;
}

void ClockMode::render_frame()
{
    if(!created_ || frame_ == nullptr || background_ == nullptr) return;
    update_time();
    compute_gear_angles();
    std::memcpy(frame_, background_, kFrameBytes);

    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const ClockGearSpec & spec = kClockGearSpecs[i];
        clock_draw_sprite(frame_, gears_[i], spec.x, spec.y, gear_angles_[i], sine_);
    }
    clock_draw_sprite(frame_, balance_sprite_, kClockBalanceX, kClockBalanceY,
                      balance_angle_, sine_);

    for(std::size_t i = 0; i < overlay_count_; ++i) {
        const ClockOverlayPixel & pixel = overlay_pixels_[i];
        frame_[pixel.y * kWidth + pixel.x] = pixel.color;
    }

    const ClockHand hands[] = {ClockHand::Hour, ClockHand::Minute, ClockHand::Second};
    const uint32_t angles[] = {hand_angles_.hour, hand_angles_.minute, hand_angles_.second};
    lv_area_t old_areas[3];
    lv_area_t new_areas[3];
    for(int32_t i = 0; i < 3; ++i) old_areas[i] = drawn_hand_areas_[i];
    for(int32_t i = 0; i < 3; ++i) {
        new_areas[i] = clock_draw_hand(frame_, hands[i], static_cast<int32_t>(angles[i]), sine_);
    }
    clock_draw_hub(frame_);

    for(int32_t i = 0; i < 3; ++i) {
        if(area_valid(old_areas[i])) add_dirty(old_areas[i]);
        if(area_valid(new_areas[i])) add_dirty(new_areas[i]);
        drawn_hand_areas_[i] = new_areas[i];
    }
    for(int32_t i = 0; i < kClockGearCount; ++i) add_dirty(clock_gear_area(i));
    add_dirty(clock_balance_area());
    add_dirty(clock_hub_area());
    submit_dirty();
}

void ClockMode::add_dirty(const lv_area_t & area)
{
    if(image_ == nullptr || !area_valid(area)) return;
    const lv_area_t clipped{
        std::max<int32_t>(0, area.x1), std::max<int32_t>(0, area.y1),
        std::min<int32_t>(kWidth - 1, area.x2), std::min<int32_t>(kHeight - 1, area.y2)};
    if(!area_valid(clipped)) return;
    for(uint8_t i = 0; i < dirty_count_; ++i) {
        if(area_contains(dirty_[i], clipped)) return;
    }
    if(dirty_count_ < kMaxDirtyAreas) dirty_[dirty_count_++] = clipped;
    else lv_obj_invalidate_area(image_, &clipped);
}

void ClockMode::submit_dirty()
{
    if(image_ == nullptr) return;
    for(uint8_t i = 0; i < dirty_count_; ++i) lv_obj_invalidate_area(image_, &dirty_[i]);
    dirty_count_ = 0;
}

void ClockMode::advance_timer(uint32_t elapsed_ms)
{
    if(!created_ || suspended_ || elapsed_ms == 0) return;
    const uint32_t clamped_ms = std::min(elapsed_ms, kMaxTimerElapsedMs);
    timer_remainder_us_ += clamped_ms * 1000u;
    uint32_t steps = 0;
    while(timer_remainder_us_ >= kAnimationStepUs) {
        movement_angle_ = (movement_angle_ + kMasterStep) & (kClockFullTurn - 1);
        balance_phase_ = (balance_phase_ + kBalanceStep) & (kClockFullTurn - 1);
        timer_remainder_us_ -= kAnimationStepUs;
        ++steps;
    }
    if(steps != 0) {
        ++tick_count_;
        render_frame();
    }
}

void ClockMode::set_suspended(bool suspended)
{
    if(suspended_ == suspended) return;
    suspended_ = suspended;
    if(timer_ == nullptr) return;
    if(suspended_) {
        lv_timer_pause(timer_);
    }
    else {
        /* Wall time is read afresh on the next frame; mechanism phase does not
         * catch up while the view was hidden or the backlight was off. */
        last_timer_tick_ = lv_tick_get();
        timer_remainder_us_ = 0;
        lv_timer_resume(timer_);
        lv_timer_reset(timer_);
        lv_timer_ready(timer_);
    }
}

void ClockMode::tick()
{
    /* A deterministic single-step entry point for host tests and embedders. */
    advance_timer(34);
}

void ClockMode::press()
{
    /* Short presses remain reserved; medium presses are handled by Application. */
}

void ClockMode::timer_callback(lv_timer_t * timer)
{
    auto * self = static_cast<ClockMode *>(lv_timer_get_user_data(timer));
    if(self == nullptr) return;
    const uint32_t now = lv_tick_get();
    self->advance_timer(lv_tick_elaps(self->last_timer_tick_));
    self->last_timer_tick_ = now;
}

bool ClockMode::read_system_time(ClockTime & output)
{
#ifdef ESP_PLATFORM
    timeval now{};
    if(gettimeofday(&now, nullptr) != 0) return false;
    const esphome::ESPTime local = esphome::ESPTime::from_epoch_local(now.tv_sec);
    if(!local.is_valid()) return false;
    output.hour = local.hour;
    output.minute = local.minute;
    output.millisecond = static_cast<uint32_t>(local.second) * 1000u +
                         static_cast<uint32_t>(now.tv_usec / 1000);
    return true;
#else
    const auto now = std::chrono::system_clock::now();
    const int64_t epoch_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();
    const std::time_t seconds = static_cast<std::time_t>(epoch_ms / 1000);
    std::tm local{};
#if defined(_WIN32)
    if(localtime_s(&local, &seconds) != 0) return false;
#else
    if(localtime_r(&seconds, &local) == nullptr) return false;
#endif
    output.hour = local.tm_hour;
    output.minute = local.tm_min;
    output.millisecond = static_cast<uint32_t>(local.tm_sec) * 1000u +
                         static_cast<uint32_t>(epoch_ms % 1000);
    return true;
#endif
}

} /* namespace winter */
