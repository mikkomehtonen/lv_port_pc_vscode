#include "lvgl/lvgl.h"

#include "app.h"
#include "hal.h"
#include "snow_globe.h"

#if UI_ROUND
static void set_round_screen(lv_obj_t * screen)
{
    /* The framebuffer and X11 window shape provide the circle. Avoid LVGL's
     * rounded-corner child layers, which allocate extra ARGB surfaces and can
     * leave edge artifacts with partial RGB565 rendering. */
    lv_obj_set_style_radius(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(screen, false, LV_PART_MAIN);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x03080f), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_opa(screen, LV_OPA_TRANSP, LV_PART_MAIN);
}

static void screen_loaded_callback(lv_event_t * event)
{
    set_round_screen(static_cast<lv_obj_t *>(lv_event_get_param(event)));
}
#endif

static void physical_button_callback(void * user_data)
{
    static_cast<winter::Application *>(user_data)->press();
}

int main()
{
    lv_init();

    lv_display_t * display = hal_init(UI_HOR_RES, UI_VER_RES);
    if(display == nullptr) return 1;

#if UI_ROUND
    lv_display_add_event_cb(display, screen_loaded_callback, LV_EVENT_SCREEN_LOADED, nullptr);
    set_round_screen(lv_screen_active());
#endif

    static winter::Application application;
    static winter::SnowGlobeMode snow_globe;
    hal_set_button_callback(physical_button_callback, &application);

    lv_lock();
    const bool started = application.start(snow_globe);
    lv_unlock();
    if(!started) return 1;

    while(true) {
        uint32_t idle_ms = lv_timer_handler();
        if(idle_ms == LV_NO_TIMER_READY) idle_ms = LV_DEF_REFR_PERIOD;
        hal_delay_ms(idle_ms);
    }

    return 0;
}
