#include "snow_globe.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "platform.h"

#ifdef ESP_PLATFORM
#include "background.h"
#endif

namespace winter {
namespace {

constexpr int32_t kBytesPerPixel = 2;
constexpr int32_t kFrameBytes = 360 * 360 * kBytesPerPixel;
constexpr int32_t kSnowTop = 2;
constexpr int32_t kSnowBottom = 358;
/* Leave room for the largest sprite as well as the particle center. */
constexpr int32_t kSnowEdgeMargin = 6;

uint32_t integer_sqrt(uint32_t value)
{
    uint32_t low = 0;
    uint32_t high = 1024;
    while(low + 1 < high) {
        const uint32_t middle = low + (high - low) / 2;
        if(middle * middle <= value) low = middle;
        else high = middle;
    }
    return low;
}

bool areas_near(const lv_area_t & a, const lv_area_t & b)
{
    constexpr int32_t padding = 2;
    return a.x1 <= b.x2 + padding && b.x1 <= a.x2 + padding &&
           a.y1 <= b.y2 + padding && b.y1 <= a.y2 + padding;
}

lv_area_t joined_area(const lv_area_t & a, const lv_area_t & b)
{
    return lv_area_t{std::min(a.x1, b.x1), std::min(a.y1, b.y1),
                     std::max(a.x2, b.x2), std::max(a.y2, b.y2)};
}

int32_t area_size(const lv_area_t & area)
{
    return (area.x2 - area.x1 + 1) * (area.y2 - area.y1 + 1);
}

} /* namespace */

SnowGlobeMode::~SnowGlobeMode()
{
    if(timer_ != nullptr) lv_timer_delete(timer_);
    if(hit_area_ != nullptr) lv_obj_delete(hit_area_);
    if(image_ != nullptr) lv_obj_delete(image_);
    platform_free(background_);
    platform_free(frame_);
}

bool SnowGlobeMode::create(lv_obj_t * parent)
{
    if(created_) return true;
    parent_ = parent;
    if(!initialize_scene()) return false;

    image_ = lv_image_create(parent_);
    if(image_ == nullptr) return false;
    lv_obj_set_pos(image_, 0, 0);
    lv_obj_set_size(image_, kWidth, kHeight);
    lv_obj_set_clickable(image_, false);

    image_descriptor_.header.magic = LV_IMAGE_HEADER_MAGIC;
    image_descriptor_.header.cf = LV_COLOR_FORMAT_RGB565;
    image_descriptor_.header.flags = 0;
    image_descriptor_.header.w = kWidth;
    image_descriptor_.header.h = kHeight;
    image_descriptor_.header.stride = kWidth * kBytesPerPixel;
    image_descriptor_.data_size = kFrameBytes;
    image_descriptor_.data = reinterpret_cast<const uint8_t *>(frame_);
    image_descriptor_.reserved = nullptr;
    image_descriptor_.reserved_2 = nullptr;
    lv_image_set_src(image_, &image_descriptor_);

    /* This object is intentionally invisible. It gives a short mouse press,
     * keyboard button, or board button the same storm trigger without UI chrome. */
    hit_area_ = lv_obj_create(parent_);
    if(hit_area_ == nullptr) return false;
    lv_obj_remove_style_all(hit_area_);
    lv_obj_set_pos(hit_area_, 0, 0);
    lv_obj_set_size(hit_area_, kWidth, kHeight);
    lv_obj_set_style_bg_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_outline_opa(hit_area_, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(hit_area_, true);
    lv_obj_set_scrollable(hit_area_, false);
    lv_obj_add_event_cb(hit_area_, hit_callback, LV_EVENT_SHORT_CLICKED, this);
    lv_obj_add_event_cb(hit_area_, hit_callback, LV_EVENT_KEY, this);

    /* HAL creates the input group. Focusing the invisible object lets a
     * physical keypad/button (or the simulator's Enter/Space keys) use the
     * same path without putting a visible button in the illustration. */
    lv_group_t * group = lv_group_get_default();
    if(group != nullptr) {
        lv_group_add_obj(group, hit_area_);
        lv_group_focus_obj(hit_area_);
    }

    timer_ = lv_timer_create(timer_callback, 1000 / 30, this);
    if(timer_ == nullptr) return false;
    created_ = true;
    lv_timer_ready(timer_);
    return true;
}

bool SnowGlobeMode::initialize_scene()
{
    background_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    frame_ = static_cast<uint16_t *>(platform_alloc(kFrameBytes));
    if(background_ == nullptr || frame_ == nullptr) {
        platform_free(background_);
        platform_free(frame_);
        background_ = nullptr;
        frame_ = nullptr;
        return false;
    }

#ifdef ESP_PLATFORM
    static_assert(kFrameBytes == static_cast<int32_t>(kBackgroundBytes),
                  "Framebuffer and background asset sizes must match");
    std::memcpy(background_, kBackground, kBackgroundBytes);
#else
    render_scene(background_);
#endif
    std::memcpy(frame_, background_, kFrameBytes);
    initialize_masks();
    initialize_flakes();
    for(const Flake & flake : flakes_) {
        if(flake.opacity != 0) draw_flake(flake);
    }
    return true;
}

void SnowGlobeMode::initialize_masks()
{
    for(int size = 1; size <= 5; ++size) {
        const double center = (size - 1) * 0.5;
        const double radius = size * 0.5;
        for(int y = 0; y < size; ++y) {
            for(int x = 0; x < size; ++x) {
                const double distance = std::hypot(x - center, y - center);
                const double coverage = std::max(0.0, std::min(1.0, radius + 0.5 - distance));
                masks_[size][y * size + x] = static_cast<uint8_t>(coverage * 255.0);
            }
        }
    }
}

uint32_t SnowGlobeMode::random()
{
    random_state_ ^= random_state_ << 13;
    random_state_ ^= random_state_ >> 17;
    random_state_ ^= random_state_ << 5;
    return random_state_;
}

int16_t SnowGlobeMode::sine(int32_t index) const
{
    return sine_[index & 255];
}

void SnowGlobeMode::initialize_flakes()
{
    /* Precompute the smoothstep decay once. Besides avoiding a 64-bit division
     * in every animation tick, this keeps the integer curve monotonic. */
    const int64_t duration_cubed = static_cast<int64_t>(kStormDuration) * kStormDuration * kStormDuration;
    for(int32_t remaining = 0; remaining <= kStormDuration; ++remaining) {
        const int64_t numerator = static_cast<int64_t>(remaining) * remaining *
                                  (3 * kStormDuration - 2 * remaining) * kFixedOne;
        storm_curve_[remaining] = static_cast<int16_t>(numerator / duration_cubed);
    }

    for(int32_t i = 0; i < 256; ++i) {
        sine_[i] = static_cast<int16_t>(std::sin(i * 2.0 * 3.14159265358979323846 / 256.0) * 256.0);
    }

    const Color palette[] = {
        Color{244, 248, 241}, Color{213, 232, 239}, Color{184, 216, 232}, Color{255, 239, 201}};
    for(int32_t i = 0; i < kFlakeCount; ++i) {
        Flake & flake = flakes_[i];
        /* Keep the original 64-flake calm population and its appearance. The
         * additional storage repeats the same size/depth distribution for a
         * varied, dense storm without changing the calm scene. */
        const int32_t style_index = i < kCalmFlakeCount ?
                                    i : (i - kCalmFlakeCount) % kCalmFlakeCount;
        if(style_index < 24) {
            flake.size = 1;
            flake.depth = 0;
            flake.alpha = 75 + random() % 45;
            flake.fall_speed = 68 + random() % 30;
        }
        else if(style_index < 44) {
            flake.size = 2;
            flake.depth = 1;
            flake.alpha = 125 + random() % 55;
            flake.fall_speed = 108 + random() % 42;
        }
        else if(style_index < 58) {
            flake.size = 3;
            flake.depth = 2;
            flake.alpha = 175 + random() % 55;
            flake.fall_speed = 154 + random() % 48;
        }
        else {
            flake.size = 4 + random() % 2;
            flake.depth = 3;
            flake.alpha = 215 + random() % 41;
            flake.fall_speed = 205 + random() % 55;
        }
        flake.phase = random() & 255;
        flake.sway = 8 + flake.depth * 5 + random() % 9;
        flake.color = pack_color(palette[random() % (sizeof(palette) / sizeof(palette[0]))]);
        flake.turbulence_rate = 1 + flake.phase % 5;
        flake.birth = i < kCalmFlakeCount ? 0 :
                      (i - kCalmFlakeCount) * 12 / (kFlakeCount - kCalmFlakeCount);
        flake.retire = i < kCalmFlakeCount ? 0 :
                       8 + (i - kCalmFlakeCount) * 67 / (kFlakeCount - kCalmFlakeCount);
        flake.opacity = i < kCalmFlakeCount ? 255 : 0;
        flake.previous_opacity = flake.opacity;

        bool positioned = false;
        for(int attempt = 0; attempt < 32 && !positioned; ++attempt) {
            const int32_t x = 4 + random() % 352;
            const int32_t y = 4 + random() % 348;
            const int32_t dx = x - kSceneCenterX;
            const int32_t dy = y - kSceneCenterY;
            if(dx * dx + dy * dy <= (kSnowRadius - kSnowEdgeMargin) * (kSnowRadius - kSnowEdgeMargin)) {
                flake.x = x * kFixedOne + kFixedOne / 2;
                flake.y = y * kFixedOne + kFixedOne / 2;
                positioned = true;
            }
        }
        if(!positioned) {
            flake.x = kSceneCenterX * kFixedOne;
            flake.y = 42 * kFixedOne;
        }
        flake.vx = 0;
        flake.vy = flake.fall_speed;
        flake.draw_x = static_cast<int16_t>((flake.x >> 8) - flake.size / 2);
        flake.draw_y = static_cast<int16_t>((flake.y >> 8) - flake.size / 2);
        flake.previous_x = flake.draw_x;
        flake.previous_y = flake.draw_y;
    }
}

void SnowGlobeMode::respawn(Flake & flake, bool scattered)
{
    /* Sample x uniformly over the usable upper-arc width. The extra inset
     * keeps both the particle center and its sprite away from the clip edge,
     * and avoids spawning at the equator where the upper arc meets the side. */
    const int32_t radius = kSnowRadius - kSnowEdgeMargin;
    const int32_t spawn_radius = radius - kSnowEdgeMargin;
    const int32_t min_x = kSceneCenterX - spawn_radius;
    const int32_t max_x = kSceneCenterX + spawn_radius;
    const int32_t x = min_x + random() % (max_x - min_x + 1);
    const int32_t dx = x - kSceneCenterX;
    const int32_t half_chord = integer_sqrt(radius * radius - dx * dx);
    const int32_t upper_y = kSceneCenterY - half_chord;

    /* Moving down from the upper boundary puts the whole sprite just inside
     * the circle. Floor-based integer_sqrt also rounds the boundary inward. */
    int32_t y = upper_y + flake.size;
    if(scattered) {
        /* Storm handoff still scatters flakes through the globe, but uses the
         * same geometric chord instead of rejection sampling. */
        const int32_t first_y = upper_y + flake.size;
        const int32_t last_y = kSceneCenterY + half_chord - flake.size;
        y = first_y + random() % (last_y - first_y + 1);
    }

    flake.x = x * kFixedOne + kFixedOne / 2;
    flake.y = y * kFixedOne + kFixedOne / 2;
    flake.vx = 0;
    flake.vy = flake.fall_speed;
    flake.phase = random() & 255;
    flake.turbulence_rate = 1 + flake.phase % 5;
}

int32_t SnowGlobeMode::storm_strength() const
{
    if(storm_remaining_ <= 0) return 0;

    /* Smoothstep gives a 10 second storm a gentle start and, most importantly,
     * a zero-turbulence transition at the end. A repeated press can
     * leave up to 12 seconds remaining, but never makes the strength exceed
     * the original storm's strength. */
    const int32_t remaining = std::min(storm_remaining_, kStormDuration);
    return storm_curve_[remaining];
}

int32_t SnowGlobeMode::storm_opacity(int32_t index) const
{
    if(index < kCalmFlakeCount) return 255;
    if(storm_remaining_ <= 0) return 0;

    const Flake & flake = flakes_[index];
    /* Extra flakes appear in a short staggered burst, then each fades over a
     * different part of the final 2.5 seconds. This avoids a visible population
     * switch when the storm returns to its original 64 calm flakes. */
    int32_t opacity = (storm_age_ - flake.birth) * 255 / 6;
    opacity = std::max<int32_t>(0, std::min<int32_t>(255, opacity));
    if(flake.retire > 0 && storm_remaining_ < flake.retire) {
        opacity = std::min(opacity, storm_remaining_ * 255 / flake.retire);
    }
    return opacity;
}

void SnowGlobeMode::launch_from_bottom(Flake & flake)
{
    int32_t x = kSceneCenterX;
    int32_t y = kSnowBottom - 8;
    for(int attempt = 0; attempt < 32; ++attempt) {
        const int32_t candidate_x = 20 + random() % 320;
        const int32_t candidate_y = 300 + random() % 48;
        const int32_t dx = candidate_x - kSceneCenterX;
        const int32_t dy = candidate_y - kSceneCenterY;
        if(dx * dx + dy * dy <= (kSnowRadius - kSnowEdgeMargin) * (kSnowRadius - kSnowEdgeMargin)) {
            x = candidate_x;
            y = candidate_y;
            break;
        }
    }
    flake.x = x * kFixedOne + kFixedOne / 2;
    flake.y = y * kFixedOne + kFixedOne / 2;
    flake.vx = (static_cast<int32_t>(random() % 257) - 128) * 3;
    flake.vy = -(160 + static_cast<int32_t>(random() % 321) + flake.depth * 35);
    flake.phase = random() & 255;
    flake.turbulence_rate = 1 + flake.phase % 5;
}

void SnowGlobeMode::update_flakes()
{
    const int32_t wind = (sine((tick_count_ >> 2) & 255) * 18) >> 8;
    const int32_t strength = storm_strength();
    const int32_t center_x = kSceneCenterX * kFixedOne;
    const int32_t center_y = kSceneCenterY * kFixedOne;
    const int32_t limit = kSnowRadius - kSnowEdgeMargin;
    const int32_t tick = static_cast<int32_t>(tick_count_);

    for(int32_t i = 0; i < kFlakeCount; ++i) {
        Flake & flake = flakes_[i];
        flake.previous_x = flake.draw_x;
        flake.previous_y = flake.draw_y;
        flake.previous_opacity = flake.opacity;
        flake.opacity = storm_opacity(i);

        int32_t target_vx = wind + ((sine(tick + flake.phase) * flake.sway) >> 8);
        int32_t target_vy = flake.fall_speed;
        if(strength > 0) {
            /* Suspend the snow while the storm is strong, then restore gravity
             * smoothly as the turbulence fades. */
            target_vy = (flake.fall_speed * (kFixedOne - strength)) >> 8;
            const int32_t dx = (flake.x - center_x) >> 8;
            const int32_t dy = (flake.y - center_y) >> 8;
            const int32_t rate = flake.turbulence_rate;
            const int32_t phase = flake.phase;
            const int32_t distance_squared = dx * dx + dy * dy;
            int32_t edge_distance = 48;
            if(distance_squared > (limit - 48) * (limit - 48)) {
                const int32_t distance = integer_sqrt(static_cast<uint32_t>(distance_squared));
                edge_distance = std::max<int32_t>(0, limit - distance);
            }

            /* Each flake has its own frequencies, phases and depth-dependent
             * response. The position-dependent flow changes with those phases,
             * so this is turbulent motion rather than one rigid rotation. */
            const int32_t gust_x = (sine(tick * rate + phase) * (150 + flake.depth * 55)) >> 8;
            const int32_t gust_y = (sine(tick * (rate + 2) + phase + 73) *
                                    (190 + flake.depth * 65)) >> 8;
            const int32_t cross_x = (sine((tick >> 1) + phase + 117) * 130) >> 8;
            const int32_t cross_y = (sine((tick >> 1) + phase + 181) * 160) >> 8;
            const int32_t flow_x = (sine((tick >> 2) + phase + 32) *
                                    (6 + flake.depth * 3)) >> 8;
            const int32_t flow_y = (sine((tick >> 2) + phase + 160) *
                                    (6 + flake.depth * 3)) >> 8;
            target_vx += ((gust_x + cross_x) * strength) >> 8;
            target_vy += ((gust_y + cross_y) * strength) >> 8;
            target_vx += (dx * flow_x * strength) >> 10;
            target_vy += (dy * flow_y * strength) >> 10;
            /* A coherent tangential flow makes the whole globe feel shaken,
             * while the independent gusts above keep individual flakes loose. */
            target_vx -= (dy * 3 * strength) >> 8;
            target_vy += (dx * 3 * strength) >> 8;
            target_vy -= (dy * strength) >> 8;

            /* A soft radial return near the rim prevents the vortex from
             * collecting every flake in a bright ring at the boundary. */
            if(edge_distance < 48) {
                const int32_t inward = (48 - edge_distance) * strength;
                target_vx -= (dx * inward) >> 11;
                target_vy -= (dy * inward) >> 11;
            }
        }

        const int32_t response = strength > 0 ? 3 : 2;
        flake.vx += (target_vx - flake.vx) >> response;
        flake.vy += (target_vy - flake.vy) >> response;
        flake.vx = std::max<int32_t>(-1024, std::min<int32_t>(1024, flake.vx));
        flake.vy = std::max<int32_t>(-1024, std::min<int32_t>(1024, flake.vy));
        flake.x += flake.vx;
        flake.y += flake.vy;

        int32_t pixel_x = flake.x >> 8;
        int32_t pixel_y = flake.y >> 8;
        int32_t dx = pixel_x - kSceneCenterX;
        int32_t dy = pixel_y - kSceneCenterY;
        const bool outside = dx * dx + dy * dy > limit * limit ||
                             pixel_y < kSnowTop || pixel_y > kSnowBottom;
        if(outside) {
            if(strength < 24) {
                /* Calm weather recycles at the top. During the storm handoff,
                 * scatter recycled flakes so a dense group does not form a clump. */
                respawn(flake, storm_remaining_ > 0);
            }
            else {
                dx = pixel_x - kSceneCenterX;
                dy = pixel_y - kSceneCenterY;
                const uint32_t distance_squared = dx * dx + dy * dy;
                if(distance_squared > static_cast<uint32_t>(limit * limit)) {
                    const uint32_t distance = integer_sqrt(distance_squared);
                    if(distance > 0) {
                        const int32_t scale = (limit * kFixedOne) / static_cast<int32_t>(distance);
                        flake.x = center_x + (((flake.x - center_x) * scale) >> 8);
                        flake.y = center_y + (((flake.y - center_y) * scale) >> 8);
                    }
                    flake.vx = (-flake.vx) >> 1;
                    flake.vy = (-flake.vy) >> 1;
                    flake.vx += (static_cast<int32_t>(random() % 65) - 32) * (strength >> 8);
                }

                pixel_x = flake.x >> 8;
                pixel_y = flake.y >> 8;
                if(pixel_y < kSnowTop) {
                    flake.y = kSnowTop * kFixedOne;
                    if(flake.vy < 0) {
                        const int32_t bounce = (160 + static_cast<int32_t>(random() % 320)) * strength >> 8;
                        flake.vy = std::max<int32_t>(64, bounce);
                        flake.vx += (static_cast<int32_t>(random() % 129) - 64) * (strength >> 8);
                    }
                }
                else if(pixel_y > kSnowBottom) {
                    flake.y = kSnowBottom * kFixedOne;
                    if(flake.vy > 0) {
                        /* Snow hitting the bottom is lifted again with a new
                         * direction, providing continuing bottom-up motion. */
                        const int32_t lift = (160 + static_cast<int32_t>(random() % 240)) * strength >> 8;
                        flake.vy = -std::max<int32_t>(64, lift);
                        flake.vx += (static_cast<int32_t>(random() % 129) - 64) * (strength >> 8);
                    }
                }
            }
        }
        flake.vx = std::max<int32_t>(-1024, std::min<int32_t>(1024, flake.vx));
        flake.vy = std::max<int32_t>(-1024, std::min<int32_t>(1024, flake.vy));
        flake.draw_x = static_cast<int16_t>((flake.x >> 8) - flake.size / 2);
        flake.draw_y = static_cast<int16_t>((flake.y >> 8) - flake.size / 2);
    }
    ++tick_count_;
    if(storm_remaining_ > 0) {
        if(storm_age_ < 64) ++storm_age_;
        --storm_remaining_;
        if(storm_remaining_ == 0) storm_age_ = 0;
    }
}

bool SnowGlobeMode::flake_position_changed(const Flake & flake) const
{
    return flake.previous_x != flake.draw_x || flake.previous_y != flake.draw_y;
}

void SnowGlobeMode::restore_flake(const Flake & flake, int16_t x, int16_t y)
{
    for(int row = 0; row < flake.size; ++row) {
        const int32_t py = y + row;
        if(py < 0 || py >= kHeight) continue;
        for(int column = 0; column < flake.size; ++column) {
            const int32_t px = x + column;
            if(px < 0 || px >= kWidth) continue;
            frame_[py * kWidth + px] = background_[py * kWidth + px];
        }
    }
}

void SnowGlobeMode::draw_flake(const Flake & flake)
{
    if(flake.opacity == 0) return;
    const Color tint = unpack_color(flake.color);
    const uint8_t alpha_scale = static_cast<uint8_t>((flake.alpha * flake.opacity + 127) / 255);
    for(int row = 0; row < flake.size; ++row) {
        const int32_t py = flake.draw_y + row;
        if(py < 0 || py >= kHeight) continue;
        for(int column = 0; column < flake.size; ++column) {
            const int32_t px = flake.draw_x + column;
            if(px < 0 || px >= kWidth) continue;
            const int32_t dx = px - kSceneCenterX;
            const int32_t dy = py - kSceneCenterY;
            if(dx * dx + dy * dy > kSnowRadius * kSnowRadius) continue;
            const uint8_t mask = masks_[flake.size][row * flake.size + column];
            const uint8_t alpha = static_cast<uint8_t>((mask * alpha_scale) / 255);
            blend_pixel(&frame_[py * kWidth + px], tint, alpha);
        }
    }
}

void SnowGlobeMode::add_dirty(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    x1 = std::max<int32_t>(0, x1);
    y1 = std::max<int32_t>(0, y1);
    x2 = std::min(kWidth - 1, x2);
    y2 = std::min(kHeight - 1, y2);
    if(x1 > x2 || y1 > y2) return;
    const lv_area_t candidate{x1, y1, x2, y2};

    for(uint8_t i = 0; i < dirty_count_; ++i) {
        if(!areas_near(dirty_[i], candidate)) continue;
        dirty_[i] = joined_area(dirty_[i], candidate);
        /* The union can touch another rectangle. Merge those as well. */
        for(uint8_t j = i + 1; j < dirty_count_; ++j) {
            if(!areas_near(dirty_[i], dirty_[j])) continue;
            dirty_[i] = joined_area(dirty_[i], dirty_[j]);
            for(uint8_t k = j; k + 1 < dirty_count_; ++k) dirty_[k] = dirty_[k + 1];
            --dirty_count_;
            --j;
        }
        return;
    }

    if(dirty_count_ < kMaxCalmDirtyRects) {
        dirty_[dirty_count_++] = candidate;
        return;
    }

    /* This is only a defensive fallback for the 64 calm flakes (at most 128
     * rectangles before merging). Storm frames use one bounded globe area,
     * so the larger particle population never fills this small array. */
    uint8_t largest = 0;
    for(uint8_t i = 1; i < dirty_count_; ++i) {
        if(area_size(dirty_[i]) > area_size(dirty_[largest])) largest = i;
    }
    dirty_[largest] = joined_area(dirty_[largest], candidate);
}

void SnowGlobeMode::submit_dirty_areas()
{
    for(uint8_t i = 0; i < dirty_count_; ++i) lv_obj_invalidate_area(image_, &dirty_[i]);
    dirty_count_ = 0;
}

void SnowGlobeMode::composite_flakes()
{
    dirty_count_ = 0;
    /* Restore every old visible sprite first, then paint every current sprite.
     * This makes overlapping flakes deterministic and prevents restoration from
     * erasing a neighboring flake. Invisible storage is still updated so a flake
     * can fade in without a stale previous position. */
    bool fading_out = false;
    for(const Flake & flake : flakes_) {
        if(flake.previous_opacity != 0) {
            restore_flake(flake, flake.previous_x, flake.previous_y);
            if(flake.opacity == 0) fading_out = true;
        }
    }
    for(const Flake & flake : flakes_) draw_flake(flake);

    if(storm_remaining_ > 0 || storm_was_active_ || fading_out) {
        /* A dense storm crosses the whole globe every frame. One bounded
         * invalidation is much cheaper than hundreds of tiny LVGL areas and
         * also covers the final fade-out and the first calm handoff frame. */
        const lv_area_t storm_area{0, 0, kWidth - 1, kHeight - 1};
        lv_obj_invalidate_area(image_, &storm_area);
        storm_was_active_ = storm_remaining_ > 0;
        return;
    }
    storm_was_active_ = false;

    for(const Flake & flake : flakes_) {
        if(flake.previous_opacity == 0 && flake.opacity == 0) continue;
        if(!flake_position_changed(flake) && flake.previous_opacity == flake.opacity) continue;
        add_dirty(flake.previous_x, flake.previous_y,
                  flake.previous_x + flake.size - 1, flake.previous_y + flake.size - 1);
        add_dirty(flake.draw_x, flake.draw_y,
                  flake.draw_x + flake.size - 1, flake.draw_y + flake.size - 1);
    }
    submit_dirty_areas();
}

void SnowGlobeMode::tick()
{
    if(!created_) return;
    update_flakes();
    composite_flakes();
}

void SnowGlobeMode::press()
{
    const bool new_storm = storm_remaining_ <= 0;
    if(new_storm) {
        storm_age_ = 0;
        storm_remaining_ = kStormDuration;
    }
    else {
        /* Each additional shake adds four seconds, up to twelve seconds of
         * remaining motion. The age is retained so particles do not blink out
         * and restart their fade-in on every press. */
        storm_remaining_ = std::min(kMaxStormRemaining, storm_remaining_ + kStormExtension);
    }

    for(int32_t i = 0; i < kFlakeCount; ++i) {
        Flake & flake = flakes_[i];
        if(i % 3 == 0) {
            launch_from_bottom(flake);
        }
        else {
            flake.vx += (static_cast<int32_t>(random() % 257) - 128) * 2;
            flake.vy -= (new_storm ? 160 : 64) +
                        static_cast<int32_t>(random() % (new_storm ? 321 : 192));
            flake.vx = std::max<int32_t>(-1024, std::min<int32_t>(1024, flake.vx));
            flake.vy = std::max<int32_t>(-1024, std::min<int32_t>(1024, flake.vy));
        }
    }
    if(timer_ != nullptr) lv_timer_ready(timer_);
}

void SnowGlobeMode::timer_callback(lv_timer_t * timer)
{
    auto * self = static_cast<SnowGlobeMode *>(lv_timer_get_user_data(timer));
    if(self != nullptr) self->tick();
}

void SnowGlobeMode::hit_callback(lv_event_t * event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if(code != LV_EVENT_KEY && code != LV_EVENT_SHORT_CLICKED) return;
    if(code == LV_EVENT_KEY) {
        const uint32_t key = lv_event_get_key(event);
        if(key != LV_KEY_ENTER && key != 32) return;
    }
    else if(code == LV_EVENT_SHORT_CLICKED) {
        /* Enter/encoder buttons already send LV_EVENT_KEY. Ignore their
         * synthetic click so one physical press produces one storm trigger. */
        lv_indev_t * indev = lv_event_get_indev(event);
        if(indev != nullptr) {
            const lv_indev_type_t type = lv_indev_get_type(indev);
            if(type == LV_INDEV_TYPE_KEYPAD || type == LV_INDEV_TYPE_ENCODER) return;
        }
    }
    auto * self = static_cast<SnowGlobeMode *>(lv_event_get_user_data(event));
    if(self != nullptr) self->press();
}

} /* namespace winter */
