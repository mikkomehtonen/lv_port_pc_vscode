#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "app.h"
#include "clock_assets.h"
#include "clock_scene.h"
#include "display_mode.h"
#define private public
#include "clock.h"
#undef private

namespace {

struct FakeMode final : winter::DisplayMode {
    bool create(lv_obj_t *) override { return true; }
    void destroy() override {}
    void tick() override {}
    void press() override {}
};

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

int timer_count(const void * user_data)
{
    int count = 0;
    for(lv_timer_t * timer = lv_timer_get_next(nullptr); timer != nullptr;
        timer = lv_timer_get_next(timer)) {
        if(lv_timer_get_user_data(timer) == user_data) ++count;
    }
    return count;
}

uint8_t flushed_pixels[360 * 360]{};
uint8_t refresh_pixels[360 * 360]{};
uint64_t observed_flushes = 0;
uint64_t observed_full_flushes = 0;
const winter::ClockMode * swapped_observation = nullptr;
bool swapped_flush_valid = true;

uint16_t swap_rgb565_test(uint16_t value)
{
    return static_cast<uint16_t>((value >> 8) | (value << 8));
}

void flush_cb(lv_display_t * display, const lv_area_t * area, uint8_t * data)
{
    ++observed_flushes;
    if(area != nullptr) {
        const int32_t x1 = std::max(0, area->x1);
        const int32_t y1 = std::max(0, area->y1);
        const int32_t x2 = std::min(359, area->x2);
        const int32_t y2 = std::min(359, area->y2);
        const int32_t area_width = area->x2 - area->x1 + 1;
        for(int32_t y = y1; y <= y2; ++y) {
            for(int32_t x = x1; x <= x2; ++x) {
                flushed_pixels[y * 360 + x] = 1;
                refresh_pixels[y * 360 + x] = 1;
                if(swapped_observation != nullptr && data != nullptr) {
                    uint16_t swapped = 0;
                    const int32_t source = (y - area->y1) * area_width + (x - area->x1);
                    std::memcpy(&swapped, data + source * 2, sizeof(swapped));
                    if(swap_rgb565_test(swapped) !=
                       swapped_observation->background_[y * 360 + x])
                        swapped_flush_valid = false;
                }
            }
        }
    }
    lv_display_flush_ready(display);
}

void refresh_event_cb(lv_event_t * event)
{
    if(lv_event_get_code(event) != LV_EVENT_REFR_READY) return;
    bool full = true;
    for(int32_t pixel = 0; pixel < 360 * 360; ++pixel) {
        if(refresh_pixels[pixel] == 0) {
            full = false;
            break;
        }
    }
    if(full) ++observed_full_flushes;
    std::fill_n(refresh_pixels, 360 * 360, 0);
}

void reset_flush_observation()
{
    std::fill_n(flushed_pixels, 360 * 360, 0);
    std::fill_n(refresh_pixels, 360 * 360, 0);
    observed_flushes = 0;
    observed_full_flushes = 0;
}

bool area_contains(const lv_area_t & area, int32_t x, int32_t y)
{
    return x >= area.x1 && x <= area.x2 && y >= area.y1 && y <= area.y2;
}

void advance_timers()
{
    for(int i = 0; i < 3; ++i) {
        lv_tick_inc(40);
        lv_timer_handler();
    }
}

uint64_t pixels_hash(const uint16_t * pixels, int32_t count)
{
    uint64_t hash = 1469598103934665603ull;
    for(int32_t i = 0; i < count; ++i) {
        hash ^= pixels[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t frame_hash(const winter::ClockMode & clock)
{
    return pixels_hash(clock.frame_, clock.kWidth * clock.kHeight);
}

std::vector<uint32_t> reference_gear_angles(const winter::ClockMode & clock)
{
    /* Golden meshing phases for the fixed gear layout. These are deliberately
     * independent of ClockMode::gear_offsets_ and gear_angles_. */
    static constexpr uint32_t offsets[winter::kClockGearCount] = {
        0, 49046, 38124, 16622, 42388, 64374, 0, 29443};
    std::vector<uint32_t> angles(winter::kClockGearCount);
    for(int32_t i = 0; i < winter::kClockGearCount; ++i) {
        const winter::ClockGearSpec & spec = winter::kClockGearSpecs[i];
        if(spec.parent < 0) {
            angles[i] = i == 6 ? (clock.movement_angle_ * 3u) / 4u : clock.movement_angle_;
            continue;
        }
        const winter::ClockGearSpec & parent = winter::kClockGearSpecs[spec.parent];
        const uint32_t rotated = (angles[spec.parent] * parent.teeth) / spec.teeth;
        angles[i] = (offsets[i] - rotated) & (winter::kClockFullTurn - 1);
    }
    return angles;
}

std::vector<uint16_t> reference_frame(const winter::ClockMode & clock,
                                      const uint32_t * gear_angles)
{
    std::vector<uint16_t> expected(clock.kWidth * clock.kHeight);
    std::memcpy(expected.data(), winter::kClockBackground, clock.kFrameBytes);
    for(int32_t i = 0; i < winter::kClockGearCount; ++i) {
        const winter::ClockGearSpec & spec = winter::kClockGearSpecs[i];
        winter::clock_draw_sprite(expected.data(), clock.gears_[i], spec.x, spec.y,
                                  gear_angles[i], clock.sine_);
    }
    winter::clock_draw_sprite(expected.data(), clock.balance_sprite_,
                              winter::kClockBalanceX, winter::kClockBalanceY,
                              clock.balance_angle_, clock.sine_);
    for(std::size_t i = 0; i < clock.overlay_count_; ++i) {
        const winter::ClockOverlayPixel & pixel = clock.overlay_pixels_[i];
        expected[pixel.y * clock.kWidth + pixel.x] = pixel.color;
    }
    const winter::ClockHand hands[] = {
        winter::ClockHand::Hour, winter::ClockHand::Minute, winter::ClockHand::Second};
    const uint32_t angles[] = {clock.hand_angles_.hour,
                               clock.hand_angles_.minute,
                               clock.hand_angles_.second};
    for(int32_t i = 0; i < 3; ++i)
        winter::clock_draw_hand(expected.data(), hands[i], angles[i], clock.sine_);
    winter::clock_draw_hub(expected.data());
    return expected;
}

void expect_reference_frame(const winter::ClockMode & clock, const uint32_t * gear_angles,
                            const char * message)
{
    const std::vector<uint16_t> expected = reference_frame(clock, gear_angles);
    expect(std::equal(expected.begin(), expected.end(), clock.background_), message);
    expect(std::equal(expected.begin(), expected.end(), clock.frame_), message);
    expect(clock.rendered_hand_angles_.hour == clock.hand_angles_.hour &&
           clock.rendered_hand_angles_.minute == clock.hand_angles_.minute &&
           clock.rendered_hand_angles_.second == clock.hand_angles_.second,
           "rendered hand angles did not follow the wall-clock targets");
    expect(clock.rendered_balance_angle_ == clock.balance_angle_,
           "rendered balance angle did not follow its target");
    for(int32_t i = 0; i < winter::kClockGearCount; ++i) {
        expect(clock.rendered_gear_angles_[i] == gear_angles[i],
               "rendered gear angle did not follow the independent reference");
    }
}

void expect_dirty_coverage(const winter::ClockMode & clock)
{
    for(int32_t tile_y = 0; tile_y < clock.kDirtyCellRows; ++tile_y) {
        for(int32_t tile_x = 0; tile_x < clock.kDirtyCellColumns; ++tile_x) {
            if(clock.changed_tiles_[tile_y * clock.kDirtyCellColumns + tile_x] == 0) continue;
            for(int32_t dy = 0; dy < clock.kDirtyCellSize; ++dy) {
                for(int32_t dx = 0; dx < clock.kDirtyCellSize; ++dx) {
                    const int32_t x = tile_x * clock.kDirtyCellSize + dx;
                    const int32_t y = tile_y * clock.kDirtyCellSize + dy;
                    bool covered = false;
                    for(uint32_t i = 0; i < clock.dirty_rect_count_; ++i) {
                        const auto & rectangle = clock.dirty_rects_[i];
                        const lv_area_t area{rectangle.x1, rectangle.y1, rectangle.x2, rectangle.y2};
                        if(area_contains(area, x, y)) {
                            covered = true;
                            break;
                        }
                    }
                    expect(covered, "dirty rectangles do not cover every changed pixel");
                }
            }
        }
    }
    for(uint32_t first = 0; first < clock.dirty_rect_count_; ++first) {
        const auto & a = clock.dirty_rects_[first];
        for(uint32_t second = first + 1; second < clock.dirty_rect_count_; ++second) {
            const auto & b = clock.dirty_rects_[second];
            const int32_t overlap_x = std::min(a.x2, b.x2) - std::max(a.x1, b.x1) + 1;
            const int32_t overlap_y = std::min(a.y2, b.y2) - std::max(a.y1, b.y1) + 1;
            expect(overlap_x <= 0 || overlap_y <= 0,
                   "dirty rectangles overlap and can be joined by LVGL");
        }
    }
}

int32_t signed_turn_difference(uint32_t a, uint32_t b)
{
    int32_t difference = static_cast<int32_t>((b - a) & (winter::kClockFullTurn - 1));
    if(difference >= static_cast<int32_t>(winter::kClockFullTurn / 2))
        difference -= winter::kClockFullTurn;
    return difference;
}

void test_hand_angles()
{
    using winter::ClockMode;
    const auto midnight = ClockMode::calculate_hand_angles(0, 0, 0);
    expect(midnight.hour == 0 && midnight.minute == 0 && midnight.second == 0,
           "midnight hands are not at twelve");

    const auto three = ClockMode::calculate_hand_angles(3, 0, 0);
    expect(three.hour == winter::kClockFullTurn / 4 && three.minute == 0 && three.second == 0,
           "hour hand is not synchronized at three");

    const auto sample = ClockMode::calculate_hand_angles(10, 30, 15000);
    expect(sample.second == 16384, "fractional second hand does not sweep at 90 degrees");
    const uint32_t expected_minute =
        (30u * winter::kClockFullTurn + sample.second) / 60u;
    const uint32_t expected_hour =
        (10u * winter::kClockFullTurn + expected_minute) / 12u;
    expect(sample.minute == expected_minute && sample.hour == expected_hour,
           "minute and hour hands are not continuously synchronized");

    const auto later = ClockMode::calculate_hand_angles(10, 30, 15500);
    expect(later.second > sample.second && later.minute > sample.minute &&
           later.hour > sample.hour, "hands did not advance together");
}

void test_hand_golden_pixels()
{
    /* These hashes come from the original bounding-box renderer. They are
     * intentionally independent of clock_draw_hand()'s optimized traversal. */
    static constexpr uint64_t expected[3][5] = {
        {0x4f127aac6265eb4eull, 0xa92691b74d9a146cull, 0x660584c2de108729ull,
         0x1a825dedca1d18d6ull, 0x708a4fddc5866ca8ull},
        {0x959902176c066802ull, 0x3c2d1f32d78a9ad8ull, 0xcec1b89fb7516201ull,
         0x7ddf8f94d0e7d9a3ull, 0xe68ef2f6167f7d24ull},
        {0x1bd17bff6c0c9459ull, 0x06e8981e71a835bbull, 0x8f257aad1a8daac0ull,
         0xb477c4eb6385501cull, 0xc57576534e45b97cull},
    };
    static constexpr int32_t angles[5] = {0, 12345, 32768, 54321, 65535};
    const winter::ClockHand hands[] = {
        winter::ClockHand::Hour, winter::ClockHand::Minute, winter::ClockHand::Second};
    int16_t sine[winter::kClockSineCount];
    for(int32_t i = 0; i < winter::kClockSineCount; ++i) {
        sine[i] = static_cast<int16_t>(std::sin(i * 2.0 * 3.14159265358979323846 /
                                                winter::kClockSineCount) * 32767.0);
    }
    const uint16_t background = winter::pack_color(winter::Color{20, 27, 33});
    std::vector<uint16_t> frame(winter::kClockWidth * winter::kClockHeight);
    for(int32_t hand = 0; hand < 3; ++hand) {
        for(int32_t sample = 0; sample < 5; ++sample) {
            std::fill(frame.begin(), frame.end(), background);
            winter::clock_draw_hand(frame.data(), hands[hand], angles[sample], sine);
            expect(pixels_hash(frame.data(), static_cast<int32_t>(frame.size())) ==
                       expected[hand][sample],
                   "hand golden pixels changed");
        }
    }
}

void test_sprite_damage()
{
    int16_t sine[winter::kClockSineCount];
    for(int32_t i = 0; i < winter::kClockSineCount; ++i) {
        sine[i] = static_cast<int16_t>(std::sin(i * 2.0 * 3.14159265358979323846 /
                                                winter::kClockSineCount) * 32767.0);
    }
    std::vector<uint32_t> storage(winter::clock_sprite_storage_bytes() / sizeof(uint32_t));
    winter::ClockSprite gears[winter::kClockGearCount]{};
    winter::ClockSprite balance{};
    expect(winter::clock_build_sprites(storage.data(), gears, &balance),
           "could not build sprite damage test sprites");

    const winter::ClockSprite & sprite = gears[0];
    const winter::ClockGearSpec & spec = winter::kClockGearSpecs[0];
    const int32_t old_angle = 123;
    const int32_t new_angle = 4567;
    const uint16_t background = winter::pack_color(winter::Color{20, 27, 33});
    std::vector<uint16_t> old_frame(winter::kClockWidth * winter::kClockHeight, background);
    std::vector<uint16_t> new_frame = old_frame;
    winter::clock_draw_sprite(old_frame.data(), sprite, spec.x, spec.y, old_angle, sine);
    winter::clock_draw_sprite(new_frame.data(), sprite, spec.x, spec.y, new_angle, sine);

    std::vector<uint8_t> mask(winter::kClockDamageTileCount, 0);
    expect(winter::clock_sprite_damage(sprite, spec.x, spec.y, old_angle, new_angle, sine,
                                       winter::kClockMovementRadius, mask.data()),
           "changed sprite did not report damage");
    for(int32_t pixel = 0; pixel < winter::kClockWidth * winter::kClockHeight; ++pixel) {
        if(old_frame[pixel] == new_frame[pixel]) continue;
        const int32_t tile = (pixel / winter::kClockWidth) / winter::kClockDamageCellSize *
                                 winter::kClockDamageColumns +
                             (pixel % winter::kClockWidth) / winter::kClockDamageCellSize;
        expect(mask[tile] != 0, "sprite damage omitted a changed pixel");
    }

    std::fill(mask.begin(), mask.end(), 1);
    expect(winter::clock_sprite_damage(sprite, spec.x, spec.y, old_angle, new_angle, sine,
                                       winter::kClockMovementRadius, mask.data()),
           "already-dirty sprite tile lost the redraw signal");
}

void test_gear_ratios()
{
    using winter::ClockMode;
    const uint32_t first = ClockMode::linked_gear_angle(1000, 50, 30, 1234);
    const uint32_t second = ClockMode::linked_gear_angle(3000, 50, 30, 1234);
    const int32_t delta = signed_turn_difference(first, second);
    expect(delta == -3333 || delta == -3334,
           "meshing gear did not use the inverse tooth-count ratio");

    const uint32_t equal_first = ClockMode::linked_gear_angle(1000, 20, 20, 500);
    const uint32_t equal_second = ClockMode::linked_gear_angle(2000, 20, 20, 500);
    expect(signed_turn_difference(equal_first, equal_second) == -1000,
           "equal-tooth meshing gears do not rotate in opposite directions");
}

void test_render_and_suspension()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 90 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);
    lv_display_add_event_cb(display, refresh_event_cb, LV_EVENT_REFR_READY, nullptr);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "clock creation failed");
    expect(clock.created_ && clock.timer_ != nullptr && clock.frame_ != nullptr &&
           clock.background_ != nullptr && clock.gears_[0].pixels != nullptr &&
           clock.balance_sprite_.pixels != nullptr,
           "clock resources were not allocated");
    expect(clock.overlay_count_ > 0, "fixed mechanical details were not cached");
    expect(std::equal(clock.frame_, clock.frame_ + clock.kWidth * clock.kHeight,
                      clock.background_),
           "display frame does not match the composed clock frame");
    expect(timer_count(&clock) == 1, "clock timer was not registered exactly once");

    const uint32_t ticks_before = clock.tick_count_;
    const uint32_t movement_before = clock.movement_angle_;
    advance_timers();
    expect(clock.tick_count_ > ticks_before && clock.movement_angle_ != movement_before,
           "visible clock mechanism did not animate");
    const uint64_t animated_hash = frame_hash(clock);
    expect(std::equal(clock.frame_, clock.frame_ + clock.kWidth * clock.kHeight,
                      clock.background_),
           "dirty-pixel update left the display frame out of sync");

    clock.set_suspended(true);
    expect(clock.performance_.rendered_frames == 0,
           "night suspension retained the previous performance window");
    expect(lv_timer_get_paused(clock.timer_), "night suspension did not pause the timer");
    const uint32_t suspended_ticks = clock.tick_count_;
    const uint32_t suspended_movement = clock.movement_angle_;
    advance_timers();
    expect(clock.tick_count_ == suspended_ticks &&
           clock.movement_angle_ == suspended_movement && frame_hash(clock) == animated_hash,
           "suspended clock continued rendering or animating");

    clock.set_suspended(false);
    expect(clock.performance_.rendered_frames == 0,
           "wake-up retained the suspended performance window");
    expect(!lv_timer_get_paused(clock.timer_), "wake-up did not resume the timer");
    advance_timers();
    expect(clock.tick_count_ > suspended_ticks && clock.movement_angle_ != suspended_movement,
           "clock did not resume after wake-up");

    clock.destroy();
    expect(!clock.created_ && clock.timer_ == nullptr && clock.frame_ == nullptr &&
           clock.background_ == nullptr && clock.gears_[0].pixels == nullptr &&
           clock.balance_sprite_.pixels == nullptr && clock.overlay_pixels_ == nullptr,
           "clock destruction retained resources");
    expect(timer_count(&clock) == 0, "clock destruction leaked its timer");
    lv_display_delete(display);
    lv_deinit();
}

void test_localized_rendering()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "localized-clock display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);
    lv_display_add_event_cb(display, refresh_event_cb, LV_EVENT_REFR_READY, nullptr);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "localized clock creation failed");
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    reset_flush_observation();
    const uint64_t presented_before = clock.performance_.presented_frames;
    std::vector<uint32_t> expected_gear_angles = reference_gear_angles(clock);
    for(int32_t i = 0; i < 180; ++i) {
        std::vector<uint16_t> previous(clock.frame_, clock.frame_ + clock.kWidth * clock.kHeight);
        std::fill_n(flushed_pixels, 360 * 360, 0);
        clock.tick();
        if(clock.tick_count_ % clock.kGearUpdateInterval == 0) {
            expected_gear_angles = reference_gear_angles(clock);
        }
        expect_reference_frame(clock, expected_gear_angles.data(),
                               "localized redraw differs from a full reference render");
        lv_tick_inc(34);
        lv_timer_handler();
        expect(!clock.frame_pending_, "clock invalidation remained pending after LVGL refresh");
        for(int32_t pixel = 0; pixel < clock.kWidth * clock.kHeight; ++pixel) {
            if(previous[pixel] != clock.frame_[pixel])
                expect(flushed_pixels[pixel] != 0,
                       "changed pixel was not included in an LVGL flush area");
        }
    }
    expect(observed_flushes > 0 && observed_full_flushes == 0,
           "localized frames caused an unexpected full-screen flush");
    expect(clock.performance_.flush_count > 0, "flush diagnostics did not collect samples");
    expect(clock.performance_.refresh_count > 0 && clock.performance_.refresh_us > 0 &&
               clock.performance_.render_us > 0 && clock.performance_.flush_us > 0 &&
               clock.performance_.flush_max_us > 0 && clock.performance_.flush_bytes > 0,
           "refresh, render or flush diagnostics did not collect samples");
    expect(clock.performance_.presented_frames > presented_before,
           "flush diagnostics did not count completed localized clock refreshes");
    expect(clock.performance_.changed_pixels > 0 && clock.performance_.dirty_pixels > 0 &&
               clock.performance_.dirty_rectangles > 0,
           "render diagnostics did not collect damage samples");

    /* Additional ticks must not queue more invalidation areas while LVGL still
     * owns the previous frame's areas. */
    clock.tick();
    const uint64_t rendered_after_first = clock.performance_.rendered_frames;
    const uint64_t hash_after_first = frame_hash(clock);
    for(int32_t i = 0; i < 3; ++i) clock.tick();
    expect(clock.performance_.rendered_frames == rendered_after_first &&
           frame_hash(clock) == hash_after_first,
           "a pending clock invalidation allowed another composition");
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_, "pending clock frame was not refreshed");
    clock.tick();
    expect(clock.performance_.rendered_frames > rendered_after_first &&
           frame_hash(clock) != hash_after_first,
           "clock did not compose the latest state after the pending refresh");
    lv_tick_inc(34);
    lv_timer_handler();
    expect(observed_full_flushes == 0, "pending-frame deferral caused a full-screen flush");

    /* A full-screen invalidation is split into strips by the small draw buffer.
     * It is one refresh and one full flush, not twelve independent frames. */
    reset_flush_observation();
    const uint64_t refreshes_before = clock.performance_.refresh_count;
    const uint64_t flushes_before = clock.performance_.flush_count;
    const uint64_t full_before = clock.performance_.full_flushes;
    const uint64_t dirty_pixels_before = clock.performance_.dirty_pixels;
    const uint64_t dirty_rectangles_before = clock.performance_.dirty_rectangles;
    clock.force_redraw_ = true;
    clock.render_frame();
    lv_tick_inc(34);
    lv_timer_handler();
    expect(observed_flushes > 1 && observed_full_flushes == 1,
           "split full-screen refresh was not detected from its coverage");
    expect(clock.performance_.refresh_count == refreshes_before + 1 &&
           clock.performance_.flush_count > flushes_before + 1 &&
           clock.performance_.full_flushes == full_before + 1,
           "refresh and full-flush diagnostics counted the wrong events");
    expect(clock.performance_.dirty_pixels == dirty_pixels_before +
               static_cast<uint64_t>(clock.kWidth) * clock.kHeight &&
           clock.performance_.dirty_rectangles == dirty_rectangles_before + 1,
           "full redraw dirty-area diagnostics were not accounted");

    const winter::ClockHand hands[] = {
        winter::ClockHand::Hour, winter::ClockHand::Minute, winter::ClockHand::Second};
    const uint16_t hand_background = winter::pack_color(winter::Color{20, 27, 33});
    std::vector<uint16_t> hand_frame(clock.kWidth * clock.kHeight);
    for(const winter::ClockHand hand : hands) {
        for(uint32_t angle = 0; angle < winter::kClockFullTurn; angle += 1024) {
            std::fill(hand_frame.begin(), hand_frame.end(), hand_background);
            const lv_area_t area = winter::clock_hand_area(hand, static_cast<int32_t>(angle),
                                                           clock.sine_);
            winter::clock_draw_hand(hand_frame.data(), hand, static_cast<int32_t>(angle),
                                    clock.sine_);
            for(int32_t pixel = 0; pixel < clock.kWidth * clock.kHeight; ++pixel) {
                if(hand_frame[pixel] == hand_background) continue;
                expect(area_contains(area, pixel % clock.kWidth, pixel / clock.kWidth),
                       "hand damage bounds omit a rendered pixel");
            }
        }
    }

    /* Exercise the bounded rectangle builder with a dense, deterministic mask. */
    for(int32_t i = 0; i < clock.kDirtyCellCount; ++i)
        clock.changed_tiles_[i] = (i * 37 + 11) % 101 < 43 ? 1 : 0;
    bool built = false;
    const int32_t cell_sizes[] = {4, 6, 8, 12, 16, 24, 36, 60, 360};
    for(int32_t cell_size : cell_sizes) {
        if(!clock.build_dirty_rectangles(cell_size)) continue;
        built = true;
        break;
    }
    expect(built && clock.dirty_rect_count_ <= clock.kMaxDirtyRects,
           "dirty rectangle builder exceeded its area budget");
    expect_dirty_coverage(clock);
    clock.reset_dirty();

    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_swapped_rgb565()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "swapped-clock display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "swapped clock creation failed");
    expect(clock.frame_swapped_ &&
               clock.image_descriptor_.header.cf == LV_COLOR_FORMAT_RGB565_SWAPPED,
           "clock did not select its swapped display buffer");
    swapped_observation = &clock;
    swapped_flush_valid = true;
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    expect(swapped_flush_valid, "swapped initial flush has incorrect pixel bytes");
    for(int32_t frame = 0; frame < 12; ++frame) {
        std::fill_n(flushed_pixels, 360 * 360, 0);
        clock.tick();
        lv_tick_inc(34);
        lv_timer_handler();
        expect(swapped_flush_valid, "swapped localized flush has incorrect pixel bytes");
        for(int32_t i = 0; i < clock.kWidth * clock.kHeight; ++i) {
            expect(clock.frame_[i] == swap_rgb565_test(clock.background_[i]),
                   "swapped display buffer differs from the native composition buffer");
        }
    }
    swapped_observation = nullptr;
    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_inactive_clock()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "inactive-clock display creation failed");
    FakeMode first;
    FakeMode second;
    winter::ClockMode clock;
    winter::Application application;
    expect(application.start(first, second, clock), "three-mode clock start failed");
    expect(!clock.created_, "inactive clock was created at startup");
    expect(application.switch_view() && application.switch_view() && clock.created_,
           "could not select the clock as the third mode");
    const uint32_t phase = clock.movement_angle_;
    const uint32_t ticks = clock.tick_count_;
    expect(application.switch_view(), "could not leave the clock view");
    expect(!clock.created_ && timer_count(&clock) == 0,
           "inactive clock retained its timer or framebuffer");
    advance_timers();
    expect(clock.movement_angle_ == phase && clock.tick_count_ == ticks,
           "inactive clock advanced its mechanism");
    expect(application.switch_view() && application.switch_view() && clock.created_,
           "could not return to the clock view");
    expect(clock.movement_angle_ == phase, "returning to the clock reset its mechanism phase");
    application.destroy();
    lv_display_delete(display);
    lv_deinit();
}

} /* namespace */

int main()
{
    try {
        test_hand_angles();
        test_hand_golden_pixels();
        test_sprite_damage();
        test_gear_ratios();
        test_render_and_suspension();
        test_localized_rendering();
        test_swapped_rgb565();
        test_inactive_clock();
        std::cout << "clock tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
