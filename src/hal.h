/**
 * @file hal.h
 *
 * Simulator-owned display, input and timing setup. Shared application code
 * uses platform.h for framebuffer allocation and does not depend on this HAL.
 */

#ifndef HAL_H
#define HAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdbool.h>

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

/* Turn the simulated backlight off and pause rendering/animation timers while
 * night mode is active. Input timers remain available for the wake gesture. */
void hal_set_night_mode(lv_display_t * disp, bool night_mode);

/* Simulator main-loop timing only. ESPHome owns its own LVGL execution loop. */
void hal_delay_ms(uint32_t ms);

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*HAL_H*/
