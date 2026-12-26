#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>

#include "app.h"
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

void flush_cb(lv_display_t * display, const lv_area_t *, uint8_t *)
{
    lv_display_flush_ready(display);
}

void advance_timers()
{
    for(int i = 0; i < 3; ++i) {
        lv_tick_inc(40);
        lv_timer_handler();
    }
}

uint64_t frame_hash(const winter::ClockMode & clock)
{
    uint64_t hash = 1469598103934665603ull;
    for(int32_t i = 0; i < clock.kWidth * clock.kHeight; ++i) {
        hash ^= clock.frame_[i];
        hash *= 1099511628211ull;
    }
    return hash;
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
    expect(lv_timer_get_paused(clock.timer_), "night suspension did not pause the timer");
    const uint32_t suspended_ticks = clock.tick_count_;
    const uint32_t suspended_movement = clock.movement_angle_;
    advance_timers();
    expect(clock.tick_count_ == suspended_ticks &&
           clock.movement_angle_ == suspended_movement && frame_hash(clock) == animated_hash,
           "suspended clock continued rendering or animating");

    clock.set_suspended(false);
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
        test_gear_ratios();
        test_render_and_suspension();
        test_inactive_clock();
        std::cout << "clock tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
