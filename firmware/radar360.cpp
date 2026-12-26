#include "radar360.h"

#include <cstring>

#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/light/light_state.h"
#include "esp_system.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include "app.h"
#include "basalt_metrics.h"
#include "clock.h"
#include "simulated_metrics.h"
#include "snow_globe.h"
#include "speedometer.h"

namespace {

constexpr char kTag[] = "radar360";

winter::Application application;
winter::SimulatedMetricsProvider simulated_metrics;
winter::BasaltMetricsProvider basalt_metrics;
winter::MetricsProvider * selected_metrics = &simulated_metrics;
winter::SnowGlobeMode snow_globe;
winter::SpeedometerMode speedometer(*selected_metrics);
winter::ClockMode mechanical_clock;
bool started = false;
bool configuration_valid = true;
esphome::light::LightState * backlight = nullptr;
esphome::lvgl::LvglComponent * lvgl_component = nullptr;
float saved_backlight_brightness = 1.0f;

void night_mode_changed(bool night_mode, void *)
{
    if(night_mode) {
        if(backlight != nullptr) {
            /* Save the target brightness, not a gamma-corrected intermediate
             * value, so waking restores the selected level exactly once. */
            float brightness = 0.0f;
            backlight->remote_values.as_brightness(&brightness);
            if(brightness > 0.0f) saved_backlight_brightness = brightness;
            backlight->turn_off().set_transition_length(0).perform();
        }
        if(lvgl_component != nullptr) lvgl_component->set_paused(true, false);
    }
    else {
        if(lvgl_component != nullptr) lvgl_component->set_paused(false, false);
        if(backlight != nullptr) {
            backlight->turn_on()
                .set_brightness(saved_backlight_brightness)
                .set_transition_length(0)
                .perform();
        }
    }
}

} /* namespace */

extern "C" int radar360_configure_metrics(const char * provider, const char * host,
                                           unsigned int port, unsigned int poll_interval_ms,
                                           unsigned int timeout_ms)
{
    if(provider == nullptr) {
        ESP_LOGE(kTag, "Invalid metrics provider configuration");
        configuration_valid = false;
        return 0;
    }
    if(std::strcmp(provider, "simulated") == 0) {
        selected_metrics = &simulated_metrics;
        speedometer.set_metrics_provider(*selected_metrics);
        configuration_valid = true;
        return 1;
    }
    if(std::strcmp(provider, "basalt") != 0) {
        ESP_LOGE(kTag, "Metrics provider must be simulated or basalt");
        configuration_valid = false;
        return 0;
    }
    if(host == nullptr || port == 0 || port > 65535 ||
       poll_interval_ms == 0 || timeout_ms == 0) {
        ESP_LOGE(kTag, "Invalid Basalt metrics configuration");
        configuration_valid = false;
        return 0;
    }

    winter::BasaltMetricsConfig config;
    if(!config.set_host(host)) {
        ESP_LOGE(kTag, "Invalid Basalt host");
        configuration_valid = false;
        return 0;
    }
    config.port = static_cast<std::uint16_t>(port);
    config.poll_interval_ms = poll_interval_ms;
    config.timeout_ms = timeout_ms;
    if(!basalt_metrics.configure(config)) {
        ESP_LOGE(kTag, "Could not configure Basalt metrics");
        configuration_valid = false;
        return 0;
    }
    selected_metrics = &basalt_metrics;
    speedometer.set_metrics_provider(*selected_metrics);
    configuration_valid = true;
    return 1;
}

extern "C" void radar360_set_night_mode_handler(
    esphome::light::LightState * backlight_state,
    esphome::lvgl::LvglComponent * lvgl)
{
    backlight = backlight_state;
    lvgl_component = lvgl;
    application.set_night_mode_callback(night_mode_changed, nullptr);
}

extern "C" void radar360_button_press(void)
{
    if(started) application.button_press(esphome::millis());
}

extern "C" void radar360_button_release(void)
{
    if(started) application.button_release(esphome::millis());
}

extern "C" void radar360_update(void)
{
    if(started) application.update(esphome::millis());
}

void radar360_initialize(void)
{
    if(started) return;
    ESP_LOGI(kTag, "ESP32 reset reason: %d", static_cast<int>(esp_reset_reason()));
    if(!configuration_valid) {
        ESP_LOGE(kTag, "Metrics configuration is invalid; views were not started");
        return;
    }

    /* This boot callback runs after ESPHome's display and LVGL setup.
     * Do not initialize LVGL or create another display here. */
    if(!application.start(speedometer, snow_globe, mechanical_clock)) {
        ESP_LOGE(kTag, "Could not allocate or create the application views");
        return;
    }
    started = true;
    ESP_LOGI(kTag, "Radar 360 started; 1-3 s changes view, 3 s enters night mode");
}
