#include "app.h"

namespace winter {
namespace {

void set_round_screen(lv_obj_t * screen)
{
    /* The framebuffer and display provide the circle. Avoid LVGL rounded-child
     * layers, which allocate extra surfaces and can leave edge artifacts. */
    lv_obj_set_style_radius(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(screen, false, LV_PART_MAIN);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x03080f), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_opa(screen, LV_OPA_TRANSP, LV_PART_MAIN);
}

void screen_loaded_callback(lv_event_t * event)
{
    set_round_screen(static_cast<lv_obj_t *>(lv_event_get_param(event)));
}

} /* namespace */

bool Application::start(DisplayMode & mode, bool round_screen)
{
    mode_ = &mode;
    lv_obj_t * screen = lv_screen_active();
    if(screen == nullptr) return false;

    if(round_screen) {
        set_round_screen(screen);
        if(!screen_callback_registered_) {
            lv_display_t * display = lv_obj_get_display(screen);
            if(display != nullptr) {
                lv_display_add_event_cb(display, screen_loaded_callback, LV_EVENT_SCREEN_LOADED, nullptr);
                screen_callback_registered_ = true;
            }
        }
    }
    return mode_->create(screen);
}

void Application::press()
{
    if(mode_ != nullptr) mode_->press();
}

} /* namespace winter */
