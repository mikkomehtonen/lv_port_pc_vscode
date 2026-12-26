/**
 * @file hal.c
 */

#include "hal.h"

#if LV_USE_SDL
#include <SDL2/SDL.h>
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

void hal_delay_ms(uint32_t ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms * 1000);
#endif
}

void hal_set_night_mode(lv_display_t * disp, bool night_mode)
{
    static float saved_brightness = 1.0f;
    static bool simulator_night_mode = false;
    if(simulator_night_mode == night_mode) return;
    simulator_night_mode = night_mode;

    lv_timer_t * refresh_timer = disp != NULL ? lv_display_get_refr_timer(disp) : NULL;
    lv_timer_t * animation_timer = lv_anim_get_timer();
    if(night_mode) {
        if(refresh_timer != NULL) lv_timer_pause(refresh_timer);
        if(animation_timer != NULL) lv_timer_pause(animation_timer);
    }
    else {
        /* Reset both clocks so a long night does not become a large animation
         * catch-up or an immediate stale refresh on wake-up. */
        if(refresh_timer != NULL) {
            lv_timer_resume(refresh_timer);
            lv_timer_reset(refresh_timer);
            lv_timer_ready(refresh_timer);
        }
        if(animation_timer != NULL) {
            lv_timer_resume(animation_timer);
            lv_timer_reset(animation_timer);
        }
    }

#if LV_USE_SDL
    if(disp != NULL) {
        SDL_Window * window = lv_sdl_window_get_window(disp);
        if(window != NULL) {
            if(night_mode) {
                const float brightness = SDL_GetWindowBrightness(window);
                if(brightness > 0.0f) saved_brightness = brightness;
                SDL_SetWindowBrightness(window, 0.0f);
            }
            else {
                SDL_SetWindowBrightness(window, saved_brightness);
            }
        }
    }
#else
    (void)disp;
#endif
}

#if LV_USE_SDL && defined(HAS_X11_SHAPE)
#include <SDL2/SDL_syswm.h>
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>
#include <math.h>
#include <stdio.h>

static void make_window_round(lv_display_t * disp, int32_t hor_res, int32_t ver_res)
{
    SDL_Window * window = lv_sdl_window_get_window(disp);
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if(!SDL_GetWindowWMInfo(window, &wm_info) || wm_info.subsystem != SDL_SYSWM_X11) {
        fprintf(stderr, "Circular SDL window requires an X11 display\n");
        return;
    }

    SDL_SetWindowBordered(window, SDL_FALSE);

    XRectangle * rectangles = lv_malloc(ver_res * sizeof(*rectangles));
    if(rectangles == NULL) {
        fprintf(stderr, "Could not allocate the circular window shape\n");
        return;
    }

    const double center_x = (hor_res - 1) / 2.0;
    const double center_y = (ver_res - 1) / 2.0;
    const double radius_x = hor_res / 2.0;
    const double radius_y = ver_res / 2.0;
    for(int32_t y = 0; y < ver_res; y++) {
        double dy = (y - center_y) / radius_y;
        double dx = radius_x * sqrt(1.0 - dy * dy);
        int32_t x1 = (int32_t)ceil(center_x - dx);
        int32_t x2 = (int32_t)floor(center_x + dx);
        rectangles[y].x = x1;
        rectangles[y].y = y;
        rectangles[y].width = x2 - x1 + 1;
        rectangles[y].height = 1;
    }

    Display * xdisplay = wm_info.info.x11.display;
    Window xwindow = wm_info.info.x11.window;
    XShapeCombineRectangles(xdisplay, xwindow, ShapeBounding, 0, 0, rectangles, ver_res,
                            ShapeSet, Unsorted);
    XShapeCombineRectangles(xdisplay, xwindow, ShapeInput, 0, 0, rectangles, ver_res,
                            ShapeSet, Unsorted);
    XFlush(xdisplay);
    lv_free(rectangles);
}
#endif

#if LV_USE_WINDOWS

lv_display_t * hal_init(int32_t hor_res, int32_t ver_res)
{
    lv_display_t * disp = lv_windows_create_display(
                              L"LVGL Simulator", hor_res, ver_res,
                              100,    /*Zoom level: 100 = 100%*/
                              false,  /*allow_dpi_override*/
                              false); /*simulator_mode*/

    /* The window thread is running now, so take the lock only here */
    lv_lock();

    /* Keyboard and encoder-like input (Tab, arrows, Enter) navigate this group */
    lv_group_t * group = lv_group_create();
    lv_group_set_default(group);

    lv_windows_acquire_pointer_indev(disp);

    lv_indev_t * keypad = lv_windows_acquire_keypad_indev(disp);
    lv_indev_set_group(keypad, group);

    lv_indev_t * encoder = lv_windows_acquire_encoder_indev(disp);
    lv_indev_set_group(encoder, group);

    lv_unlock();

    return disp;
}

#elif LV_USE_SDL

/* LVGL's stock SDL keyboard driver turns each key-down into an immediate
 * press/release pair. Track held keys and preserve taps which begin and end
 * between two LVGL reads. */
static bool simulator_enter_down = false;
static bool simulator_press_pending = false;
static bool simulator_release_pending = false;

static bool simulator_is_enter_key(SDL_Keycode key)
{
    return key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE;
}

static int simulator_key_event_watch(void * userdata, SDL_Event * event)
{
    (void)userdata;
    if(event->type == SDL_KEYDOWN && !event->key.repeat &&
       simulator_is_enter_key(event->key.keysym.sym)) {
        simulator_enter_down = true;
        simulator_press_pending = true;
        simulator_release_pending = false;
    }
    else if(event->type == SDL_KEYUP && simulator_is_enter_key(event->key.keysym.sym)) {
        simulator_enter_down = false;
        simulator_release_pending = true;
    }
    return 0;
}

static void simulator_keyboard_read(lv_indev_t * indev, lv_indev_data_t * data)
{
    (void)indev;
    data->key = LV_KEY_ENTER;
    if(simulator_enter_down) {
        data->state = LV_INDEV_STATE_PRESSED;
        simulator_press_pending = false;
        simulator_release_pending = false;
    }
    else if(simulator_press_pending) {
        /* A tap has already sent its key-up event. Emit the press now and the
         * matching release on the next read. */
        data->state = LV_INDEV_STATE_PRESSED;
        simulator_press_pending = false;
    }
    else if(simulator_release_pending) {
        data->state = LV_INDEV_STATE_RELEASED;
        simulator_release_pending = false;
    }
    else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

lv_display_t * hal_init(int32_t hor_res, int32_t ver_res)
{
    lv_display_t * disp = lv_sdl_window_create(hor_res, ver_res);

#if UI_ROUND && defined(HAS_X11_SHAPE)
    make_window_round(disp, hor_res, ver_res);
#endif

    /* Keyboard and encoder-like input (Tab, arrows, Enter) navigate this group */
    lv_group_t * group = lv_group_create();
    lv_group_set_default(group);

    lv_sdl_mouse_create();
    SDL_AddEventWatch(simulator_key_event_watch, NULL);

    lv_indev_t * mousewheel = lv_sdl_mousewheel_create();
    lv_indev_set_group(mousewheel, group);

    lv_indev_t * keyboard = lv_indev_create();
    if(keyboard == NULL) {
        lv_display_delete(disp);
        return NULL;
    }
    lv_indev_set_type(keyboard, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(keyboard, simulator_keyboard_read);
    lv_indev_set_display(keyboard, disp);
    lv_indev_set_group(keyboard, group);

    return disp;
}

#else
#error "Enable a display driver: LV_USE_SDL or LV_USE_WINDOWS (see configs/)"
#endif
