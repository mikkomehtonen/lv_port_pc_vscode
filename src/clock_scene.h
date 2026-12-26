#ifndef WINTER_CLOCK_SCENE_H
#define WINTER_CLOCK_SCENE_H

#include <cstddef>
#include <cstdint>

#include "scene.h"

namespace winter {

constexpr int32_t kClockWidth = 360;
constexpr int32_t kClockHeight = 360;
constexpr int32_t kClockCenterX = 180;
constexpr int32_t kClockCenterY = 180;
constexpr int32_t kClockMovementRadius = 128;
constexpr int32_t kClockAngleBits = 16;
constexpr uint32_t kClockFullTurn = 1u << kClockAngleBits;
constexpr int32_t kClockSineCount = 2048;

/* Runtime redraws are clipped to these small, disjoint tiles. The mask is one
 * byte per tile; it is metadata, not another framebuffer. */
constexpr int32_t kClockDamageCellSize = 4;
constexpr int32_t kClockDamageColumns = kClockWidth / kClockDamageCellSize;
constexpr int32_t kClockDamageRows = kClockHeight / kClockDamageCellSize;
constexpr int32_t kClockDamageTileCount = kClockDamageColumns * kClockDamageRows;

struct ClockGearSpec {
    int16_t x;
    int16_t y;
    uint8_t teeth;
    int8_t parent;
    uint8_t finish;
};

/* Pitch radius equals the tooth count. Consequently adjacent centres are one
 * pitch-radius sum apart and use the same module throughout each train. */
static constexpr ClockGearSpec kClockGearSpecs[] = {
    {170, 160, 50, -1, 0}, /* main brass wheel */
    {106, 112, 30,  0, 2}, /* left steel pinion */
    {218,  96, 30,  0, 1}, /* upper bronze wheel */
    {212, 216, 20,  0, 2}, /* lower steel pinion */
    {254, 144, 30,  2, 1}, /* far-right bronze wheel */
    {236, 248, 20,  3, 0}, /* bottom brass pinion */
    {112, 232, 34, -1, 1}, /* independent lower-left bronze wheel */
    {160, 268, 26,  6, 2}, /* lower-left steel pinion */
};
constexpr int32_t kClockGearCount =
    static_cast<int32_t>(sizeof(kClockGearSpecs) / sizeof(kClockGearSpecs[0]));
constexpr int32_t kClockBalanceX = 274;
constexpr int32_t kClockBalanceY = 202;
constexpr int32_t kClockBalanceRadius = 28;

struct ClockSprite {
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t center = 0;
    const uint32_t * pixels = nullptr;
};

struct ClockOverlayPixel {
    int16_t x;
    int16_t y;
    uint16_t color;
};

enum class ClockHand : uint8_t {
    Hour,
    Minute,
    Second,
};

/* Number of bytes needed by all gear sprites and the balance wheel. */
std::size_t clock_sprite_storage_bytes();

/* Build all rotating artwork into caller-owned storage. No allocation is done. */
bool clock_build_sprites(uint32_t * storage, ClockSprite * gears, ClockSprite * balance);

/* Draw a rotated sprite with nearest-neighbour sampling. The sine table has
 * 2048 Q15 entries and angles use a 65536-unit full turn. */
void clock_draw_sprite(uint16_t * frame, const ClockSprite & sprite, int32_t center_x,
                       int32_t center_y, int32_t angle, const int16_t * sine,
                       int32_t clip_radius = kClockMovementRadius,
                       const uint8_t * damage_mask = nullptr);

/* Mark tiles whose rotated source pixel changes between two poses. The return
 * value also stays true when this sprite overlaps an already damaged tile. */
bool clock_sprite_damage(const ClockSprite & sprite, int32_t center_x, int32_t center_y,
                         int32_t old_angle, int32_t new_angle, const int16_t * sine,
                         int32_t clip_radius, uint8_t * damage_mask);

/* Draw the fixed chapter ring, Roman numerals, minute track and bezel. */
void render_clock_scene(uint16_t * pixels);

/* Draw fixed bridges, bearings, screws and ruby jewels over the moving gears. */
void draw_clock_overlays(uint16_t * pixels);

/* Return the tight bounds of one hand, including its shadow. */
lv_area_t clock_hand_area(ClockHand hand, int32_t angle, const int16_t * sine);

/* Draw one hand and return its tight dirty bounds, including its shadow. */
lv_area_t clock_draw_hand(uint16_t * frame, ClockHand hand, int32_t angle,
                          const int16_t * sine, const uint8_t * damage_mask = nullptr);

/* The central bearing is above all three hands. */
void clock_draw_hub(uint16_t * frame, const uint8_t * damage_mask = nullptr);

lv_area_t clock_hub_area();
lv_area_t clock_gear_area(int32_t index);
lv_area_t clock_balance_area();

} /* namespace winter */

#endif /* WINTER_CLOCK_SCENE_H */
