#include "radar360.h"

#include <cstring>

#include "esphome/core/log.h"

#include "app.h"
#include "basalt_metrics.h"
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
bool started = false;
bool configuration_valid = true;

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

void radar360_initialize(void)
{
    if(started) return;
    if(!configuration_valid) {
        ESP_LOGE(kTag, "Metrics configuration is invalid; views were not started");
        return;
    }

    /* ESPHome's LVGL on_boot trigger runs after its display and LVGL setup.
     * Do not initialize LVGL or create another display here. */
    if(!application.start(speedometer, snow_globe)) {
        ESP_LOGE(kTag, "Could not allocate or create the application views");
        return;
    }
    started = true;
    ESP_LOGI(kTag, "Speedometer started; hold the button for the snow globe");
}
