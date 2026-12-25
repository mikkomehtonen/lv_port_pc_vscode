#include "app.h"

namespace winter {
namespace {

constexpr uint16_t kLongPressMs = 700;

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
    if(mode_ != nullptr || first_ != nullptr || second_ != nullptr ||
       screen_ != nullptr || display_ != nullptr) destroy();

    first_ = &first;
    second_ = &second;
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

    /* Use the same deliberate long-press threshold for pointer and keypad
     * input. LVGL suppresses the short click after a handled long press. */
    for(lv_indev_t * indev = lv_indev_get_next(nullptr); indev != nullptr;
        indev = lv_indev_get_next(indev)) {
        lv_indev_set_long_press_time(indev, kLongPressMs);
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

    /* This invisible object gives mouse, keyboard, and the board button one
     * common event path without adding visible UI chrome to either view. */
    lv_obj_remove_style_all(hit_area_);
    lv_obj_set_pos(hit_area_, 0, 0);
    lv_obj_set_size(hit_area_, 360, 360);
    lv_obj_set_style_bg_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_outline_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(hit_area_, true);
    lv_obj_set_scrollable(hit_area_, false);
    if(lv_obj_add_event_cb(hit_area_, hit_callback, LV_EVENT_SHORT_CLICKED, this) == nullptr ||
       lv_obj_add_event_cb(hit_area_, hit_callback, LV_EVENT_LONG_PRESSED, this) == nullptr) {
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
    if(code == LV_EVENT_LONG_PRESSED) self->switch_view();
    else if(code == LV_EVENT_SHORT_CLICKED) self->press();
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

    if(hit_area_ != nullptr) {
        lv_obj_delete(hit_area_);
        hit_area_ = nullptr;
    }

    mode_ = nullptr;
    first_ = nullptr;
    second_ = nullptr;
    display_ = nullptr;
    screen_ = nullptr;
    screen_callback_registered_ = false;
    display_callback_registered_ = false;
    screen_deleted_callback_registered_ = false;
    destroying_ = false;
}

bool Application::switch_view()
{
    if(mode_ == nullptr || first_ == nullptr || second_ == nullptr || screen_ == nullptr) return false;

    DisplayMode * next = mode_ == first_ ? second_ : first_;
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
    if(mode_ != nullptr) mode_->press();
}

} /* namespace winter */
