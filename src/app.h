#ifndef WINTER_APPLICATION_H
#define WINTER_APPLICATION_H

#include "display_mode.h"

namespace winter {

class Application {
public:
    bool start(DisplayMode & first, DisplayMode & second, bool round_screen = true);
    void press();
    bool switch_view();
    void destroy();

private:
    DisplayMode * first_ = nullptr;
    DisplayMode * second_ = nullptr;
    DisplayMode * mode_ = nullptr;
    lv_display_t * display_ = nullptr;
    lv_obj_t * screen_ = nullptr;
    lv_obj_t * hit_area_ = nullptr;
    bool screen_callback_registered_ = false;
    bool display_callback_registered_ = false;
    bool screen_deleted_callback_registered_ = false;
    bool destroying_ = false;

    bool create_hit_area();
    void destroy_impl(bool unregister_display_callbacks, bool unregister_screen_callback);
    static void hit_callback(lv_event_t * event);
    static void screen_loaded_callback(lv_event_t * event);
    static void screen_deleted_callback(lv_event_t * event);
    static void display_deleted_callback(lv_event_t * event);
};

} /* namespace winter */

#endif /* WINTER_APPLICATION_H */
