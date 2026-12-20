/**
 * @file hal.h
 *
 * Creates the simulator's display and input devices using SDL or LVGL's
 * Win32 driver, whichever the configuration enables.
 */

#ifndef HAL_H
#define HAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

#include "lvgl/lvgl.h"

/* Defaults for the 2.1-inch circular display. The LVGL Editor can override
 * these values in lv_conf.h. */
#ifndef UI_HOR_RES
#define UI_HOR_RES 360
#endif
#ifndef UI_VER_RES
#define UI_VER_RES 360
#endif
#ifndef UI_ROUND
#define UI_ROUND 1
#endif

/**
 * Create the window and the mouse, mouse wheel and keyboard input devices.
 * @param hor_res   horizontal resolution in pixels
 * @param ver_res   vertical resolution in pixels
 * @return          the created display
 */
lv_display_t * hal_init(int32_t hor_res, int32_t ver_res);

/* Platform-owned memory and timing used by the shared application. Embedded
 * ports can place the globe's large frame buffers in PSRAM here. */
void * hal_alloc(size_t size);
void hal_free(void * ptr);
void hal_delay_ms(uint32_t ms);

/* Board ports can forward a physical button from their input task. The
 * callback is registered by the application and runs in the LVGL thread. */
typedef void (*hal_button_callback_t)(void * user_data);
void hal_set_button_callback(hal_button_callback_t callback, void * user_data);
void hal_button_press(void);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*HAL_H*/
