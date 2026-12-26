#include <cstdint>
#include <iostream>
#include <stdexcept>

#include "app.h"
#include "instrument_scene.h"
#include "scene.h"
#include "simulated_metrics.h"
#define private public
#include "snow_globe.h"
#include "speedometer.h"
#undef private

namespace {

void expect(bool condition, const char * message)
{
    if(!condition) throw std::runtime_error(message);
}

struct CountingProvider final : winter::MetricsProvider {
    winter::SimulatedMetricsProvider simulated;
    int updates = 0;
    bool active = false;

    void set_active(bool value) override { active = value; }

    winter::MetricsSample update(float elapsed_seconds) override
    {
        ++updates;
        return simulated.update(elapsed_seconds);
    }
};

struct FixedProvider final : winter::MetricsProvider {
    winter::MetricsSample sample{};

    winter::MetricsSample update(float) override { return sample; }
};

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

void test_repeated_view_switching()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 90 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    CountingProvider provider;
    winter::SnowGlobeMode snow;
    winter::SpeedometerMode speedometer(provider);
    winter::Application application;
    expect(application.start(snow, speedometer, false), "initial view start failed");
    expect(snow.created_ && !speedometer.created_, "wrong initial view");
    expect(!provider.active, "speedometer provider was active with the snow globe");
    expect(timer_count(&snow) == 1 && timer_count(&speedometer) == 0,
           "initial view timer count is incorrect");

    advance_timers();
    expect(snow.tick_count_ > 0, "active snow globe did not animate");
    expect(speedometer.tick_count_ == 0 && provider.updates == 0,
           "inactive speedometer performed work");

    for(int step = 0; step < 6; ++step) {
        expect(application.switch_view(), "view switch failed");
        const bool speedometer_active = step % 2 == 0;
        expect(speedometer.created_ == speedometer_active &&
               snow.created_ == !speedometer_active, "wrong active view after switch");
        expect(provider.active == speedometer_active,
               "provider activation did not follow the visible view");
        expect(timer_count(&speedometer) == (speedometer_active ? 1 : 0) &&
               timer_count(&snow) == (speedometer_active ? 0 : 1),
               "view switch duplicated or leaked a timer");
        const bool inactive_resources_released = speedometer_active ?
            (snow.image_ == nullptr && snow.background_ == nullptr && snow.frame_ == nullptr) :
            (speedometer.image_ == nullptr && speedometer.background_ == nullptr &&
             speedometer.frame_ == nullptr);
        expect(inactive_resources_released, "inactive view retained rendering resources");

        const int inactive_ticks = speedometer_active ? snow.tick_count_ : speedometer.tick_count_;
        const int updates_before = provider.updates;
        advance_timers();
        if(speedometer_active) {
            expect(snow.tick_count_ == inactive_ticks,
                   "snow physics ran while the speedometer was visible");
            expect(speedometer.tick_count_ > 0, "active speedometer did not animate");
            expect(provider.updates > updates_before,
                   "active speedometer did not update metrics");
        }
        else {
            expect(speedometer.tick_count_ == inactive_ticks,
                   "speedometer animation ran while snow was visible");
            expect(provider.updates == updates_before,
                   "simulated metrics updated while snow was visible");
            expect(snow.tick_count_ > 0, "active snow globe did not animate after switch");
        }
    }

    expect(application.switch_view(), "could not select speedometer for night-mode test");
    const int ticks_before_night = speedometer.tick_count_;
    const int updates_before_night = provider.updates;
    application.button_press(1000);
    application.update(4000);
    expect(!provider.active && lv_timer_get_paused(speedometer.timer_),
           "night mode did not suspend metrics and the view timer");
    advance_timers();
    expect(speedometer.tick_count_ == ticks_before_night &&
               provider.updates == updates_before_night,
           "night mode allowed animation or metrics work");
    application.button_release(4001);

    application.button_press(5000);
    expect(provider.active && !lv_timer_get_paused(speedometer.timer_),
           "wake-up did not resume metrics and the view timer");
    application.button_release(5001);
    expect(speedometer.created_ && !snow.created_, "wake-up release changed the view");
    advance_timers();
    expect(speedometer.tick_count_ > ticks_before_night && provider.updates > updates_before_night,
           "view did not resume after wake-up");

    application.destroy();
    expect(!snow.created_ && !speedometer.created_, "destroy left a view active");
    expect(!provider.active, "destroy left the metrics provider active");
    expect(timer_count(&snow) == 0 && timer_count(&speedometer) == 0,
           "destroy left a mode timer registered");
    lv_display_delete(display);
    lv_deinit();
}

void test_peak_survives_view_switching_and_night_mode()
{
    lv_init();
    lv_display_t * display = lv_display_create(360, 360);
    expect(display != nullptr, "display creation failed");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    static uint8_t draw_buffer[360 * 90 * 2];
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    FixedProvider provider;
    provider.sample = {275.0f, 50000.0f};
    winter::SnowGlobeMode snow;
    winter::SpeedometerMode speedometer(provider);
    winter::Application application;
    expect(application.start(speedometer, snow, false), "initial speedometer start failed");
    speedometer.startup_active_ = false;
    speedometer.advance();
    expect(speedometer.peak_value_ == 275.0f, "test peak was not recorded");

    expect(application.switch_view(), "switch to snow globe failed");
    expect(!speedometer.created_ && speedometer.peak_value_ == 275.0f,
           "view switch cleared the recorded peak");
    expect(application.switch_view(), "switch back to speedometer failed");
    expect(speedometer.created_ && speedometer.peak_value_ == 275.0f,
           "returning to speedometer cleared the recorded peak");
    expect(speedometer.drawn_peak_alpha_ == speedometer.kPeakAlpha,
           "persistent peak marker was not drawn after view recreation");
    speedometer.startup_tick_ = speedometer.kStartupTicks - 1;
    speedometer.update_startup();
    expect(!speedometer.startup_active_ && speedometer.peak_value_ == 275.0f,
           "startup completion cleared the recorded peak");

    application.button_press(1000);
    application.update(4000);
    expect(application.night_mode() && speedometer.peak_value_ == 275.0f,
           "night mode cleared the recorded peak");
    application.button_release(4001);
    application.button_press(5000);
    expect(!application.night_mode() && speedometer.peak_value_ == 275.0f,
           "waking from night mode cleared the recorded peak");
    application.button_release(5001);

    application.destroy();
    expect(speedometer.peak_value_ == 275.0f, "view destruction cleared the recorded peak");
    lv_display_delete(display);
    lv_deinit();
}

} /* namespace */

int main()
{
    try {
        test_repeated_view_switching();
        test_peak_survives_view_switching_and_night_mode();
        std::cout << "view lifecycle tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
