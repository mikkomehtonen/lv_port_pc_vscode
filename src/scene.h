#ifndef WINTER_SCENE_H
#define WINTER_SCENE_H

#include <cstdint>

#include "lvgl/lvgl.h"

namespace winter {

struct Color {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

inline uint16_t pack_color(Color color)
{
    uint16_t value = static_cast<uint16_t>(((color.r >> 3) << 11) |
                                           ((color.g >> 2) << 5) |
                                           (color.b >> 3));
#if defined(LV_BIG_ENDIAN_SYSTEM) && LV_BIG_ENDIAN_SYSTEM
    value = static_cast<uint16_t>((value >> 8) | (value << 8));
#endif
    return value;
}

inline Color unpack_color(uint16_t value)
{
#if defined(LV_BIG_ENDIAN_SYSTEM) && LV_BIG_ENDIAN_SYSTEM
    value = static_cast<uint16_t>((value >> 8) | (value << 8));
#endif
    const uint8_t r = static_cast<uint8_t>((value >> 11) & 0x1f);
    const uint8_t g = static_cast<uint8_t>((value >> 5) & 0x3f);
    const uint8_t b = static_cast<uint8_t>(value & 0x1f);
    return Color{static_cast<uint8_t>((r << 3) | (r >> 2)),
                 static_cast<uint8_t>((g << 2) | (g >> 4)),
                 static_cast<uint8_t>((b << 3) | (b >> 2))};
}

inline void blend_pixel(uint16_t * pixel, Color source, uint8_t alpha)
{
    if(alpha == 0) return;
    if(alpha == 255) {
        *pixel = pack_color(source);
        return;
    }

    const Color destination = unpack_color(*pixel);
    const uint32_t inverse = 255u - alpha;
    const uint32_t r = (static_cast<uint32_t>(source.r) * alpha +
                        static_cast<uint32_t>(destination.r) * inverse + 128u) >> 8;
    const uint32_t g = (static_cast<uint32_t>(source.g) * alpha +
                        static_cast<uint32_t>(destination.g) * inverse + 128u) >> 8;
    const uint32_t b = (static_cast<uint32_t>(source.b) * alpha +
                        static_cast<uint32_t>(destination.b) * inverse + 128u) >> 8;
    *pixel = pack_color(Color{static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                              static_cast<uint8_t>(b)});
}

/* Render the static part of the globe once. The returned buffer remains owned
 * by the caller and is also used to restore pixels beneath moving snow. */
void render_scene(uint16_t * pixels);

} /* namespace winter */

#endif /* WINTER_SCENE_H */
