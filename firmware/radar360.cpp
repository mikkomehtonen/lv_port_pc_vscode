#include "radar360.h"

#include "esphome/core/log.h"

#include "app.h"
#include "snow_globe.h"

namespace {

constexpr char kTag[] = "radar360";

winter::Application application;
winter::SnowGlobeMode snow_globe;
bool started = false;

} /* namespace */

void radar360_initialize(void)
{
    if(started) return;

    /* ESPHome's LVGL on_boot trigger runs after its display and LVGL setup.
     * Do not initialize LVGL or create another display here. */
    if(!application.start(snow_globe)) {
        ESP_LOGE(kTag, "Could not allocate or create the snow globe scene");
        return;
    }
    started = true;
    ESP_LOGI(kTag, "Snow globe started");
}
