#include "clock.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>

#ifdef _MSC_VER
#include <intrin.h>
#endif

#include "platform.h"
#include "clock_assets.h"

#ifdef ESP_PLATFORM
#include <sys/time.h>
#include "esphome/core/log.h"
#include "esphome/core/time.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#endif

namespace winter {
namespace {

#ifdef ESP_PLATFORM
constexpr char kClockDiagnosticTag[] = "clock";

void log_clock_memory(const char * stage)
{
    ESP_LOGI(kClockDiagnosticTag,
             "%s: internal heap free=%lu largest=%lu PSRAM free=%lu",
             stage,
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
             static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}
#endif

constexpr double kPi = 3.14159265358979323846;
constexpr int64_t kPerformanceReportUs = 5000000;

int64_t clock_monotonic_us()
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

uint16_t swap_rgb565(uint16_t value)
{
    return static_cast<uint16_t>((value >> 8) | (value << 8));
}

uint32_t population_count(uint32_t value)
{
    uint32_t count = 0;
    while(value != 0) {
        value &= value - 1;
        ++count;
    }
    return count;
}

uint32_t trailing_zero_count(uint32_t value)
{
    /* The delta mask is nonzero at every call site. */
#if defined(_MSC_VER)
    unsigned long index = 0;
    _BitScanForward(&index, value);
    return index;
#elif defined(__GNUC__) || defined(__clang__)
    return static_cast<uint32_t>(__builtin_ctz(value));
#else
    uint32_t count = 0;
    while((value & 1u) == 0) {
        value >>= 1;
        ++count;
    }
    return count;
#endif
}

void set_sprite_layout(ClockSprite & sprite, const uint32_t * pixels, int32_t extent)
{
    sprite.width = static_cast<uint16_t>(extent * 2 + 1);
    sprite.height = sprite.width;
    sprite.center = static_cast<uint16_t>(extent);
    sprite.pixels = pixels;
}

} /* namespace */

ClockMode::~ClockMode()
{
    destroy();
}

bool ClockMode::create(lv_obj_t * parent)
{
    if(created_) return true;
#ifdef ESP_PLATFORM
    auto log_stage = [](const char * stage, int64_t started_us) {
        const int64_t elapsed_us = esp_timer_get_time() - started_us;
        ESP_LOGI(kClockDiagnosticTag, "%s took %lld ms", stage,
                 static_cast<long long>(elapsed_us / 1000));
        log_clock_memory(stage);
    };
    int64_t stage_started_us = esp_timer_get_time();
    log_clock_memory("create start");
#endif
    parent_ = parent;
    display_ = parent_ == nullptr ? nullptr : lv_obj_get_display(parent_);
    frame_swapped_ = display_ != nullptr &&
        lv_display_get_color_format(display_) == LV_COLOR_FORMAT_RGB565_SWAPPED;
    reset_dirty();
    timer_remainder_us_ = 0;
    tick_count_ = 0;
    time_valid_ = false;
    frame_valid_ = false;
    force_redraw_ = false;
    frame_pending_ = false;
    rendered_gear_frame_ = -1;
    diagnostic_static_done_ = false;
    reset_performance_window(clock_monotonic_us());
    initialize_sine();
    initialize_gear_phases();
#ifdef ESP_PLATFORM
    log_stage("math initialization", stage_started_us);
    stage_started_us = esp_timer_get_time();
#endif

    if(!initialize_scene()) {
        destroy();
        return false;
    }
#ifdef ESP_PLATFORM
    log_stage("scene initialization", stage_started_us);
    stage_started_us = esp_timer_get_time();
#endif
    if(!initialize_sprites()) {
        destroy();
        return false;
    }
#ifdef ESP_PLATFORM
    log_stage("sprite initialization", stage_started_us);
    stage_started_us = esp_timer_get_time();
#endif
    if(!build_overlay_pixels()) {
        destroy();
        return false;
    }
#ifdef ESP_PLATFORM
    log_stage("overlay initialization", stage_started_us);
    stage_started_us = esp_timer_get_time();
#endif

    if(display_ != nullptr) {
        /* frame_pending_ is cleared by REFR_READY. If any required callback
         * cannot be allocated, fail cleanly instead of leaving rendering
         * deferred forever. */
        const bool callbacks_registered =
            lv_display_add_event_cb(display_, display_event_callback, LV_EVENT_REFR_START, this) != nullptr &&
            lv_display_add_event_cb(display_, display_event_callback, LV_EVENT_FLUSH_START, this) != nullptr &&
            lv_display_add_event_cb(display_, display_event_callback, LV_EVENT_FLUSH_FINISH, this) != nullptr &&
            lv_display_add_event_cb(display_, display_event_callback, LV_EVENT_REFR_READY, this) != nullptr;
        if(!callbacks_registered) {
            destroy();
            return false;
        }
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
    image_descriptor_.header.cf = frame_swapped_ ? LV_COLOR_FORMAT_RGB565_SWAPPED :
                                                   LV_COLOR_FORMAT_RGB565;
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
#ifdef ESP_PLATFORM
    log_stage("LVGL setup", stage_started_us);
    stage_started_us = esp_timer_get_time();
#endif
    last_timer_tick_ = lv_tick_get();
    render_frame();
#ifdef ESP_PLATFORM
    log_stage("first render", stage_started_us);
#endif
    if(suspended_) lv_timer_pause(timer_);
    else lv_timer_ready(timer_);
    return true;
}

bool ClockMode::initialize_scene()
{
    static_assert(kFrameBytes == static_cast<int32_t>(kClockBackgroundBytes),
                  "Clock framebuffer and background asset sizes must match");
    background_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    frame_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    if(background_ == nullptr || frame_ == nullptr) {
        platform_free(background_);
        platform_free(frame_);
        background_ = nullptr;
        frame_ = nullptr;
        return false;
    }
    /* The first render fills both buffers before they are used. */
    std::memcpy(frame_, kClockBackground, kFrameBytes);
    return true;
}

bool ClockMode::initialize_sprites()
{
    const std::size_t sprite_bytes = clock_sprite_storage_bytes();
    if(sprite_bytes % sizeof(uint32_t) != 0 ||
       kClockSpritePixelCount != sprite_bytes / sizeof(uint32_t)) return false;

    const uint32_t * cursor = kClockSpritePixels;
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const int32_t extent = kClockGearSpecs[i].teeth + 4;
        set_sprite_layout(gears_[i], cursor, extent);
        cursor += gears_[i].width * gears_[i].height;
    }
    set_sprite_layout(balance_sprite_, cursor, kClockBalanceRadius + 2);
    cursor += balance_sprite_.width * balance_sprite_.height;
    return cursor == kClockSpritePixels + kClockSpritePixelCount;
}

bool ClockMode::build_overlay_pixels()
{
    overlay_pixels_ = kClockOverlayPixels;
    overlay_count_ = kClockOverlayCount;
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
    int32_t zero_angles[kClockGearCount]{};
    clock_gear_phases(zero_angles, gear_offsets_);
}

void ClockMode::destroy()
{
    if(display_ != nullptr) {
        lv_display_remove_event_cb_with_user_data(display_, display_event_callback, this);
        display_ = nullptr;
    }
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
    frame_swapped_ = false;
    for(ClockSprite & gear : gears_) gear.pixels = nullptr;
    balance_sprite_.pixels = nullptr;
    overlay_pixels_ = nullptr;
    overlay_count_ = 0;
    reset_dirty();
    rendered_gear_frame_ = -1;
    diagnostic_static_done_ = false;
    frame_valid_ = false;
    force_redraw_ = false;
    frame_pending_ = false;
    reset_flush_coverage();
    flush_started_us_ = 0;
    refresh_started_us_ = 0;
    flush_area_pixels_ = 0;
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

    /* The second hand ticks once per second. Keep the minute and hour hands
     * tied to the unquantized value so their accuracy is unchanged. */
    ClockHandAngles angles;
    const uint32_t continuous_second = millisecond * kClockFullTurn / 60000u;
    angles.second = (millisecond / 1000u) * kClockFullTurn / 60u;
    angles.minute = (static_cast<uint32_t>(minute) * kClockFullTurn + continuous_second) / 60u;
    angles.hour = (static_cast<uint32_t>(hour) * kClockFullTurn + angles.minute) / 12u;
    return angles;
}

uint32_t ClockMode::linked_gear_angle(uint32_t parent_angle, uint8_t parent_teeth,
                                      uint8_t teeth, int32_t offset)
{
    const uint32_t rotated = (parent_angle * parent_teeth) / teeth;
    return (static_cast<uint32_t>(offset) - rotated) & (kClockFullTurn - 1);
}

void ClockMode::compute_balance_angle()
{
    const int32_t phase = static_cast<int32_t>(balance_phase_ >> 5) & (kClockSineCount - 1);
    /* +/-35 degrees, sampled from the same table as the hands. */
    balance_angle_ = (static_cast<int32_t>(sine_[phase]) * 6371) / 32767;
}

void ClockMode::compose_full_frame()
{
    /* Keep the mechanical layer separate from the moving details. Full
     * redraws remain procedural so any pose can be recovered after a stall. */
    const uint32_t gear_frame = target_gear_frame();
    const uint32_t gear_movement = gear_frame * kClockFullTurn / kClockGearAnimationFrames;
    clock_gear_angles(gear_movement, gear_offsets_, rendered_gear_angles_);
    std::memcpy(background_, kClockBackground, kFrameBytes);
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const ClockGearSpec & spec = kClockGearSpecs[i];
        clock_draw_sprite(background_, gears_[i], spec.x, spec.y,
                          rendered_gear_angles_[i], sine_);
    }
    if(frame_swapped_) {
        for(int32_t i = 0; i < kWidth * kHeight; ++i)
            frame_[i] = swap_rgb565(background_[i]);
    }
    else {
        std::memcpy(frame_, background_, kFrameBytes);
    }
    ClockFrameOutput output;
    output.swapped = frame_swapped_;
    clock_draw_sprite(frame_, balance_sprite_, kClockBalanceX, kClockBalanceY,
                      balance_angle_, sine_, kClockMovementRadius, nullptr, &output);
    clock_blit_overlays(frame_, overlay_pixels_, overlay_count_, kClockOverlayOperations,
                        nullptr, &output);

    const ClockHand hands[] = {ClockHand::Hour, ClockHand::Minute, ClockHand::Second};
    const uint32_t angles[] = {hand_angles_.hour, hand_angles_.minute, hand_angles_.second};
    for(int32_t i = 0; i < 3; ++i) {
        clock_draw_hand(frame_, hands[i], static_cast<int32_t>(angles[i]), sine_, nullptr, &output);
    }
    clock_draw_hub(frame_, nullptr, &output);

    rendered_gear_frame_ = static_cast<int32_t>(gear_frame);
    rendered_balance_angle_ = balance_angle_;
    rendered_hand_angles_ = hand_angles_;
    for(int32_t i = 0; i < 3; ++i)
        rendered_hand_areas_[i] = clock_hand_area(hands[i], static_cast<int32_t>(angles[i]), sine_);
    frame_valid_ = true;
    force_redraw_ = false;
    reset_dirty();
}

void ClockMode::add_damage_area(const lv_area_t & area)
{
    if(area.x2 < 0 || area.y2 < 0 || area.x1 >= kWidth || area.y1 >= kHeight ||
       area.x2 < area.x1 || area.y2 < area.y1) return;
    const int32_t x1 = std::max<int32_t>(0, area.x1);
    const int32_t y1 = std::max<int32_t>(0, area.y1);
    const int32_t x2 = std::min(kWidth - 1, area.x2);
    const int32_t y2 = std::min(kHeight - 1, area.y2);
    const int32_t first_x = x1 / kDirtyCellSize;
    const int32_t last_x = x2 / kDirtyCellSize;
    const int32_t first_y = y1 / kDirtyCellSize;
    const int32_t last_y = y2 / kDirtyCellSize;
    for(int32_t tile_y = first_y; tile_y <= last_y; ++tile_y) {
        for(int32_t tile_x = first_x; tile_x <= last_x; ++tile_x) {
            const int32_t index = tile_y * kDirtyCellColumns + tile_x;
            if(damage_tiles_[index] == 0) {
                damage_tiles_[index] = 1;
                damage_any_ = true;
            }
        }
    }
}

bool ClockMode::area_has_damage(const lv_area_t & area) const
{
    if(area.x2 < 0 || area.y2 < 0 || area.x1 >= kWidth || area.y1 >= kHeight ||
       area.x2 < area.x1 || area.y2 < area.y1) return false;
    const int32_t x1 = std::max<int32_t>(0, area.x1);
    const int32_t y1 = std::max<int32_t>(0, area.y1);
    const int32_t x2 = std::min(kWidth - 1, area.x2);
    const int32_t y2 = std::min(kHeight - 1, area.y2);
    for(int32_t tile_y = y1 / kDirtyCellSize; tile_y <= y2 / kDirtyCellSize; ++tile_y) {
        for(int32_t tile_x = x1 / kDirtyCellSize; tile_x <= x2 / kDirtyCellSize; ++tile_x) {
            if(damage_tiles_[tile_y * kDirtyCellColumns + tile_x] != 0) return true;
        }
    }
    return false;
}

void ClockMode::restore_damage()
{
    /* Restore the displayed tiles from the mechanical layer, then redraw only
     * the moving details whose bounds intersect the damage. */
    for(int32_t tile_y = 0; tile_y < kDirtyCellRows; ++tile_y) {
        for(int32_t tile_x = 0; tile_x < kDirtyCellColumns; ++tile_x) {
            const int32_t tile = tile_y * kDirtyCellColumns + tile_x;
            if(damage_tiles_[tile] == 0) continue;
            const int32_t x1 = tile_x * kDirtyCellSize;
            const int32_t y1 = tile_y * kDirtyCellSize;
            const int32_t x2 = std::min(kWidth, x1 + kDirtyCellSize);
            const int32_t y2 = std::min(kHeight, y1 + kDirtyCellSize);
            for(int32_t y = y1; y < y2; ++y) {
                for(int32_t x = x1; x < x2; ++x) {
                    const int32_t index = y * kWidth + x;
                    const uint16_t next = frame_swapped_ ? swap_rgb565(background_[index]) :
                                                           background_[index];
                    if(next == frame_[index]) continue;
                    frame_[index] = next;
                    changed_tiles_[tile] = 1;
                    ++performance_.changed_pixels;
                }
            }
        }
    }
}

void ClockMode::redraw_damage()
{
    ClockFrameOutput output;
    output.swapped = frame_swapped_;
    output.changed_tiles = changed_tiles_;
    output.changed_pixels = &performance_.changed_pixels;

    int64_t stage_started_us = clock_monotonic_us();
    if(area_has_damage(clock_balance_area())) {
        clock_draw_sprite(frame_, balance_sprite_, kClockBalanceX, kClockBalanceY,
                          rendered_balance_angle_, sine_, kClockMovementRadius,
                          damage_tiles_, &output);
    }
    clock_blit_overlays(frame_, overlay_pixels_, overlay_count_, kClockOverlayOperations,
                        damage_tiles_, &output);
    performance_.sprite_us += clock_monotonic_us() - stage_started_us;

    stage_started_us = clock_monotonic_us();
    const ClockHand hands[] = {ClockHand::Hour, ClockHand::Minute, ClockHand::Second};
    const uint32_t angles[] = {rendered_hand_angles_.hour, rendered_hand_angles_.minute,
                               rendered_hand_angles_.second};
    for(int32_t i = 0; i < 3; ++i) {
        if(area_has_damage(rendered_hand_areas_[i])) {
            clock_draw_hand(frame_, hands[i], static_cast<int32_t>(angles[i]), sine_,
                            damage_tiles_, &output);
        }
    }
    if(area_has_damage(clock_hub_area())) clock_draw_hub(frame_, damage_tiles_, &output);
    performance_.hand_us += clock_monotonic_us() - stage_started_us;
}

uint32_t ClockMode::target_gear_frame() const
{
    /* A recreated mode has no rendered pose yet. Seed it from the preserved
     * mechanism phase instead of clamping the invalid sentinel to pose zero. */
    if(rendered_gear_frame_ < 0)
        return (movement_step_ / 2) % kClockGearAnimationFrames;
    if(diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::HandsOnly) ||
       diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::StaticOnly) ||
       diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::RefreshOnly)) {
        return static_cast<uint32_t>(rendered_gear_frame_);
    }
    /* movement_step_ is the exact 360-step source phase. Deriving the pose
     * from movement_angle_ would truncate early enough to lag every other
     * generated pose (for example, step 2 would still select pose 0). */
    return (movement_step_ / 2) % kClockGearAnimationFrames;
}

ClockMode::GearDeltaSource ClockMode::default_gear_delta_source()
{
    return GearDeltaSource{kClockGearFrameOffsets, kClockGearDeltaData,
                           kClockGearDeltaWordCount, kClockGearDeltaPalette,
                           kClockGearDeltaPaletteCount};
}

bool ClockMode::apply_gear_delta(uint32_t target_frame)
{
    return apply_gear_delta(target_frame, default_gear_delta_source());
}

bool ClockMode::apply_gear_delta(uint32_t target_frame, const GearDeltaSource & source)
{
    if(target_frame >= kClockGearAnimationFrames || source.frame_offsets == nullptr ||
       source.data == nullptr || source.palette == nullptr) return false;
    const uint32_t first_word = source.frame_offsets[target_frame];
    const uint32_t last_word = source.frame_offsets[target_frame + 1];
    if(first_word >= source.word_count || last_word <= first_word ||
       last_word > source.word_count)
        return false;
    const uint16_t * cursor = source.data + first_word;
    const uint16_t * const end = source.data + last_word;
    const uint16_t tile_count = *cursor++;
    if(tile_count == 0) return false;
    for(uint32_t i = 0; i < tile_count; ++i) {
        if(static_cast<std::size_t>(end - cursor) < 2) return false;
        const uint32_t tile = *cursor++;
        const uint16_t mask = *cursor++;
        if(tile >= kDirtyCellCount || mask == 0) return false;
        const uint32_t changed_count = population_count(mask);
        const uint32_t packed_words = (changed_count * 11 + 15) / 16;
        if(static_cast<std::size_t>(end - cursor) < packed_words) return false;
        const uint16_t * const packed = cursor;
        cursor += packed_words;

        const int32_t tile_x = tile % kDirtyCellColumns;
        const int32_t tile_y = tile / kDirtyCellColumns;
        uint32_t bit_offset = 0;
        uint32_t bit = 0;
        uint32_t remaining = mask;
        while(remaining != 0) {
            const uint32_t skip = trailing_zero_count(remaining);
            bit += skip;
            remaining >>= skip;
            const uint32_t word_index = bit_offset / 16;
            const uint32_t shift = bit_offset % 16;
            if(word_index >= packed_words) return false;
            uint32_t pair = packed[word_index];
            if(shift > 5) {
                if(word_index + 1 >= packed_words) return false;
                pair |= static_cast<uint32_t>(packed[word_index + 1]) << 16;
            }
            const uint32_t palette_index = (pair >> shift) & 0x7ffu;
            if(palette_index >= source.palette_count) return false;
            const int32_t x = tile_x * kDirtyCellSize + bit % kDirtyCellSize;
            const int32_t y = tile_y * kDirtyCellSize + bit / kDirtyCellSize;
            background_[y * kWidth + x] = source.palette[palette_index];
            bit_offset += 11;
            remaining >>= 1;
            ++bit;
        }
        damage_tiles_[tile] = 1;
        damage_any_ = true;
        ++performance_.gear_delta_tiles;
    }
    if(cursor != end) return false;
    performance_.gear_delta_bytes +=
        static_cast<uint64_t>(last_word - first_word) * 2;
    return true;
}

void ClockMode::compose_local_frame(const GearDeltaSource & source)
{
    reset_dirty();
    int64_t stage_started_us = clock_monotonic_us();
    if(rendered_gear_frame_ < 0) {
        force_redraw_ = true;
        performance_.composition_us += clock_monotonic_us() - stage_started_us;
        return;
    }

    /* The generated strip advances only when its visible 15 FPS pose changes.
     * Balance and hands retain independent phase/angle-based updates. */
    const uint32_t target_frame = target_gear_frame();
    if(target_frame != static_cast<uint32_t>(rendered_gear_frame_)) {
        uint32_t current_frame = static_cast<uint32_t>(rendered_gear_frame_);
        do {
            current_frame = (current_frame + 1) % kClockGearAnimationFrames;
            if(!apply_gear_delta(current_frame, source)) {
                force_redraw_ = true;
                performance_.composition_us += clock_monotonic_us() - stage_started_us;
                return;
            }
        } while(current_frame != target_frame);
        rendered_gear_frame_ = static_cast<int32_t>(target_frame);
        const uint32_t gear_movement = target_frame * kClockFullTurn / kClockGearAnimationFrames;
        clock_gear_angles(gear_movement, gear_offsets_, rendered_gear_angles_);
    }

    const bool animate_hands =
        diagnostic_mode_ != static_cast<uint8_t>(DiagnosticMode::GearsOnly) &&
        diagnostic_mode_ != static_cast<uint8_t>(DiagnosticMode::StaticOnly);
    if(animate_hands && balance_angle_ != rendered_balance_angle_) {
        if(clock_sprite_damage(balance_sprite_, kClockBalanceX, kClockBalanceY,
                               rendered_balance_angle_, balance_angle_, sine_,
                               kClockMovementRadius, damage_tiles_))
            damage_any_ = true;
        rendered_balance_angle_ = balance_angle_;
    }

    if(animate_hands) {
        const ClockHand hands[] = {ClockHand::Hour, ClockHand::Minute, ClockHand::Second};
        const uint32_t targets[] = {hand_angles_.hour, hand_angles_.minute, hand_angles_.second};
        const uint32_t rendered[] = {rendered_hand_angles_.hour, rendered_hand_angles_.minute,
                                     rendered_hand_angles_.second};
        for(int32_t i = 0; i < 3; ++i) {
            if(targets[i] == rendered[i]) continue;
            add_damage_area(rendered_hand_areas_[i]);
            const lv_area_t new_area = clock_hand_area(hands[i], static_cast<int32_t>(targets[i]), sine_);
            add_damage_area(new_area);
            rendered_hand_areas_[i] = new_area;
            if(i == 0) rendered_hand_angles_.hour = targets[i];
            else if(i == 1) rendered_hand_angles_.minute = targets[i];
            else rendered_hand_angles_.second = targets[i];
        }
    }

    if(!damage_any_) {
        performance_.composition_us += clock_monotonic_us() - stage_started_us;
        return;
    }
    performance_.composition_us += clock_monotonic_us() - stage_started_us;

    stage_started_us = clock_monotonic_us();
    restore_damage();
    performance_.diff_us += clock_monotonic_us() - stage_started_us;
    redraw_damage();

    stage_started_us = clock_monotonic_us();
    submit_dirty();
    performance_.invalidation_us += clock_monotonic_us() - stage_started_us;
}

void ClockMode::render_frame()
{
    if(!created_ || frame_ == nullptr || background_ == nullptr) return;
    /* LVGL keeps invalidated areas until its next refresh. Defer a new
     * composition instead of queuing another frame on top of that pending
     * invalidation; the next timer tick will render the latest state. */
    if(frame_pending_) return;
    if(diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::StaticOnly) &&
       diagnostic_static_done_) return;

    const int64_t render_started_us = clock_monotonic_us();
    const auto invalidate_full = [&]() {
        int64_t stage_started_us = clock_monotonic_us();
        const lv_area_t full_area{0, 0, kWidth - 1, kHeight - 1};
        frame_pending_ = true;
        force_redraw_ = false;
        lv_obj_invalidate_area(image_, &full_area);
        performance_.invalidation_us += clock_monotonic_us() - stage_started_us;
        performance_.dirty_pixels += static_cast<uint64_t>(kWidth) * kHeight;
        performance_.dirty_rectangles += 1;
        ++performance_.full_invalidations;
    };
    /* RefreshOnly must never invalidate an uninitialized placeholder. The
     * first valid frame is composed procedurally before refresh isolation. */
    if(diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::RefreshOnly) && frame_valid_) {
        invalidate_full();
        const int64_t render_finished_us = clock_monotonic_us();
        performance_.render_us += render_finished_us - render_started_us;
        ++performance_.rendered_frames;
        maybe_report_performance(render_finished_us);
        return;
    }

    update_time();
    compute_balance_angle();
    if(diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::GearsOnly) ||
       diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::StaticOnly)) {
        hand_angles_ = rendered_hand_angles_;
        balance_angle_ = rendered_balance_angle_;
    }
    else if(diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::HandsOnly)) {
        balance_angle_ = rendered_balance_angle_;
    }

    const bool full_redraw = !frame_valid_ || force_redraw_;
    if(full_redraw) {
        int64_t stage_started_us = clock_monotonic_us();
        compose_full_frame();
        performance_.composition_us += clock_monotonic_us() - stage_started_us;
        invalidate_full();
    }
    else {
        compose_local_frame(default_gear_delta_source());
    }
    if(diagnostic_mode_ == static_cast<uint8_t>(DiagnosticMode::StaticOnly))
        diagnostic_static_done_ = true;
    const int64_t render_finished_us = clock_monotonic_us();
    performance_.render_us += render_finished_us - render_started_us;
    ++performance_.rendered_frames;
    maybe_report_performance(render_finished_us);
}

void ClockMode::reset_dirty()
{
    std::fill_n(damage_tiles_, kDirtyCellCount, 0);
    std::fill_n(changed_tiles_, kDirtyCellCount, 0);
    dirty_rect_count_ = 0;
    damage_any_ = false;
}

bool ClockMode::build_dirty_rectangles(int32_t cell_size)
{
    const int32_t columns = (kWidth + cell_size - 1) / cell_size;
    const int32_t rows = (kHeight + cell_size - 1) / cell_size;
    std::fill_n(damage_tiles_, kDirtyCellCount, 0);

    /* Convert the fine damage mask to the candidate coarse grid. Include every
     * coarse cell touched by a fine tile; candidate sizes need not be multiples
     * of the fine tile size. */
    for(int32_t fine_y = 0; fine_y < kDirtyCellRows; ++fine_y) {
        for(int32_t fine_x = 0; fine_x < kDirtyCellColumns; ++fine_x) {
            if(changed_tiles_[fine_y * kDirtyCellColumns + fine_x] == 0) continue;
            const int32_t fine_x1 = fine_x * kDirtyCellSize;
            const int32_t fine_y1 = fine_y * kDirtyCellSize;
            const int32_t first_x = fine_x1 / cell_size;
            const int32_t last_x = (fine_x1 + kDirtyCellSize - 1) / cell_size;
            const int32_t first_y = fine_y1 / cell_size;
            const int32_t last_y = (fine_y1 + kDirtyCellSize - 1) / cell_size;
            for(int32_t y = first_y; y <= last_y; ++y) {
                for(int32_t x = first_x; x <= last_x; ++x)
                    damage_tiles_[y * columns + x] = 1;
            }
        }
    }

    int32_t active_start[kDirtyCellColumns]{};
    int32_t active_end[kDirtyCellColumns]{};
    int32_t active_rect[kDirtyCellColumns]{};
    int32_t next_start[kDirtyCellColumns]{};
    int32_t next_end[kDirtyCellColumns]{};
    int32_t next_rect[kDirtyCellColumns]{};
    int32_t active_count = 0;
    uint32_t rectangle_count = 0;

    for(int32_t row = 0; row < rows; ++row) {
        int32_t next_count = 0;
        int32_t column = 0;
        while(column < columns) {
            while(column < columns && damage_tiles_[row * columns + column] == 0) ++column;
            if(column == columns) break;
            const int32_t start = column;
            while(column + 1 < columns && damage_tiles_[row * columns + column + 1] != 0)
                ++column;
            const int32_t end = column++;

            int32_t match = -1;
            for(int32_t i = 0; i < active_count; ++i) {
                if(active_start[i] == start && active_end[i] == end) {
                    match = i;
                    break;
                }
            }
            if(match >= 0) {
                DirtyRect & rectangle = dirty_rects_[active_rect[match]];
                rectangle.y2 = static_cast<int16_t>(std::min(
                    kHeight - 1, (row + 1) * cell_size - 1));
                next_start[next_count] = start;
                next_end[next_count] = end;
                next_rect[next_count] = active_rect[match];
            }
            else {
                if(rectangle_count >= kMaxBuilderRects) return false;
                DirtyRect & rectangle = dirty_rects_[rectangle_count];
                rectangle.x1 = static_cast<int16_t>(start * cell_size);
                rectangle.y1 = static_cast<int16_t>(row * cell_size);
                rectangle.x2 = static_cast<int16_t>(std::min(
                    kWidth - 1, (end + 1) * cell_size - 1));
                rectangle.y2 = static_cast<int16_t>(std::min(
                    kHeight - 1, (row + 1) * cell_size - 1));
                next_start[next_count] = start;
                next_end[next_count] = end;
                next_rect[next_count] = static_cast<int32_t>(rectangle_count);
                ++rectangle_count;
            }
            ++next_count;
        }
        for(int32_t i = 0; i < next_count; ++i) {
            active_start[i] = next_start[i];
            active_end[i] = next_end[i];
            active_rect[i] = next_rect[i];
        }
        active_count = next_count;
    }
    dirty_rect_count_ = rectangle_count;
    return merge_dirty_rectangles();
}

bool ClockMode::merge_dirty_rectangles()
{
    const auto area = [](const DirtyRect & rectangle) -> int32_t {
        return (rectangle.x2 - rectangle.x1 + 1) * (rectangle.y2 - rectangle.y1 + 1);
    };
    const auto bounds = [](const DirtyRect & a, const DirtyRect & b) {
        DirtyRect result;
        result.x1 = std::min(a.x1, b.x1);
        result.y1 = std::min(a.y1, b.y1);
        result.x2 = std::max(a.x2, b.x2);
        result.y2 = std::max(a.y2, b.y2);
        return result;
    };
    const auto overlaps = [](const DirtyRect & a, const DirtyRect & b) {
        const int32_t overlap_x = std::min(a.x2, b.x2) - std::max(a.x1, b.x1) + 1;
        const int32_t overlap_y = std::min(a.y2, b.y2) - std::max(a.y1, b.y1) + 1;
        return overlap_x > 0 && overlap_y > 0;
    };

    uint32_t merge_passes = 0;
    while(merge_passes < 8) {
        bool merged_any = false;
        uint32_t first = 0;
        while(first < dirty_rect_count_) {
            uint32_t best_second = 0;
            DirtyRect best_bounds{};
            int64_t best_added = static_cast<int64_t>(kMergeSlackPixels) + 1;
            int32_t best_area = 0;
            bool found = false;
            const uint32_t last_second = std::min(dirty_rect_count_, first + 17);
            for(uint32_t second = first + 1; second < last_second; ++second) {
                const DirtyRect merged = bounds(dirty_rects_[first], dirty_rects_[second]);
                const int64_t added = static_cast<int64_t>(area(merged)) -
                                      area(dirty_rects_[first]) - area(dirty_rects_[second]);
                if(added > kMergeSlackPixels) continue;
                const int32_t merged_area = area(merged);
                if(!found || added < best_added ||
                   (added == best_added && merged_area < best_area)) {
                    found = true;
                    best_second = second;
                    best_bounds = merged;
                    best_added = added;
                    best_area = merged_area;
                }
            }
            if(!found) {
                ++first;
                continue;
            }
            dirty_rects_[first] = best_bounds;
            for(uint32_t i = best_second; i + 1 < dirty_rect_count_; ++i)
                dirty_rects_[i] = dirty_rects_[i + 1];
            --dirty_rect_count_;
            merged_any = true;
        }
        if(!merged_any) break;
        ++merge_passes;
    }

    /* LVGL joins overlapping invalidations. Remove those joins here, where the
     * rectangle budget and SPI coverage are still under our control. */
    uint32_t cleanup_merges = 0;
    bool merged_overlap = true;
    while(merged_overlap) {
        merged_overlap = false;
        for(uint32_t first = 0; first < dirty_rect_count_ && !merged_overlap; ++first) {
            for(uint32_t second = first + 1; second < dirty_rect_count_; ++second) {
                if(!overlaps(dirty_rects_[first], dirty_rects_[second])) continue;
                if(++cleanup_merges > 16) return false;
                dirty_rects_[first] = bounds(dirty_rects_[first], dirty_rects_[second]);
                for(uint32_t i = second; i + 1 < dirty_rect_count_; ++i)
                    dirty_rects_[i] = dirty_rects_[i + 1];
                --dirty_rect_count_;
                merged_overlap = true;
                break;
            }
        }
    }
    return dirty_rect_count_ <= kMaxDirtyRects;
}

void ClockMode::submit_dirty()
{
    if(image_ != nullptr) {
        const int32_t cell_sizes[] = {4, 6, 8, 12, 16, 24, 36, 60, 360};
        bool submitted = false;
        bool full_area_submitted = false;
        for(int32_t cell_size : cell_sizes) {
            if(!build_dirty_rectangles(cell_size)) continue;
            for(uint32_t i = 0; i < dirty_rect_count_; ++i) {
                const DirtyRect & rectangle = dirty_rects_[i];
                const lv_area_t area{rectangle.x1, rectangle.y1, rectangle.x2, rectangle.y2};
                frame_pending_ = true;
                lv_obj_invalidate_area(image_, &area);
                if(rectangle.x1 == 0 && rectangle.y1 == 0 &&
                   rectangle.x2 == kWidth - 1 && rectangle.y2 == kHeight - 1)
                    full_area_submitted = true;
            }
            for(uint32_t i = 0; i < dirty_rect_count_; ++i) {
                const DirtyRect & rectangle = dirty_rects_[i];
                performance_.dirty_pixels +=
                    static_cast<uint64_t>(rectangle.x2 - rectangle.x1 + 1) *
                    static_cast<uint64_t>(rectangle.y2 - rectangle.y1 + 1);
            }
            performance_.dirty_rectangles += dirty_rect_count_;
            if(full_area_submitted) ++performance_.full_invalidations;
            submitted = true;
            break;
        }
        if(!submitted) {
            const lv_area_t full_area{0, 0, kWidth - 1, kHeight - 1};
            frame_pending_ = true;
            lv_obj_invalidate_area(image_, &full_area);
            performance_.dirty_pixels += static_cast<uint64_t>(kWidth) * kHeight;
            ++performance_.dirty_rectangles;
            ++performance_.full_invalidations;
        }
    }
    reset_dirty();
}

void ClockMode::maybe_report_performance(int64_t now_us)
{
    const int64_t elapsed_us = now_us - performance_window_started_us_;
    if(elapsed_us < kPerformanceReportUs) return;

    const PerformanceWindow & p = performance_;
    const uint64_t elapsed = static_cast<uint64_t>(elapsed_us);
    const uint64_t frames = p.rendered_frames;
    const uint64_t presented_frames = p.presented_frames;
    const uint64_t refreshes = p.refresh_count;
    const uint64_t flushes = p.flush_count;
    const uint64_t fps = presented_frames * 1000000ull / elapsed;
    const uint64_t render_fps = frames * 1000000ull / elapsed;
    const uint64_t refresh_fps = refreshes * 1000000ull / elapsed;
    const uint64_t stage_us = p.composition_us + p.sprite_us + p.hand_us +
                              p.diff_us + p.invalidation_us;
    const uint64_t cpu_us = frames == 0 ? 0 : stage_us / frames;
    const uint64_t render_us = frames == 0 ? 0 : p.render_us / frames;
    const uint64_t other_us = frames == 0 || p.render_us <= stage_us ? 0 :
        (p.render_us - stage_us) / frames;
    const uint64_t compose_us = frames == 0 ? 0 : p.composition_us / frames;
    const uint64_t sprite_us = frames == 0 ? 0 : p.sprite_us / frames;
    const uint64_t hand_us = frames == 0 ? 0 : p.hand_us / frames;
    const uint64_t diff_us = frames == 0 ? 0 : p.diff_us / frames;
    const uint64_t invalidation_us = frames == 0 ? 0 : p.invalidation_us / frames;
    const uint64_t refresh_us = refreshes == 0 ? 0 : p.refresh_us / refreshes;
    const uint64_t flush_avg_us = flushes == 0 ? 0 : p.flush_us / flushes;
    /* This is callback occupancy, not a logic-analyzer measurement of SCK.
     * flush_bytes is the LVGL area payload before driver rotation/padding,
     * commands and bus gaps. */
    const uint64_t flush_callback_percent = p.flush_us * 100ull / elapsed;
    const uint64_t changed_px = frames == 0 ? 0 : p.changed_pixels / frames;
    const uint64_t dirty_px = frames == 0 ? 0 : p.dirty_pixels / frames;
    const uint64_t rects = frames == 0 ? 0 : p.dirty_rectangles / frames;
    const uint64_t flush_bytes = p.flush_bytes;
    const uint64_t delta_bytes = p.gear_delta_bytes;
    const uint64_t delta_tiles = p.gear_delta_tiles;
    char report[1024];
    std::snprintf(report, sizeof(report),
                  "perf fps=%llu render_fps=%llu refresh_fps=%llu render_us=%llu refresh_us=%llu "
                  "cpu_us=%llu other_us=%llu compose_us=%llu sprite_us=%llu hand_us=%llu "
                  "diff_us=%llu invalid_us=%llu flush_avg_us=%llu flush_max_us=%llu "
                  "flush_total_us=%llu flush_n=%llu flush_callback_pct=%llu%% changed_px=%llu "
                  "dirty_px=%llu rects=%llu flush_payload_bytes=%llu full=%llu/%llu "
                  "delta_bytes=%llu delta_tiles=%llu",
                  static_cast<unsigned long long>(fps), static_cast<unsigned long long>(render_fps),
                  static_cast<unsigned long long>(refresh_fps), static_cast<unsigned long long>(render_us),
                  static_cast<unsigned long long>(refresh_us), static_cast<unsigned long long>(cpu_us),
                  static_cast<unsigned long long>(other_us), static_cast<unsigned long long>(compose_us),
                  static_cast<unsigned long long>(sprite_us), static_cast<unsigned long long>(hand_us),
                  static_cast<unsigned long long>(diff_us), static_cast<unsigned long long>(invalidation_us),
                  static_cast<unsigned long long>(flush_avg_us),
                  static_cast<unsigned long long>(p.flush_max_us),
                  static_cast<unsigned long long>(p.flush_us), static_cast<unsigned long long>(flushes),
                  static_cast<unsigned long long>(flush_callback_percent),
                  static_cast<unsigned long long>(changed_px), static_cast<unsigned long long>(dirty_px),
                  static_cast<unsigned long long>(rects), static_cast<unsigned long long>(flush_bytes),
                  static_cast<unsigned long long>(p.full_invalidations),
                  static_cast<unsigned long long>(p.full_flushes),
                  static_cast<unsigned long long>(delta_bytes),
                  static_cast<unsigned long long>(delta_tiles));
#ifdef ESP_PLATFORM
    ESP_LOGI(kClockDiagnosticTag, "%s", report);
#else
    std::fprintf(stderr, "clock %s\n", report);
#endif
    reset_performance_window(now_us);
}

void ClockMode::reset_performance_window(int64_t now_us)
{
    performance_ = PerformanceWindow{};
    performance_window_started_us_ = now_us;
    flush_started_us_ = 0;
    refresh_started_us_ = 0;
    flush_area_pixels_ = 0;
    reset_flush_coverage();
}

void ClockMode::reset_flush_coverage()
{
    std::fill_n(&flush_coverage_[0][0], kHeight * kFlushCoverageWords, 0);
    refresh_has_flush_ = false;
}

void ClockMode::record_flush_area(const lv_area_t & area)
{
    if(area.x2 < 0 || area.y2 < 0 || area.x1 >= kWidth || area.y1 >= kHeight ||
       area.x2 < area.x1 || area.y2 < area.y1) return;
    const int32_t x1 = std::max<int32_t>(0, area.x1);
    const int32_t y1 = std::max<int32_t>(0, area.y1);
    const int32_t x2 = std::min(kWidth - 1, area.x2);
    const int32_t y2 = std::min(kHeight - 1, area.y2);
    refresh_has_flush_ = true;

    for(int32_t y = y1; y <= y2; ++y) {
        uint64_t * row = flush_coverage_[y];
        const int32_t first_word = x1 / 64;
        const int32_t last_word = x2 / 64;
        for(int32_t word = first_word; word <= last_word; ++word) {
            const uint32_t first_bit = word == first_word ? x1 % 64 : 0;
            const uint32_t last_bit = word == last_word ? x2 % 64 : 63;
            const uint64_t high = ~0ull << first_bit;
            const uint64_t low = last_bit == 63 ? ~0ull : ((1ull << (last_bit + 1)) - 1);
            row[word] |= high & low;
        }
    }
}

bool ClockMode::flush_coverage_is_full() const
{
    const uint64_t last_word_mask = kWidth % 64 == 0 ? ~0ull :
        ((1ull << (kWidth % 64)) - 1);
    for(int32_t y = 0; y < kHeight; ++y) {
        for(int32_t word = 0; word + 1 < kFlushCoverageWords; ++word) {
            if(flush_coverage_[y][word] != ~0ull) return false;
        }
        if(flush_coverage_[y][kFlushCoverageWords - 1] != last_word_mask) return false;
    }
    return true;
}

void ClockMode::display_event_callback(lv_event_t * event)
{
    auto * self = static_cast<ClockMode *>(lv_event_get_user_data(event));
    if(self == nullptr) return;
    const lv_event_code_t code = lv_event_get_code(event);
    const auto * area = static_cast<const lv_area_t *>(lv_event_get_param(event));
    if(code == LV_EVENT_REFR_START) {
        self->refresh_started_us_ = clock_monotonic_us();
        self->reset_flush_coverage();
        return;
    }
    if(code == LV_EVENT_FLUSH_START) {
        self->flush_started_us_ = clock_monotonic_us();
        self->flush_area_pixels_ = area == nullptr ? 0 :
            static_cast<uint32_t>((area->x2 - area->x1 + 1) * (area->y2 - area->y1 + 1));
        return;
    }
    if(code == LV_EVENT_REFR_READY) {
        const int64_t now_us = clock_monotonic_us();
        if(self->refresh_started_us_ != 0 || self->refresh_has_flush_) {
            if(self->refresh_started_us_ != 0)
                self->performance_.refresh_us += now_us - self->refresh_started_us_;
            ++self->performance_.refresh_count;
            self->refresh_started_us_ = 0;
        }
        if(self->refresh_has_flush_) {
            if(self->flush_coverage_is_full()) ++self->performance_.full_flushes;
            if(self->frame_pending_) {
                ++self->performance_.presented_frames;
                self->frame_pending_ = false;
            }
        }
        self->reset_flush_coverage();
        return;
    }
    if(code != LV_EVENT_FLUSH_FINISH) return;
    const int64_t now_us = clock_monotonic_us();
    if(self->flush_started_us_ != 0) {
        const int64_t elapsed_us = now_us - self->flush_started_us_;
        self->performance_.flush_us += elapsed_us;
        self->performance_.flush_max_us = std::max(self->performance_.flush_max_us,
                                                   static_cast<uint64_t>(elapsed_us));
    }
    /* ESPHome's MIPI SPI driver uses polling transfers and returns after their
     * completion. With an asynchronous driver, FLUSH_FINISH only means that
     * the callback returned; transfer time needs separate driver instrumentation. */
    ++self->performance_.flush_count;
    self->performance_.flush_bytes += static_cast<uint64_t>(self->flush_area_pixels_) * 2;
    if(area != nullptr) self->record_flush_area(*area);
    self->flush_started_us_ = 0;
    self->flush_area_pixels_ = 0;
}

void ClockMode::advance_timer(uint32_t elapsed_ms)
{
    if(!created_ || suspended_ || elapsed_ms == 0) return;
    const uint32_t clamped_ms = std::min(elapsed_ms, kMaxTimerElapsedMs);
    timer_remainder_us_ += clamped_ms * 1000u;
    uint32_t steps = 0;
    while(timer_remainder_us_ >= kAnimationStepUs) {
        /* Use an exact 360-step mechanical cycle. The previous truncated
         * increment accumulated a small phase error and prevented a short,
         * repeatable build-time animation strip. */
        movement_step_ = (movement_step_ + 1) % kClockGearAnimationTicks;
        movement_angle_ = movement_step_ * kClockFullTurn / kClockGearAnimationTicks;
        balance_phase_ = (balance_phase_ + kBalanceStep) & (kClockFullTurn - 1);
        timer_remainder_us_ -= kAnimationStepUs;
        ++steps;
    }
    if(steps != 0) {
        tick_count_ += steps;
        render_frame();
    }
}

void ClockMode::set_suspended(bool suspended)
{
    if(suspended_ == suspended) return;
    suspended_ = suspended;
    /* Do not charge the suspended interval to the next performance window. */
    reset_performance_window(clock_monotonic_us());
    if(timer_ == nullptr) return;
    if(suspended_) {
        lv_timer_pause(timer_);
    }
    else {
        /* Wall time is read afresh on the next frame; mechanism phase does not
         * catch up while the view was hidden or the backlight was off. */
        last_timer_tick_ = lv_tick_get();
        timer_remainder_us_ = 0;
        force_redraw_ = true;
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
