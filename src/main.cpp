#include "lvgl/lvgl.h"

#include "app.h"
#include "hal.h"
#include "snow_globe.h"

int main()
{
    lv_init();

    lv_display_t * display = hal_init(UI_HOR_RES, UI_VER_RES);
    if(display == nullptr) return 1;

    static winter::Application application;
    static winter::SnowGlobeMode snow_globe;

    lv_lock();
    const bool started = application.start(snow_globe, UI_ROUND != 0);
    lv_unlock();
    if(!started) return 1;

    while(true) {
        uint32_t idle_ms = lv_timer_handler();
        if(idle_ms == LV_NO_TIMER_READY) idle_ms = LV_DEF_REFR_PERIOD;
        hal_delay_ms(idle_ms);
    }

    return 0;
}
