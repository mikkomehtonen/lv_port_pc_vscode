#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

/* Include the dependencies first so changing access only affects the class
 * under test, not any LVGL declarations. */
#include "display_mode.h"
#include "scene.h"
#define private public
#include "snow_globe.h"
#undef private

namespace {

using winter::SnowGlobeMode;

static_assert(SnowGlobeMode::kCalmFlakeCount == 64, "calm population must remain unchanged");
static_assert(SnowGlobeMode::kFlakeCount == 640, "maximum storm population must remain unchanged");

constexpr int32_t kTestTicks = 30 * 60 * 5; /* 30 FPS for five minutes. */
constexpr int32_t kSampleTicks = 300;
constexpr int32_t kBinCount = 8;
constexpr int32_t kTestSnowTop = 2;
constexpr int32_t kTestSnowBottom = 358;
constexpr int32_t kTestSnowEdgeMargin = 6;

void expect(bool condition, const std::string & message)
{
    if(!condition) throw std::runtime_error(message);
}

uint32_t test_sqrt(uint32_t value)
{
    uint32_t root = static_cast<uint32_t>(std::sqrt(static_cast<double>(value)));
    while((root + 1) * (root + 1) <= value) ++root;
    while(root * root > value) --root;
    return root;
}

void validate_spawn(const SnowGlobeMode::Flake & flake, bool scattered)
{
    const int32_t x = flake.x >> 8;
    const int32_t y = flake.y >> 8;
    const int32_t radius = SnowGlobeMode::kSnowRadius - kTestSnowEdgeMargin;
    const int32_t spawn_radius = radius - kTestSnowEdgeMargin;
    const int32_t min_x = SnowGlobeMode::kSceneCenterX - spawn_radius;
    const int32_t max_x = SnowGlobeMode::kSceneCenterX + spawn_radius;
    const int32_t dx = x - SnowGlobeMode::kSceneCenterX;
    const int32_t dy = y - SnowGlobeMode::kSceneCenterY;
    const int32_t half_chord = test_sqrt(radius * radius - dx * dx);
    const int32_t upper_y = SnowGlobeMode::kSceneCenterY - half_chord;
    const int32_t lower_y = SnowGlobeMode::kSceneCenterY + half_chord;

    expect(x >= min_x && x <= max_x, "spawn x is outside the usable width");
    expect(y >= kTestSnowTop && y <= kTestSnowBottom,
           "spawn y is outside the snow bounds");
    expect((flake.x & (SnowGlobeMode::kFixedOne - 1)) == SnowGlobeMode::kFixedOne / 2,
           "spawn x lost its fixed-point offset");
    expect((flake.y & (SnowGlobeMode::kFixedOne - 1)) == SnowGlobeMode::kFixedOne / 2,
           "spawn y lost its fixed-point offset");
    expect(dx * dx + dy * dy <= radius * radius, "spawn center is outside the containment circle");
    expect(flake.vx == 0 && flake.vy == flake.fall_speed, "respawn changed calm velocity");

    if(scattered) {
        expect(y >= upper_y + flake.size && y <= lower_y - flake.size,
               "scattered spawn is outside its geometric chord");
    }
    else {
        expect(y == upper_y + flake.size, "calm spawn is not just inside the upper arc");
    }

    /* Check the actual sprite rectangle, including the asymmetric even sizes. */
    const int32_t draw_x = x - flake.size / 2;
    const int32_t draw_y = y - flake.size / 2;
    for(int32_t row = 0; row < flake.size; ++row) {
        for(int32_t column = 0; column < flake.size; ++column) {
            const int32_t px = draw_x + column;
            const int32_t py = draw_y + row;
            expect(px >= 0 && px < SnowGlobeMode::kWidth &&
                   py >= 0 && py < SnowGlobeMode::kHeight,
                   "spawn sprite leaves the framebuffer");
            const int32_t sprite_dx = px - SnowGlobeMode::kSceneCenterX;
            const int32_t sprite_dy = py - SnowGlobeMode::kSceneCenterY;
            expect(sprite_dx * sprite_dx + sprite_dy * sprite_dy <=
                   SnowGlobeMode::kSnowRadius * SnowGlobeMode::kSnowRadius,
                   "spawn sprite is clipped by the circular draw rule");
        }
    }
}

void test_respawn_geometry()
{
    SnowGlobeMode mode;
    const int32_t radius = SnowGlobeMode::kSnowRadius - kTestSnowEdgeMargin;
    const int32_t spawn_radius = radius - kTestSnowEdgeMargin;
    const int32_t min_x = SnowGlobeMode::kSceneCenterX - spawn_radius;
    const int32_t max_x = SnowGlobeMode::kSceneCenterX + spawn_radius;

    for(int scattered = 0; scattered <= 1; ++scattered) {
        for(int32_t size = 1; size <= 5; ++size) {
            SnowGlobeMode::Flake flake{};
            flake.size = static_cast<uint8_t>(size);
            flake.fall_speed = 100 + size;
            mode.random_state_ = 0x6d2b79f5u ^ (static_cast<uint32_t>(scattered) << 16) ^
                                 static_cast<uint32_t>(size);
            int32_t observed_min = max_x;
            int32_t observed_max = min_x;
            for(int sample = 0; sample < 10000; ++sample) {
                mode.respawn(flake, scattered != 0);
                validate_spawn(flake, scattered != 0);
                const int32_t x = flake.x >> 8;
                observed_min = std::min(observed_min, x);
                observed_max = std::max(observed_max, x);
            }
            expect(observed_min == min_x, "left circular edge case was not generated");
            expect(observed_max == max_x, "right circular edge case was not generated");
        }
    }
}

struct Distribution {
    int32_t min_x = SnowGlobeMode::kWidth;
    int32_t max_x = 0;
    int32_t left = 0;
    int32_t middle = 0;
    int32_t right = 0;
    int32_t total = 0;
    std::array<int32_t, kBinCount> bins{};

    void add(const Distribution & other)
    {
        min_x = std::min(min_x, other.min_x);
        max_x = std::max(max_x, other.max_x);
        left += other.left;
        middle += other.middle;
        right += other.right;
        total += other.total;
        for(size_t i = 0; i < bins.size(); ++i) bins[i] += other.bins[i];
    }
};

Distribution sample(const SnowGlobeMode & mode)
{
    Distribution result;
    const int32_t radius = SnowGlobeMode::kSnowRadius - kTestSnowEdgeMargin;
    const int32_t min_x = SnowGlobeMode::kSceneCenterX - radius;
    const int32_t max_x = SnowGlobeMode::kSceneCenterX + radius;
    const int32_t width = max_x - min_x + 1;
    for(int32_t i = 0; i < SnowGlobeMode::kCalmFlakeCount; ++i) {
        const int32_t x = mode.flakes_[i].x >> 8;
        result.min_x = std::min(result.min_x, x);
        result.max_x = std::max(result.max_x, x);
        if(x < SnowGlobeMode::kSceneCenterX - radius / 3) ++result.left;
        else if(x > SnowGlobeMode::kSceneCenterX + radius / 3) ++result.right;
        else ++result.middle;
        const int32_t bin = std::min(kBinCount - 1, (x - min_x) * kBinCount / width);
        ++result.bins[bin];
        ++result.total;
    }
    return result;
}

void print_distribution(const char * label, const Distribution & distribution)
{
    std::cout << label << ": x=" << distribution.min_x << ".." << distribution.max_x
              << " L/C/R=" << distribution.left << '/' << distribution.middle << '/'
              << distribution.right << " bins=";
    for(const int32_t count : distribution.bins) std::cout << count << ',';
    std::cout << '\n';
}

void validate_distribution(const Distribution & distribution)
{
    expect(distribution.total > 0, "distribution has no samples");
    expect(distribution.min_x <= SnowGlobeMode::kSceneCenterX - 150,
           "steady-state snow does not reach the left side");
    expect(distribution.max_x >= SnowGlobeMode::kSceneCenterX + 150,
           "steady-state snow does not reach the right side");
    expect(distribution.left * 10 >= distribution.total,
           "steady-state snow is concentrated away from the left side");
    expect(distribution.right * 10 >= distribution.total,
           "steady-state snow is concentrated away from the right side");
    expect(distribution.middle * 5 < distribution.total * 4,
           "steady-state snow remains centrally concentrated");
    for(const int32_t count : distribution.bins) {
        expect(count > 0, "steady-state snow left a horizontal region empty");
    }
}

Distribution simulate(SnowGlobeMode & mode, int32_t ticks, Distribution & averaged)
{
    for(int32_t tick = 0; tick < ticks; ++tick) {
        mode.update_flakes();
        if(tick >= ticks - kSampleTicks) averaged.add(sample(mode));
    }
    return sample(mode);
}

void test_five_minute_calm_and_storm_return()
{
    SnowGlobeMode calm;
    calm.initialize_flakes();
    const Distribution initial = sample(calm);
    print_distribution("calm initial", initial);
    Distribution calm_average;
    const Distribution calm_steady = simulate(calm, kTestTicks, calm_average);
    print_distribution("calm steady", calm_steady);
    print_distribution("calm 300-tick average", calm_average);
    validate_distribution(calm_average);

    SnowGlobeMode storm;
    storm.initialize_flakes();
    for(int32_t tick = 0; tick < 1000; ++tick) storm.update_flakes();
    storm.press();
    for(int32_t tick = 0; tick < SnowGlobeMode::kStormDuration; ++tick) storm.update_flakes();
    storm.update_flakes(); /* Apply the final calm opacity transition. */
    expect(storm.storm_remaining_ == 0, "storm did not return to calm");
    Distribution storm_average;
    const Distribution storm_steady = simulate(storm, kTestTicks, storm_average);
    print_distribution("storm-to-calm steady", storm_steady);
    print_distribution("storm-to-calm 300-tick average", storm_average);
    validate_distribution(storm_average);
}

} /* namespace */

int main()
{
    try {
        test_respawn_geometry();
        test_five_minute_calm_and_storm_return();
        std::cout << "snow globe tests passed\n";
        return 0;
    }
    catch(const std::exception & error) {
        std::cerr << "snow globe test failed: " << error.what() << '\n';
        return 1;
    }
}
