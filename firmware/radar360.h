#ifndef RADAR360_H
#define RADAR360_H

#if defined(ESP_PLATFORM) && defined(__cplusplus)
namespace esphome::light { class LightState; }
namespace esphome::lvgl { class LvglComponent; }
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Select simulated or Basalt metrics before radar360_initialize(). The host
 * may be an IPv4 address or a hostname resolvable by the ESP32. */
int radar360_configure_metrics(const char * provider, const char * host,
                               unsigned int port, unsigned int poll_interval_ms,
                               unsigned int timeout_ms);

/* Called by the LVGL component's on_boot trigger, after ESPHome has created
 * its display and initialized LVGL. */
void radar360_initialize(void);

/* Connect the shared application to ESPHome's light and LVGL components. */
#if defined(ESP_PLATFORM) && defined(__cplusplus)
void radar360_set_night_mode_handler(esphome::light::LightState * backlight,
                                     esphome::lvgl::LvglComponent * lvgl_component);
#endif

/* GPIO and ESPHome loop entry points. They never block or sleep. */
void radar360_button_press(void);
void radar360_button_release(void);
void radar360_update(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* RADAR360_H */
