#ifndef WINTER_INSTRUMENT_SCENE_H
#define WINTER_INSTRUMENT_SCENE_H

#include <cstddef>
#include <cstdint>

#include "scene.h"
#include "radar360_config.h"

namespace winter {

/* The instrument is a 360x360 RGB565 framebuffer. Angles use screen
 * coordinates: 0 degrees points right, 90 degrees points down, and increasing
 * angles turn clockwise. */
constexpr int kInstrumentWidth = 360;
constexpr int kInstrumentHeight = 360;
constexpr int kInstrumentCenterX = 180;
constexpr int kInstrumentCenterY = 180;
constexpr int kInstrumentGaugeStartDegrees = 150;
constexpr int kInstrumentGaugeSweepDegrees = 240;
constexpr int kInstrumentPrefillSegmentCount = 60;
constexpr int kInstrumentDecodeMaxTokS = RADAR360_DECODE_MAX_TOK_S;
constexpr int kInstrumentPrefillMaxTokS = RADAR360_PREFILL_MAX_TOK_S;
static_assert(kInstrumentDecodeMaxTokS > 0, "Decode maximum must be positive");
static_assert(kInstrumentPrefillMaxTokS > 0, "Prefill maximum must be positive");
constexpr std::size_t kInstrumentFramebufferBytes =
    static_cast<std::size_t>(kInstrumentWidth) * kInstrumentHeight * sizeof(uint16_t);
constexpr std::size_t kInstrumentBackgroundBytes = kInstrumentFramebufferBytes;

/* The baked hub has a 17-pixel radius. Restoring 20 pixels also restores its
 * small shadow after a needle has been drawn underneath it. */
constexpr int kInstrumentHubRadius = 17;
constexpr int kInstrumentHubRestoreRadius = 20;
constexpr double kInstrumentNeedleLength = 116.0;

/* Outer prefill socket geometry. The core is the visible unlit socket; the
 * glow is the larger, subtle halo region used by the runtime renderer. */
constexpr double kInstrumentSegmentCoreInnerRadius = 159.0;
constexpr double kInstrumentSegmentCoreOuterRadius = 170.0;
constexpr double kInstrumentSegmentGlowInnerRadius = 155.0;
constexpr double kInstrumentSegmentGlowOuterRadius = 175.0;

struct InstrumentRect {
    int x;
    int y;
    int width;
    int height;
};

/* Inclusive fixed dynamic regions. Width/height include both endpoints. */
constexpr InstrumentRect kInstrumentDecodeWell{108, 214, 145, 33};
constexpr InstrumentRect kInstrumentPrefillWell{124, 272, 113, 26};
constexpr int kInstrumentDecodeNumericY = 216;
constexpr int kInstrumentPrefillNumericY = 274;
constexpr uint8_t kInstrumentDecodeNumericScale = 4;
constexpr uint8_t kInstrumentPrefillNumericScale = 3;

/* A small warning lamp sits in the upper-left gap between the 100 and 200
 * marks. The baked artwork remains visible when the lamp is unlit. */
constexpr int kInstrumentThinkingLightCenterX = 91;
constexpr int kInstrumentThinkingLightCenterY = 120;
constexpr int kInstrumentThinkingLightRadius = 6;
constexpr int kInstrumentThinkingLightTextX = 106;
constexpr int kInstrumentThinkingLightTextY = 113;
constexpr uint8_t kInstrumentThinkingLightTextScale = 2;
constexpr InstrumentRect kInstrumentThinkingLightWell{78, 108, 91, 25};

/* Digital readings are not limited to the instrument scale: an out-of-scale
 * measurement is a valid reading. Only the fixed wells limit the digits, and
 * at the baked numeric scales six glyphs are the widest string that fits
 * ("9999.9" for decode at scale 4, "999999" for prefill at scale 3). Values
 * above these capacities saturate at the largest displayable reading. */
constexpr uint32_t kInstrumentDecodeMaxDisplayTenths = 99999u;
constexpr uint32_t kInstrumentPrefillMaxDisplayValue = 999999u;
static_assert((6 * 6 - 1) * kInstrumentDecodeNumericScale <= kInstrumentDecodeWell.width,
              "decode capacity digits must fit the decode well");
static_assert((6 * 6 - 1) * kInstrumentPrefillNumericScale <= kInstrumentPrefillWell.width,
              "prefill capacity digits must fit the prefill well");

/* Geometry for one of the 60 unlit outer prefill sockets. start_degrees and
 * end_degrees include the baked inter-segment gap. inner_radius/outer_radius
 * are the core radii; glow_inner_radius/glow_outer_radius describe the halo.
 * bounds includes both regions plus a small antialiasing margin. An invalid
 * index returns valid == false and zeroed geometry. */
struct InstrumentSegmentGeometry {
    InstrumentRect bounds;
    double start_degrees;
    double end_degrees;
    double inner_radius;
    double outer_radius;
    double glow_inner_radius;
    double glow_outer_radius;
    bool valid;
};

/* Render the complete static artwork into a caller-owned 360x360 pixel buffer. */
void render_instrument_scene(uint16_t * pixels);

/* Return geometry for prefill segment index 0..59. Segment zero starts at 150
 * degrees; each segment has a 4-degree pitch over the 240-degree sweep. */
InstrumentSegmentGeometry instrument_prefill_segment_geometry(uint8_t index);

/* Return the illuminated core/glow tint (rim == false) or rim tint for one
 * prefill segment. The final twelve sockets use the baked orange high zone. */
Color instrument_prefill_segment_color(uint8_t index, bool rim = false);

/* Convert a decode value to a gauge angle. The default range is 0..500 and the
 * result is 150..390 degrees; RADAR360_DECODE_MAX_TOK_S changes the maximum.
 * Values outside the range are clamped; non-finite values map to the start. */
double instrument_gauge_angle(double value);

/* Copy a rectangle from a 360x360 uint16_t RGB565 background pixel buffer to a
 * frame pixel buffer. The rectangle is clipped to the framebuffer. These APIs
 * do not allocate memory. The packed uint8_t kInstrumentBackground asset should
 * first be copied into a uint16_t background buffer, as in snow_globe.cpp. */
void instrument_restore_rect(uint16_t * frame, const uint16_t * background,
                             InstrumentRect rect);

/* Restore the circular baked hub (including its shadow) from background. */
void instrument_restore_hub(uint16_t * frame, const uint16_t * background);

/* Draw one illuminated prefill socket. intensity 0 is a no-op; 255 is fully
 * illuminated. Restore the segment's bounds from the unlit background before
 * drawing it. Indices 48..59 use the baked orange high-throughput colour;
 * earlier segments use cyan. Invalid indices are ignored. */
void instrument_draw_prefill_segment(uint16_t * frame, uint8_t index,
                                     uint8_t intensity);

/* Restore the warning-light well, then illuminate its violet lamp and THINK
 * label. Intensity 0 restores the baked, visible unlit artwork exactly. */
void instrument_draw_thinking_light(uint16_t * frame, const uint16_t * background,
                                    uint8_t intensity);

/* Draw only the illuminated lamp and label pixels, without restoring their
 * well. The speedometer uses this above a recomposited needle. */
void instrument_draw_thinking_light_overlay(uint16_t * frame, uint8_t intensity);

/* Draw a bright-orange metallic needle of length 116 for a decode value. Draw
 * numeric values first, then draw the needle and its shadow above them, and
 * restore the hub last. Values outside the range are clamped. */
void instrument_draw_needle(uint16_t * frame, double value);

/* Draw a local 5x7 bitmap string with its top-left corner at (x,y). scale is
 * the number of framebuffer pixels per font pixel. The text bounding box is
 * restored from background before drawing. Supported glyphs are A-Z, 0-9,
 * space, '.', '/', '-', '?', and lowercase t/o/k/s; other lowercase letters
 * map to uppercase. No dynamic allocation is performed. */
void draw_instrument_text(uint16_t * frame, const uint16_t * background,
                          int x, int y, const char * text, uint8_t scale,
                          Color color);

/* Return the width in pixels of a string drawn by draw_instrument_text. */
int instrument_text_width(const char * text, uint8_t scale);

/* Fixed-point decode value in tenths of tok/s. The default is 0 -> 0.0,
 * 1234 -> 123.4, 5000 -> 500.0. Values above the configured decode maximum
 * are drawn as measured readings; only kInstrumentDecodeMaxDisplayTenths
 * ("9999.9") limits the digits so they fit the well. The exact decode well is
 * restored before drawing, so shorter values leave no stale glyphs. Digits are
 * centred at x=180, start at y=216, and use 5x7 glyphs at scale 4 (maximum
 * default 500.0 width 116). The scale-2 tok/s unit is centred at y=248,
 * outside the restored well. */
void draw_instrument_decode_value(uint16_t * frame,
                                  const uint16_t * background,
                                  uint32_t value_tenths);

/* Integer prefill value in tok/s. RADAR360_PREFILL_MAX_TOK_S changes the
 * gauge maximum, but readings above it are drawn as measured values; only
 * kInstrumentPrefillMaxDisplayValue ("999999") limits the digits so they fit
 * the well. The exact prefill well is restored before drawing. Digits are
 * centred at x=180, start at y=274, and use 5x7 glyphs at scale 3 (maximum
 * default 10000 width 87). The prefill label is at y=264 and its scale-2
 * tok/s unit is at y=300. */
void draw_instrument_prefill_value(uint16_t * frame,
                                   const uint16_t * background,
                                   uint32_t integer_value);

} /* namespace winter */

#endif /* WINTER_INSTRUMENT_SCENE_H */
