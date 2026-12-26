#ifndef WINTER_APPLICATION_H
#define WINTER_APPLICATION_H

#include <cstdint>

#include "display_mode.h"

namespace winter {

class Application {
public:
    using NightModeCallback = void (*)(bool night_mode, void * context);

    bool start(DisplayMode & first, DisplayMode & second, bool round_screen = true);
    bool start(DisplayMode & first, DisplayMode & second, DisplayMode & third,
               bool round_screen = true);
    void press();
    bool switch_view();
    void destroy();

    /* Raw button events are timestamped by the platform so the same gesture
     * state machine works with LVGL input and ESPHome GPIO callbacks. */
    void button_press(uint32_t now_ms);
    void button_release(uint32_t now_ms);
    void update(uint32_t now_ms);
    bool night_mode() const { return night_mode_; }
    void set_night_mode_callback(NightModeCallback callback, void * context)
    {
        night_mode_callback_ = callback;
        night_mode_context_ = context;
    }

private:
    DisplayMode * first_ = nullptr;
    DisplayMode * second_ = nullptr;
    DisplayMode * third_ = nullptr;
    DisplayMode * mode_ = nullptr;
    lv_display_t * display_ = nullptr;
    lv_obj_t * screen_ = nullptr;
    lv_obj_t * hit_area_ = nullptr;
    bool screen_callback_registered_ = false;
    bool display_callback_registered_ = false;
    bool screen_deleted_callback_registered_ = false;
    bool destroying_ = false;
    bool button_down_ = false;
    bool night_gesture_ = false;
    bool night_mode_ = false;
    uint32_t button_pressed_ms_ = 0;
    NightModeCallback night_mode_callback_ = nullptr;
    void * night_mode_context_ = nullptr;

    bool start_impl(DisplayMode & first, DisplayMode & second, DisplayMode * third,
                    bool round_screen);
    bool create_hit_area();
    void destroy_impl(bool unregister_display_callbacks, bool unregister_screen_callback);
    void set_night_mode(bool night_mode);
    static void hit_callback(lv_event_t * event);
    static void screen_loaded_callback(lv_event_t * event);
    static void screen_deleted_callback(lv_event_t * event);
    static void display_deleted_callback(lv_event_t * event);
};

} /* namespace winter */

#endif /* WINTER_APPLICATION_H */
