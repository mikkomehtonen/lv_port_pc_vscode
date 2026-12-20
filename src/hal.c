/**
 * @file hal.c
 */

#include "hal.h"

#include <stdlib.h>

#ifdef _WIN32
#include <windows.h>
#elif defined(ESP_PLATFORM)
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#else
#include <unistd.h>
#endif

static hal_button_callback_t button_callback;
static void * button_user_data;

void hal_set_button_callback(hal_button_callback_t callback, void * user_data)
{
    button_callback = callback;
    button_user_data = user_data;
}

void hal_button_press(void)
{
    if(button_callback != NULL) button_callback(button_user_data);
}

void * hal_alloc(size_t size)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(size);
#endif
}

void hal_free(void * ptr)
{
#ifdef ESP_PLATFORM
    heap_caps_free(ptr);
#else
    free(ptr);
#endif
}

void hal_delay_ms(uint32_t ms)
{
#ifdef _WIN32
    Sleep(ms);
#elif defined(ESP_PLATFORM)
    vTaskDelay(pdMS_TO_TICKS(ms));
#else
    usleep(ms * 1000);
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

    lv_indev_t * mousewheel = lv_sdl_mousewheel_create();
    lv_indev_set_group(mousewheel, group);

    lv_indev_t * keyboard = lv_sdl_keyboard_create();
    lv_indev_set_group(keyboard, group);

    return disp;
}

#else
#error "Enable a display driver: LV_USE_SDL or LV_USE_WINDOWS (see configs/)"
#endif
