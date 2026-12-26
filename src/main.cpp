#include "lvgl/lvgl.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "app.h"
#include "basalt_metrics.h"
#include "clock.h"
#include "hal.h"
#include "snow_globe.h"
#include "speedometer.h"
#include "simulated_metrics.h"

namespace {

void select_metrics_scenario(winter::SimulatedMetricsProvider & provider)
{
    const char * scenario = std::getenv("RADAR360_METRICS_SCENARIO");
    if(scenario == nullptr) return;
    using Scenario = winter::SimulatedMetricsProvider::Scenario;
    if(std::strcmp(scenario, "idle") == 0) provider.set_scenario(Scenario::Idle);
    else if(std::strcmp(scenario, "decode") == 0) provider.set_scenario(Scenario::Decode);
    else if(std::strcmp(scenario, "prefill") == 0) provider.set_scenario(Scenario::Prefill);
    else if(std::strcmp(scenario, "both") == 0) provider.set_scenario(Scenario::Both);
    else if(std::strcmp(scenario, "maximum") == 0) provider.set_scenario(Scenario::Maximum);
    else if(std::strcmp(scenario, "thinking") == 0) provider.set_scenario(Scenario::Thinking);
}

bool environment_u32(const char * name, std::uint32_t & value)
{
    const char * text = std::getenv(name);
    if(text == nullptr) return true;
    if(text[0] == '\0' || text[0] == '-') return false;
    char * end = nullptr;
    errno = 0;
    const unsigned long parsed = std::strtoul(text, &end, 10);
    if(errno != 0 || end == text || *end != '\0' || parsed == 0 ||
       parsed > std::numeric_limits<std::uint32_t>::max()) return false;
    value = static_cast<std::uint32_t>(parsed);
    return true;
}

void night_mode_changed(bool night_mode, void * context)
{
    hal_set_night_mode(static_cast<lv_display_t *>(context), night_mode);
}

bool configure_basalt(winter::BasaltMetricsProvider & provider)
{
    winter::BasaltMetricsConfig config;
    const char * host = std::getenv("RADAR360_BASALT_HOST");
    if(host != nullptr && !config.set_host(host)) return false;
    std::uint32_t port = config.port;
    std::uint32_t interval = config.poll_interval_ms;
    std::uint32_t timeout = config.timeout_ms;
    if(!environment_u32("RADAR360_BASALT_PORT", port) || port > 65535 ||
       !environment_u32("RADAR360_BASALT_POLL_INTERVAL_MS", interval) ||
       !environment_u32("RADAR360_BASALT_TIMEOUT_MS", timeout)) return false;
    config.port = static_cast<std::uint16_t>(port);
    config.poll_interval_ms = interval;
    config.timeout_ms = timeout;
    return provider.configure(config);
}

} /* namespace */

int main()
{
    static winter::SimulatedMetricsProvider simulated_metrics;
    static winter::BasaltMetricsProvider basalt_metrics;
    winter::MetricsProvider * selected_metrics = &simulated_metrics;

    const char * provider_name = std::getenv("RADAR360_METRICS_PROVIDER");
    const bool use_basalt = provider_name != nullptr &&
                            std::strcmp(provider_name, "basalt") == 0;
    const bool use_simulated = provider_name == nullptr ||
                               std::strcmp(provider_name, "simulated") == 0;
    if(!use_basalt && !use_simulated) {
        std::fprintf(stderr, "RADAR360_METRICS_PROVIDER must be simulated or basalt\n");
        return 1;
    }
    if(use_basalt) {
        if(!configure_basalt(basalt_metrics)) {
            std::fprintf(stderr, "Invalid Basalt metrics configuration\n");
            return 1;
        }
        selected_metrics = &basalt_metrics;
    }
    else {
        select_metrics_scenario(simulated_metrics);
    }

    lv_init();

    lv_display_t * display = hal_init(UI_HOR_RES, UI_VER_RES);
    if(display == nullptr) return 1;

    static winter::SnowGlobeMode snow_globe;
    static winter::SpeedometerMode speedometer(*selected_metrics);
    static winter::ClockMode mechanical_clock;
    static winter::Application application;

    lv_lock();
    const bool started = application.start(speedometer, snow_globe, mechanical_clock, UI_ROUND != 0);
    lv_unlock();
    if(!started) return 1;
    application.set_night_mode_callback(night_mode_changed, display);

    while(true) {
        lv_lock();
        application.update(lv_tick_get());
        lv_unlock();
        uint32_t idle_ms = lv_timer_handler();
        if(idle_ms == LV_NO_TIMER_READY) idle_ms = LV_DEF_REFR_PERIOD;
        hal_delay_ms(idle_ms);
    }

    return 0;
}
