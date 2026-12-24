#ifndef WINTER_PLATFORM_H
#define WINTER_PLATFORM_H

#include <cstddef>

namespace winter {

/* Framebuffer storage is platform-specific. ESP32-S3 builds place the two
 * large RGB565 buffers in PSRAM; desktop builds use the C heap. */
void * platform_alloc(std::size_t size);
void platform_free(void * ptr);

} /* namespace winter */

#endif /* WINTER_PLATFORM_H */
