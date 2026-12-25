#ifndef RADAR360_H
#define RADAR360_H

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

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* RADAR360_H */
