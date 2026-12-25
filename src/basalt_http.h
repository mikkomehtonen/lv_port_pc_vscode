#ifndef WINTER_BASALT_HTTP_H
#define WINTER_BASALT_HTTP_H

#include <atomic>
#include <cstddef>
#include <cstdint>

#ifdef ESP_PLATFORM
#include "esp_http_client.h"
#elif defined(_WIN32)
#include <windows.h>
#include <winhttp.h>
#endif

namespace winter {

struct HttpConfig {
    const char * host;
    std::uint16_t port;
    std::uint32_t timeout_ms;
};

/* A small synchronous HTTP stream. It is used only by the Basalt worker;
 * none of these functions are called by LVGL. */
struct HttpClient {
    std::uint64_t deadline_ms = 0;
    /* Optional cooperative cancellation, checked between operations and during
     * POSIX waits. The provider owns the pointed-to atomic for the worker's
     * lifetime. */
    const std::atomic<bool> * cancel = nullptr;
#ifdef ESP_PLATFORM
    esp_http_client_handle_t handle = nullptr;
#elif defined(_WIN32)
    HINTERNET session = nullptr;
    HINTERNET request = nullptr;
#else
    int fd = -1;
    bool headers_complete = false;
    bool chunked = false;
    std::uint64_t content_remaining = 0;
    char buffer[8192]{};
    std::size_t buffer_size = 0;
    std::size_t body_offset = 0;
    std::size_t pending_offset = 0;
#endif
};

/* A nonzero cycle_deadline_ms caps this request as well as the complete
 * two-request worker cycle. Each request still has its own timeout cap. */
bool http_open(HttpClient & client, const HttpConfig & config,
               const char * path, const char * accept,
               std::uint64_t cycle_deadline_ms = 0);
int http_read(HttpClient & client, char * buffer, std::size_t size);
void http_close(HttpClient & client);

std::uint64_t radar_monotonic_ms();
void radar_sleep_ms(std::uint32_t milliseconds);

} /* namespace winter */

#endif /* WINTER_BASALT_HTTP_H */
