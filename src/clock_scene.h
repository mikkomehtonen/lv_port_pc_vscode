#ifndef WINTER_CLOCK_SCENE_H
#define WINTER_CLOCK_SCENE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>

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
    uint16_t drive_period = 0; /* Poses per turn for a train root. */
};

/* Pitch radius equals the tooth count. Consequently adjacent centres are one
 * pitch-radius sum apart and use the same module throughout each train. */
static constexpr ClockGearSpec kClockGearSpecs[] = {
    {170, 160, 50, -1, 0, 180}, /* main brass wheel */
    {106, 112, 30,  0, 2}, /* left steel pinion */
    {218,  96, 30,  0, 1}, /* upper bronze wheel */
    {212, 216, 20,  0, 2}, /* lower steel pinion */
    {254, 144, 30,  2, 1}, /* far-right bronze wheel */
    {236, 248, 20,  3, 0}, /* bottom brass pinion */
    {112, 232, 34, -1, 1, 238}, /* independent lower-left bronze wheel */
    {160, 268, 26,  6, 2}, /* lower-left steel pinion */
};
constexpr int32_t kClockGearCount =
    static_cast<int32_t>(sizeof(kClockGearSpecs) / sizeof(kClockGearSpecs[0]));

/* Each gear has a whole number of 15 Hz poses per revolution. The lower
 * train uses seven poses per tooth (238 and 182 per turn), the closest
 * integral mesh to its former 240-pose drive. */
constexpr auto kClockGearPeriods = [] {
    std::array<uint32_t, kClockGearCount> periods{};
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const auto & gear = kClockGearSpecs[i];
        periods[i] = gear.parent < 0 ? gear.drive_period :
            periods[gear.parent] * gear.teeth / kClockGearSpecs[gear.parent].teeth;
    }
    return periods;
}();

// Only the counter spans the entire cycle. The asset stores shorter
// strips for pixels that repeat sooner.
constexpr uint32_t kClockGearAnimationFrames = []() -> uint32_t {
    uint32_t period = 1;
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const auto & gear = kClockGearSpecs[i];
        if(gear.parent >= 0 && kClockGearPeriods[i] * kClockGearSpecs[gear.parent].teeth !=
                               kClockGearPeriods[gear.parent] * gear.teeth)
            return 0u;
        period = std::lcm(period, kClockGearPeriods[i]);
    }
    return period;
}();
static_assert(kClockGearAnimationFrames > 0, "Gear ratios must give whole pose counts");
constexpr uint32_t kClockGearAnimationTicks = kClockGearAnimationFrames * 2;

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
    uint32_t first_operation;
    uint32_t operation_count;
};

using ClockOverlayRecorder = void (*)(int32_t x, int32_t y, uint32_t rgba,
                                      void * user_data);

/* Optional output conversion and change tracking for direct frame composition.
 * The procedural asset generator leaves this null unless it is collecting the
 * cached overlay operations. */
struct ClockFrameOutput {
    bool swapped = false;
    uint8_t * changed_tiles = nullptr;
    uint64_t * changed_pixels = nullptr;
    ClockOverlayRecorder overlay_recorder = nullptr;
    void * overlay_recorder_user_data = nullptr;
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

/* Shared mechanical phases keep procedural renders and generated animation
 * frames on exactly the same gear train. */
void clock_gear_phases(int32_t * zero_angles);
void clock_gear_angles(uint32_t frame, const int32_t * zero_angles, uint32_t * angles);

/* Draw a rotated sprite with nearest-neighbour sampling. The sine table has
 * 2048 Q15 entries and angles use a 65536-unit full turn. */
void clock_draw_sprite(uint16_t * frame, const ClockSprite & sprite, int32_t center_x,
                       int32_t center_y, int32_t angle, const int16_t * sine,
                       int32_t clip_radius = kClockMovementRadius,
                       const uint8_t * damage_mask = nullptr,
                       ClockFrameOutput * output = nullptr);

/* Mark tiles whose rotated source pixel changes between two poses. The return
 * value also stays true when this sprite overlaps an already damaged tile. */
bool clock_sprite_damage(const ClockSprite & sprite, int32_t center_x, int32_t center_y,
                         int32_t old_angle, int32_t new_angle, const int16_t * sine,
                         int32_t clip_radius, uint8_t * damage_mask);

/* Draw the fixed chapter ring, Roman numerals, minute track and bezel. */
void render_clock_scene(uint16_t * pixels);

/* Draw fixed bridges, bearings, screws and ruby jewels over the moving gears.
 * An output recorder captures the exact color/alpha operations for the asset
 * generator without changing the procedural rendering result. */
void draw_clock_overlays(uint16_t * pixels, ClockFrameOutput * output = nullptr);

/* Replay cached overlay operations above the balance wheel. A damage mask can
 * limit this to the tiles being recomposed without changing compositing order. */
void clock_blit_overlays(uint16_t * frame, const ClockOverlayPixel * pixels,
                         std::size_t count, const uint32_t * operations,
                         const uint8_t * damage_mask = nullptr,
                         ClockFrameOutput * output = nullptr);

/* Return the tight bounds of one hand, including its shadow. */
lv_area_t clock_hand_area(ClockHand hand, int32_t angle, const int16_t * sine);

/* Draw one hand and return its tight dirty bounds, including its shadow. */
lv_area_t clock_draw_hand(uint16_t * frame, ClockHand hand, int32_t angle,
                          const int16_t * sine, const uint8_t * damage_mask = nullptr,
                          ClockFrameOutput * output = nullptr);

/* The central bearing is above all three hands. */
void clock_draw_hub(uint16_t * frame, const uint8_t * damage_mask = nullptr,
                    ClockFrameOutput * output = nullptr);

lv_area_t clock_hub_area();
lv_area_t clock_gear_area(int32_t index);
lv_area_t clock_balance_area();

} /* namespace winter */

#endif /* WINTER_CLOCK_SCENE_H */
