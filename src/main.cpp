#include "lvgl/lvgl.h"

#include <cstdlib>
#include <cstring>

#include "app.h"
#include "hal.h"
#include "snow_globe.h"
#include "speedometer.h"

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
}

} /* namespace */

int main()
{
    lv_init();

    lv_display_t * display = hal_init(UI_HOR_RES, UI_VER_RES);
    if(display == nullptr) return 1;

    static winter::SimulatedMetricsProvider metrics;
    static winter::SnowGlobeMode snow_globe;
    static winter::SpeedometerMode speedometer(metrics);
    static winter::Application application;
    select_metrics_scenario(metrics);

    lv_lock();
    const bool started = application.start(snow_globe, speedometer, UI_ROUND != 0);
    lv_unlock();
    if(!started) return 1;

    while(true) {
        uint32_t idle_ms = lv_timer_handler();
        if(idle_ms == LV_NO_TIMER_READY) idle_ms = LV_DEF_REFR_PERIOD;
        hal_delay_ms(idle_ms);
    }

    return 0;
}
