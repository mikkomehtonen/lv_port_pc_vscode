#ifndef WINTER_BACKGROUND_H
#define WINTER_BACKGROUND_H

#include <cstddef>
#include <cstdint>

namespace winter {

constexpr std::size_t kBackgroundWidth = 360;
constexpr std::size_t kBackgroundHeight = 360;
constexpr std::size_t kBackgroundBytes = kBackgroundWidth * kBackgroundHeight * sizeof(uint16_t);

/* A const array is placed in ESP-IDF's read-only flash data, not internal RAM. */
extern const uint8_t kBackground[kBackgroundBytes];

} /* namespace winter */

#endif /* WINTER_BACKGROUND_H */
