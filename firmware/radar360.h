#ifndef RADAR360_H
#define RADAR360_H

#ifdef __cplusplus
extern "C" {
#endif

/* Called by the LVGL component's on_boot trigger, after ESPHome has created
 * its display and initialized LVGL. */
void radar360_initialize(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* RADAR360_H */
