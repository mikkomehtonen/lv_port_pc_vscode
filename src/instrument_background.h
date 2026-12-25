#ifndef WINTER_INSTRUMENT_BACKGROUND_H
#define WINTER_INSTRUMENT_BACKGROUND_H

#include <cstddef>
#include <cstdint>

#include "instrument_scene.h"

namespace winter {

/* Read-only flash asset containing exactly 360x360 native RGB565 pixels.
 * Copy these bytes into a uint16_t background buffer before using the runtime
 * restore/drawing helpers, as snow_globe.cpp does for its background asset. */
extern const uint8_t kInstrumentBackground[kInstrumentBackgroundBytes];

} /* namespace winter */

#endif /* WINTER_INSTRUMENT_BACKGROUND_H */
