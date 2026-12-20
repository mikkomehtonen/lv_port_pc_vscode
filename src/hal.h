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

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*HAL_H*/
