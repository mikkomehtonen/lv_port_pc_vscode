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
                    if(swapped != swapped_observation->frame_[y * 360 + x])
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

std::vector<uint32_t> reference_gear_angles_for_frame(uint32_t frame)
{
    // Initial orientations and signed poses per turn for this layout,
    // independent of the runtime gear train and generated strip periods.
    static constexpr uint32_t zero[] = {0, 49046, 38124, 16622, 4264, 47752, 0, 29443};
    static constexpr int32_t periods[] = {180, -108, -108, -72, 108, 72, 238, -182};
    std::vector<uint32_t> angles(winter::kClockGearCount);
    for(int32_t i = 0; i < winter::kClockGearCount; ++i) {
        const int64_t rotation = static_cast<int64_t>(frame) * winter::kClockFullTurn / periods[i];
        angles[i] = (zero[i] + rotation) & (winter::kClockFullTurn - 1);
    }
    return angles;
}

std::vector<uint32_t> reference_gear_angles(const winter::ClockMode & clock)
{
    const uint32_t frame = (clock.movement_step_ / 2) % winter::kClockGearAnimationFrames;
    return reference_gear_angles_for_frame(frame);
}

std::vector<uint16_t> reference_mechanism_frame(const winter::ClockMode & clock,
                                                const uint32_t * gear_angles)
{
    std::vector<uint16_t> expected(clock.kWidth * clock.kHeight);
    std::memcpy(expected.data(), winter::kClockBackground, clock.kFrameBytes);
    for(int32_t i = 0; i < winter::kClockGearCount; ++i) {
        const winter::ClockGearSpec & spec = winter::kClockGearSpecs[i];
        winter::clock_draw_sprite(expected.data(), clock.gears_[i], spec.x, spec.y,
                                  gear_angles[i], clock.sine_);
    }
    return expected;
}

std::vector<uint16_t> reference_frame(const winter::ClockMode & clock,
                                      const uint32_t * gear_angles)
{
    std::vector<uint16_t> expected = reference_mechanism_frame(clock, gear_angles);
    winter::clock_draw_sprite(expected.data(), clock.balance_sprite_,
                              winter::kClockBalanceX, winter::kClockBalanceY,
                              clock.balance_angle_, clock.sine_);
    winter::draw_clock_overlays(expected.data());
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
    const std::vector<uint16_t> mechanism = reference_mechanism_frame(clock, gear_angles);
    expect(std::equal(mechanism.begin(), mechanism.end(), clock.background_), message);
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

void expect_swapped_reference_frame(const winter::ClockMode & clock,
                                    const uint32_t * gear_angles)
{
    const std::vector<uint16_t> expected = reference_frame(clock, gear_angles);
    for(int32_t i = 0; i < clock.kWidth * clock.kHeight; ++i) {
        expect(clock.frame_[i] == swap_rgb565_test(expected[i]),
               "swapped diagnostic frame differs from the procedural reference");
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
    expect(sample.second == 16384, "second hand is not at 90 degrees");
    const uint32_t continuous_second = 15000u * winter::kClockFullTurn / 60000u;
    const uint32_t expected_minute =
        (30u * winter::kClockFullTurn + continuous_second) / 60u;
    const uint32_t expected_hour =
        (10u * winter::kClockFullTurn + expected_minute) / 12u;
    expect(sample.minute == expected_minute && sample.hour == expected_hour,
           "minute and hour hands are not continuously synchronized");

    const auto later = ClockMode::calculate_hand_angles(10, 30, 15500);
    expect(later.second == sample.second,
           "second hand swept instead of waiting for the next one-second step");
    expect(later.minute > sample.minute && later.hour > sample.hour,
           "minute and hour hands lost their fractional-second motion");

    const auto next = ClockMode::calculate_hand_angles(10, 30, 16000);
    expect(next.second - sample.second == winter::kClockFullTurn / 60u,
           "second hand did not advance by one discrete second");
    expect(next.minute >= later.minute && next.hour >= later.hour,
           "minute and hour hands moved backwards at a second boundary");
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

void test_overlay_operation_cache()
{
    std::vector<uint16_t> procedural(winter::kClockWidth * winter::kClockHeight);
    for(std::size_t i = 0; i < procedural.size(); ++i)
        procedural[i] = static_cast<uint16_t>((i * 40503u + 17u) & 0xffffu);
    std::vector<uint16_t> cached = procedural;
    winter::draw_clock_overlays(procedural.data());
    winter::clock_blit_overlays(cached.data(), winter::kClockOverlayPixels,
                                winter::kClockOverlayCount,
                                winter::kClockOverlayOperations);
    expect(std::equal(procedural.begin(), procedural.end(), cached.begin()),
           "cached overlay operations differ from procedural compositing");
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
    int32_t zero[winter::kClockGearCount]{};
    winter::clock_gear_phases(zero);
    uint32_t previous[winter::kClockGearCount]{};
    winter::clock_gear_angles(winter::kClockGearAnimationFrames - 1, zero, previous);
    // Exercise the joint wrap, every wheel's wrap and the old 12-second seam.
    for(uint32_t frame = 0; frame <= 540; ++frame) {
        uint32_t next[winter::kClockGearCount]{};
        winter::clock_gear_angles(frame, zero, next);
        int32_t delta[winter::kClockGearCount]{};
        for(int i = 0; i < winter::kClockGearCount; ++i) {
            const auto & gear = winter::kClockGearSpecs[i];
            constexpr int32_t turn = winter::kClockFullTurn;
            delta[i] = static_cast<int32_t>(next[i]) - static_cast<int32_t>(previous[i]);
            if(delta[i] > turn / 2) delta[i] -= turn;
            if(delta[i] < -turn / 2) delta[i] += turn;
            expect(std::abs(delta[i]) <= turn / 72 + 1, "gear jumped by more than five degrees");
            if(gear.parent < 0) {
                expect(delta[i] > 0, "drive reversed or stopped");
            }
            else {
                const auto & parent = winter::kClockGearSpecs[gear.parent];
                const int32_t slip = delta[i] * gear.teeth + delta[gear.parent] * parent.teeth;
                expect(std::abs(slip) < gear.teeth + parent.teeth,
                       "meshing gears lost their inverse tooth-count ratio");
            }
            previous[i] = next[i];
        }
    }
}

void test_animation_timing()
{
    using winter::ClockMode;

    /* Isolate the timer from composition: identical elapsed time must produce
     * the same mechanism and balance phase at different callback rates. */
    ClockMode five_fps;
    five_fps.created_ = true;
    for(int32_t i = 0; i < 15; ++i) five_fps.advance_timer(200);
    ClockMode thirty_fps;
    thirty_fps.created_ = true;
    for(int32_t i = 0; i < 90; ++i) thirty_fps.advance_timer(i % 3 == 0 ? 34 : 33);
    const uint32_t expected_steps = 3000000u / ClockMode::kAnimationStepUs;
    expect(five_fps.tick_count_ == expected_steps &&
           thirty_fps.tick_count_ == expected_steps &&
           five_fps.movement_step_ == thirty_fps.movement_step_ &&
           five_fps.balance_phase_ == thirty_fps.balance_phase_,
           "animation phase depends on timer callback batching");

    /* Sample one second at 5 FPS. The old 2 Hz motion reverses between these
     * samples; the new motion has one positive and one negative lobe. */
    ClockMode balance;
    balance.created_ = true;
    balance.initialize_sine();
    int32_t samples[6]{};
    for(int32_t i = 0; i < 6; ++i) {
        if(i != 0) balance.advance_timer(200);
        balance.compute_balance_angle();
        samples[i] = balance.balance_angle_;
    }
    expect(samples[1] > 0 && samples[2] > 0 && samples[3] < 0 && samples[4] < 0,
           "balance wheel does not complete one slow back-and-forth cycle");
    expect(std::abs(samples[5]) < 100,
           "balance wheel did not return to its starting pose after one second");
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
    const std::vector<uint32_t> initial_gear_angles = reference_gear_angles(clock);
    expect_reference_frame(clock, initial_gear_angles.data(),
                           "display frame does not match the composed clock frame");
    expect(timer_count(&clock) == 1, "clock timer was not registered exactly once");

    const uint32_t ticks_before = clock.tick_count_;
    const uint32_t movement_before = clock.movement_step_;
    advance_timers();
    expect(clock.tick_count_ > ticks_before && clock.movement_step_ != movement_before,
           "visible clock mechanism did not animate");
    const uint64_t animated_hash = frame_hash(clock);
    const std::vector<uint32_t> animated_gear_angles = reference_gear_angles(clock);
    expect_reference_frame(clock, animated_gear_angles.data(),
                           "dirty-pixel update left the display frame out of sync");

    clock.set_suspended(true);
    expect(clock.performance_.rendered_frames == 0,
           "night suspension retained the previous performance window");
    expect(lv_timer_get_paused(clock.timer_), "night suspension did not pause the timer");
    const uint32_t suspended_ticks = clock.tick_count_;
    const uint32_t suspended_movement = clock.movement_step_;
    advance_timers();
    expect(clock.tick_count_ == suspended_ticks &&
           clock.movement_step_ == suspended_movement && frame_hash(clock) == animated_hash,
           "suspended clock continued rendering or animating");

    clock.set_suspended(false);
    expect(clock.performance_.rendered_frames == 0,
           "wake-up retained the suspended performance window");
    expect(!lv_timer_get_paused(clock.timer_), "wake-up did not resume the timer");
    advance_timers();
    expect(clock.tick_count_ > suspended_ticks && clock.movement_step_ != suspended_movement,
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

    /* Move the mechanical layer without changing any hand angle. The cached
     * bounds must remain unchanged, and the hands must still be composited
     * over the newly moved gears. */
    lv_area_t cached_hand_areas[3];
    std::copy_n(clock.rendered_hand_areas_, 3, cached_hand_areas);
    const winter::ClockHandAngles cached_hand_angles = clock.rendered_hand_angles_;
    clock.movement_step_ = (clock.movement_step_ + 2) % winter::kClockGearAnimationTicks;
    clock.hand_angles_ = cached_hand_angles;
    clock.compose_local_frame(clock.default_gear_delta_source());
    for(int32_t i = 0; i < 3; ++i) {
        const lv_area_t & cached = cached_hand_areas[i];
        const lv_area_t & current = clock.rendered_hand_areas_[i];
        expect(cached.x1 == current.x1 && cached.y1 == current.y1 &&
               cached.x2 == current.x2 && cached.y2 == current.y2,
               "unchanged hands had their geometry recalculated");
    }
    const std::vector<uint32_t> cached_gear_angles = reference_gear_angles(clock);
    expect_reference_frame(clock, cached_gear_angles.data(),
                           "unchanged hands were not composited over moved gears");
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_, "cached-hand redraw remained pending");

    std::vector<uint32_t> expected_gear_angles = reference_gear_angles(clock);
    for(int32_t i = 0; i < 180; ++i) {
        std::vector<uint16_t> previous(clock.frame_, clock.frame_ + clock.kWidth * clock.kHeight);
        std::fill_n(flushed_pixels, 360 * 360, 0);
        clock.tick();
        expected_gear_angles = reference_gear_angles(clock);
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
    expect(clock.performance_.refresh_count != 0 &&
               clock.performance_.dirty_rectangles <= clock.performance_.refresh_count * 16,
           "dirty rectangle merging did not bound the invalidation count");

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

void test_diagnostic_before_first_frame()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "pre-frame diagnostic display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565_SWAPPED);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    clock.movement_step_ = 200;
    clock.set_diagnostic_mode(winter::ClockMode::DiagnosticMode::RefreshOnly);
    swapped_observation = &clock;
    swapped_flush_valid = true;
    expect(clock.create(lv_screen_active()), "pre-frame diagnostic clock creation failed");
    expect(clock.frame_valid_ && clock.rendered_gear_frame_ == 100,
           "RefreshOnly invalidated an uninitialized or incorrectly phased frame");
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_ && swapped_flush_valid,
           "initial RefreshOnly frame was not valid swapped RGB565");
    const std::vector<uint32_t> angles = reference_gear_angles_for_frame(100);
    expect_swapped_reference_frame(clock, angles.data());

    const uint64_t hash = frame_hash(clock);
    const uint64_t full_before = clock.performance_.full_invalidations;
    clock.render_frame();
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_ &&
               clock.performance_.full_invalidations > full_before &&
               frame_hash(clock) == hash,
           "RefreshOnly composed instead of isolating a valid refresh");
    swapped_observation = nullptr;
    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_diagnostic_modes()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "diagnostic display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "diagnostic clock creation failed");
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    const auto settle = [&clock]() {
        lv_tick_inc(34);
        lv_timer_handler();
        expect(!clock.frame_pending_, "diagnostic frame remained pending");
    };
    settle();

    clock.set_diagnostic_mode(winter::ClockMode::DiagnosticMode::HandsOnly);
    clock.render_frame();
    settle();
    const int32_t frozen_gear = clock.rendered_gear_frame_;
    const int32_t frozen_balance = clock.rendered_balance_angle_;
    const uint64_t hands_frames = clock.performance_.rendered_frames;
    for(int32_t i = 0; i < 6; ++i) {
        clock.tick();
        settle();
    }
    expect(clock.rendered_gear_frame_ == frozen_gear &&
               clock.rendered_balance_angle_ == frozen_balance,
           "hands-only diagnostic advanced the gear or balance layer");
    expect(clock.performance_.rendered_frames > hands_frames,
           "hands-only diagnostic did not render moving hands");

    clock.set_diagnostic_mode(winter::ClockMode::DiagnosticMode::GearsOnly);
    clock.render_frame();
    settle();
    const winter::ClockHandAngles frozen_hands = clock.rendered_hand_angles_;
    const int32_t gear_balance = clock.rendered_balance_angle_;
    const int32_t gear_before = clock.rendered_gear_frame_;
    for(int32_t i = 0; i < 6; ++i) {
        clock.tick();
        settle();
    }
    expect(clock.rendered_hand_angles_.hour == frozen_hands.hour &&
               clock.rendered_hand_angles_.minute == frozen_hands.minute &&
               clock.rendered_hand_angles_.second == frozen_hands.second &&
               clock.rendered_balance_angle_ == gear_balance,
           "gears-only diagnostic advanced the hand or balance layer");
    expect(clock.rendered_gear_frame_ != gear_before,
           "gears-only diagnostic did not advance the gear layer");

    clock.set_diagnostic_mode(winter::ClockMode::DiagnosticMode::StaticOnly);
    clock.render_frame();
    settle();
    const uint64_t static_hash = frame_hash(clock);
    const uint64_t static_frames = clock.performance_.rendered_frames;
    for(int32_t i = 0; i < 4; ++i) clock.tick();
    expect(clock.performance_.rendered_frames == static_frames &&
               frame_hash(clock) == static_hash,
           "static-only diagnostic kept rendering or changed the image");

    clock.set_diagnostic_mode(winter::ClockMode::DiagnosticMode::RefreshOnly);
    const uint64_t full_before = clock.performance_.full_invalidations;
    clock.render_frame();
    settle();
    expect(clock.performance_.full_invalidations > full_before &&
               frame_hash(clock) == static_hash,
           "refresh-only diagnostic composed instead of isolating refresh work");

    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_diagnostic_recreate()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "recreated diagnostic display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "initial recreate-test clock creation failed");
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    const auto settle = [&clock]() {
        lv_tick_inc(34);
        lv_timer_handler();
        expect(!clock.frame_pending_, "recreated diagnostic frame remained pending");
    };
    settle();

    const winter::ClockMode::DiagnosticMode modes[] = {
        winter::ClockMode::DiagnosticMode::HandsOnly,
        winter::ClockMode::DiagnosticMode::StaticOnly};
    for(winter::ClockMode::DiagnosticMode mode : modes) {
        clock.movement_step_ = 200;
        clock.set_diagnostic_mode(mode);
        clock.destroy();
        expect(clock.rendered_gear_frame_ == -1,
               "destroy retained a rendered gear pose sentinel");
        expect(clock.create(lv_screen_active()), "diagnostic clock recreation failed");
        lv_timer_pause(clock.timer_);
        settle();
        expect(clock.rendered_gear_frame_ == 100,
               "recreated diagnostic mode did not seed the preserved gear phase");
        const std::vector<uint32_t> angles = reference_gear_angles_for_frame(100);
        expect_reference_frame(clock, angles.data(),
                               "recreated diagnostic frame differs from the reference");
        clock.tick();
        settle();
        expect(clock.rendered_gear_frame_ == 100,
               "recreated diagnostic mode advanced its frozen gear layer");
    }

    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_gear_phase_cycle()
{
    winter::ClockMode clock;
    for(uint32_t step = 0; step < winter::kClockGearAnimationTicks; ++step) {
        clock.movement_step_ = step;
        const uint32_t expected = (step / 2) % winter::kClockGearAnimationFrames;
        expect(clock.target_gear_frame() == expected,
               "gear pose selection does not follow the exact animation step");
    }
}

void test_skipped_gear_poses()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "skipped-pose display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "skipped-pose clock creation failed");
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_, "initial skipped-pose frame remained pending");

    // Skip across individual gear, overlap and joint cycle boundaries.
    const uint32_t targets[] = {1, 7, 7, 179, 180, 183, 237, 241, 3093, 3096,
                                winter::kClockGearAnimationFrames - 1, 0, 3};
    for(uint32_t target : targets) {
        clock.movement_step_ = (target * 2) % winter::kClockGearAnimationTicks;
        clock.render_frame();
        expect(!clock.force_redraw_, "a skipped gear pose requested a full redraw");
        const std::vector<uint32_t> angles = reference_gear_angles_for_frame(target);
        expect_reference_frame(clock, angles.data(),
                               "skipped gear poses differ from the procedural reference");
        lv_tick_inc(34);
        lv_timer_handler();
        expect(!clock.frame_pending_, "skipped-pose invalidation remained pending");
    }

    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_malformed_gear_delta_fallback()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "malformed-delta display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "malformed-delta clock creation failed");
    lv_timer_pause(clock.timer_);
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_, "initial malformed-delta frame remained pending");

    /* Truncate a real block after several tiles. The decoder must reject it,
     * request a procedural redraw, and recover on the following render. */
    std::vector<uint32_t> offsets(winter::kClockGearFrameOffsets,
                                  winter::kClockGearFrameOffsets +
                                      winter::kClockGearDeltaBlockCount + 1);
    const uint32_t truncated_word_count = 32;
    const uint32_t original_first = offsets[1];
    expect(original_first + truncated_word_count < offsets[2],
           "malformed-delta test block is too short to truncate");
    std::vector<uint16_t> truncated(
        winter::kClockGearDeltaData + original_first,
        winter::kClockGearDeltaData + original_first + truncated_word_count);
    offsets[1] = 0;
    offsets[2] = truncated_word_count;
    const winter::ClockMode::GearDeltaSource malformed{
        offsets.data(), truncated.data(), truncated.size(),
        winter::kClockGearDeltaPalette, winter::kClockGearDeltaPaletteCount};
    clock.movement_step_ = 2;
    clock.compose_local_frame(malformed);
    expect(clock.force_redraw_, "truncated gear delta did not request a redraw");
    expect(!clock.frame_pending_, "truncated gear delta queued a partial invalidation");

    clock.render_frame();
    expect(!clock.force_redraw_, "procedural recovery did not clear the redraw request");
    lv_tick_inc(34);
    lv_timer_handler();
    expect(!clock.frame_pending_, "procedural recovery invalidation remained pending");
    const std::vector<uint32_t> angles = reference_gear_angles_for_frame(1);
    expect_reference_frame(clock, angles.data(),
                           "procedural recovery did not restore the reference frame");

    clock.destroy();
    lv_display_delete(display);
    lv_deinit();
}

void test_gear_delta_assets()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "gear delta display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 30 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    winter::ClockMode clock;
    expect(clock.create(lv_screen_active()), "gear delta clock creation failed");
    lv_timer_pause(clock.timer_);
    expect(winter::kClockGearDeltaPaletteCount <= 2048,
           "gear delta palette exceeds its packed index range");
    for(uint32_t i = 0; i < winter::kClockGearDeltaBlockCount; ++i) {
        expect(winter::kClockGearFrameOffsets[i] < winter::kClockGearFrameOffsets[i + 1] &&
                   winter::kClockGearFrameOffsets[i + 1] <= winter::kClockGearDeltaWordCount,
               "gear delta frame offsets are not monotonic");
    }
    expect(winter::kClockGearFrameOffsets[winter::kClockGearDeltaBlockCount] ==
               winter::kClockGearDeltaWordCount,
           "gear delta final offset does not match the asset size");

    uint32_t longest = 0;
    uint32_t blocks = 0;
    for(std::size_t i = 0; i < winter::kClockGearStripCount; ++i) {
        const uint32_t period = winter::kClockGearStripPeriods[i];
        expect(period > 0 && winter::kClockGearAnimationFrames % period == 0,
               "gear strip would jump at the joint wrap");
        longest = std::max(longest, period);
        blocks += period;
    }
    expect(blocks == winter::kClockGearDeltaBlockCount, "gear strip length mismatch");

    // One pass through the longest strip covers every block and every wrap.
    for(uint32_t target = 1; target <= longest; ++target) {
        clock.reset_dirty();
        expect(clock.apply_gear_delta(target, clock.default_gear_delta_source()),
               "generated gear delta could not be decoded");
        clock.rendered_gear_frame_ = static_cast<int32_t>(target);
        const std::vector<uint32_t> angles = reference_gear_angles_for_frame(target);
        const std::vector<uint16_t> expected =
            reference_mechanism_frame(clock, angles.data());
        expect(std::equal(expected.begin(), expected.end(), clock.background_),
               "generated gear delta differs from the procedural reference");
    }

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
        const std::vector<uint32_t> gear_angles = reference_gear_angles(clock);
        const std::vector<uint16_t> expected =
            reference_frame(clock, gear_angles.data());
        for(int32_t i = 0; i < clock.kWidth * clock.kHeight; ++i) {
            expect(clock.frame_[i] == swap_rgb565_test(expected[i]),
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
    const uint32_t phase = clock.movement_step_;
    const uint32_t ticks = clock.tick_count_;
    expect(application.switch_view(), "could not leave the clock view");
    expect(!clock.created_ && timer_count(&clock) == 0,
           "inactive clock retained its timer or framebuffer");
    advance_timers();
    expect(clock.movement_step_ == phase && clock.tick_count_ == ticks,
           "inactive clock advanced its mechanism");
    expect(application.switch_view() && application.switch_view() && clock.created_,
           "could not return to the clock view");
    expect(clock.movement_step_ == phase, "returning to the clock reset its mechanism phase");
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
        test_overlay_operation_cache();
        test_sprite_damage();
        test_gear_ratios();
        test_animation_timing();
        test_render_and_suspension();
        test_localized_rendering();
        test_gear_phase_cycle();
        test_skipped_gear_poses();
        test_diagnostic_before_first_frame();
        test_diagnostic_modes();
        test_diagnostic_recreate();
        test_malformed_gear_delta_fallback();
        test_gear_delta_assets();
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
