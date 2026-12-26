#include "app.h"

namespace winter {
namespace {

constexpr uint32_t kShortPressLimitMs = 1000;
constexpr uint32_t kNightPressMs = 3000;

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

} /* namespace */

bool Application::start(DisplayMode & first, DisplayMode & second, bool round_screen)
{
    return start_impl(first, second, nullptr, round_screen);
}

bool Application::start(DisplayMode & first, DisplayMode & second, DisplayMode & third,
                        bool round_screen)
{
    return start_impl(first, second, &third, round_screen);
}

bool Application::start_impl(DisplayMode & first, DisplayMode & second, DisplayMode * third,
                             bool round_screen)
{
    if(mode_ != nullptr || first_ != nullptr || second_ != nullptr || third_ != nullptr ||
       screen_ != nullptr || display_ != nullptr) destroy();

    first_ = &first;
    second_ = &second;
    third_ = third;
    mode_ = first_;
    screen_ = lv_screen_active();
    if(screen_ == nullptr) {
        destroy();
        return false;
    }

    display_ = lv_obj_get_display(screen_);
    if(display_ == nullptr) {
        destroy();
        return false;
    }
    display_callback_registered_ =
        lv_display_add_event_cb(display_, display_deleted_callback, LV_EVENT_DELETE, this) != nullptr;
    if(!display_callback_registered_) {
        destroy();
        return false;
    }
    if(round_screen) {
        set_round_screen(screen_);
        screen_callback_registered_ =
            lv_display_add_event_cb(display_, screen_loaded_callback, LV_EVENT_SCREEN_LOADED, this) != nullptr;
        if(!screen_callback_registered_) {
            destroy();
            return false;
        }
    }
    screen_deleted_callback_registered_ =
        lv_obj_add_event_cb(screen_, screen_deleted_callback, LV_EVENT_DELETE, this) != nullptr;
    if(!screen_deleted_callback_registered_) {
        destroy();
        return false;
    }

    if(!mode_->create(screen_)) {
        destroy();
        return false;
    }
    if(!create_hit_area()) {
        destroy();
        return false;
    }
    return true;
}

bool Application::create_hit_area()
{
    if(screen_ == nullptr) return false;
    hit_area_ = lv_obj_create(screen_);
    if(hit_area_ == nullptr) return false;

    /* This invisible object gives pointer and keypad input one common event
     * path without adding visible UI chrome to either view. The firmware feeds
     * its GPIO button through button_press()/button_release() directly. */
    lv_obj_remove_style_all(hit_area_);
    lv_obj_set_pos(hit_area_, 0, 0);
    lv_obj_set_size(hit_area_, 360, 360);
    lv_obj_set_style_bg_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_outline_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(hit_area_, true);
    lv_obj_set_scrollable(hit_area_, false);
    if(lv_obj_add_event_cb(hit_area_, hit_callback, LV_EVENT_PRESSED, this) == nullptr ||
       lv_obj_add_event_cb(hit_area_, hit_callback, LV_EVENT_RELEASED, this) == nullptr) {
        lv_obj_delete(hit_area_);
        hit_area_ = nullptr;
        return false;
    }

    lv_group_t * group = lv_group_get_default();
    if(group != nullptr) {
        lv_group_add_obj(group, hit_area_);
        lv_group_focus_obj(hit_area_);
    }
    return true;
}

void Application::hit_callback(lv_event_t * event)
{
    auto * self = static_cast<Application *>(lv_event_get_user_data(event));
    if(self == nullptr) return;

    const lv_event_code_t code = lv_event_get_code(event);
    if(code == LV_EVENT_PRESSED) self->button_press(lv_tick_get());
    else if(code == LV_EVENT_RELEASED) self->button_release(lv_tick_get());
}

void Application::screen_loaded_callback(lv_event_t * event)
{
    set_round_screen(static_cast<lv_obj_t *>(lv_event_get_param(event)));
}

void Application::screen_deleted_callback(lv_event_t * event)
{
    auto * self = static_cast<Application *>(lv_event_get_user_data(event));
    if(self != nullptr && self->screen_ == lv_event_get_target_obj(event))
        self->destroy_impl(true, false);
}

void Application::display_deleted_callback(lv_event_t * event)
{
    auto * self = static_cast<Application *>(lv_event_get_user_data(event));
    if(self != nullptr) self->destroy_impl(false, true);
}

void Application::destroy()
{
    destroy_impl(true, true);
}

void Application::destroy_impl(bool unregister_display_callbacks, bool unregister_screen_callback)
{
    if(destroying_) return;
    destroying_ = true;

    if(night_mode_) set_night_mode(false);
    button_down_ = false;
    night_gesture_ = false;

    if(unregister_display_callbacks && display_ != nullptr) {
        if(display_callback_registered_)
            lv_display_remove_event_cb_with_user_data(display_, display_deleted_callback, this);
        if(screen_callback_registered_)
            lv_display_remove_event_cb_with_user_data(display_, screen_loaded_callback, this);
    }
    if(unregister_screen_callback && screen_ != nullptr && screen_deleted_callback_registered_)
        lv_obj_remove_event_cb_with_user_data(screen_, screen_deleted_callback, this);

    DisplayMode * current = mode_;
    if(current != nullptr) current->destroy();
    if(first_ != nullptr && first_ != current) first_->destroy();
    if(second_ != nullptr && second_ != current && second_ != first_) second_->destroy();
    if(third_ != nullptr && third_ != current && third_ != first_ && third_ != second_)
        third_->destroy();

    if(hit_area_ != nullptr) {
        lv_obj_delete(hit_area_);
        hit_area_ = nullptr;
    }

    mode_ = nullptr;
    first_ = nullptr;
    second_ = nullptr;
    third_ = nullptr;
    display_ = nullptr;
    screen_ = nullptr;
    screen_callback_registered_ = false;
    display_callback_registered_ = false;
    screen_deleted_callback_registered_ = false;
    destroying_ = false;
}

void Application::button_press(uint32_t now_ms)
{
    if(mode_ == nullptr || button_down_) return;
    button_down_ = true;
    button_pressed_ms_ = now_ms;
    night_gesture_ = false;
    if(night_mode_) {
        /* The wake-up press belongs only to waking the display. */
        night_gesture_ = true;
        set_night_mode(false);
    }
}

void Application::button_release(uint32_t now_ms)
{
    if(!button_down_) return;
    button_down_ = false;
    if(night_gesture_ || night_mode_) {
        night_gesture_ = false;
        return;
    }

    const uint32_t held_ms = now_ms - button_pressed_ms_;
    if(held_ms >= kNightPressMs) {
        /* update() normally enters night mode while the button is held. This
         * fallback also handles a release after a stalled main loop. */
        night_gesture_ = true;
        set_night_mode(true);
        night_gesture_ = false;
    }
    else if(held_ms >= kShortPressLimitMs) {
        switch_view();
    }
    else {
        press();
    }
}

void Application::update(uint32_t now_ms)
{
    if(mode_ == nullptr || !button_down_ || night_mode_ || night_gesture_) return;
    if(now_ms - button_pressed_ms_ < kNightPressMs) return;

    /* Keep the gesture consumed until its release, including when the user
     * keeps holding after entering night mode. */
    night_gesture_ = true;
    set_night_mode(true);
}

void Application::set_night_mode(bool night_mode)
{
    if(night_mode_ == night_mode) return;
    night_mode_ = night_mode;
    if(mode_ != nullptr) mode_->set_suspended(night_mode);
    if(night_mode_callback_ != nullptr)
        night_mode_callback_(night_mode, night_mode_context_);
    if(!night_mode && screen_ != nullptr && !destroying_) lv_obj_invalidate(screen_);
}

bool Application::switch_view()
{
    if(night_mode_ || mode_ == nullptr || first_ == nullptr || second_ == nullptr || screen_ == nullptr)
        return false;

    DisplayMode * next = first_;
    if(mode_ == first_) next = second_;
    else if(mode_ == second_) next = third_ != nullptr ? third_ : first_;
    DisplayMode * previous = mode_;
    previous->destroy();
    mode_ = next;
    if(mode_->create(screen_)) {
        if(hit_area_ != nullptr) lv_obj_move_foreground(hit_area_);
        return true;
    }

    /* Keep the application usable if a view cannot allocate its resources. */
    mode_ = previous;
    if(mode_->create(screen_) && hit_area_ != nullptr) lv_obj_move_foreground(hit_area_);
    return false;
}

void Application::press()
{
    if(!night_mode_ && mode_ != nullptr) mode_->press();
}

} /* namespace winter */
