#include "snow_globe.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "hal.h"

namespace winter {
namespace {

constexpr int32_t kBytesPerPixel = 2;
constexpr int32_t kFrameBytes = 360 * 360 * kBytesPerPixel;
constexpr int32_t kSnowTop = 20;
constexpr int32_t kSnowBottom = 280;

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
    hal_free(background_);
    hal_free(frame_);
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
    background_ = static_cast<uint16_t *>(hal_alloc(kFrameBytes));
    frame_ = static_cast<uint16_t *>(hal_alloc(kFrameBytes));
    if(background_ == nullptr || frame_ == nullptr) {
        hal_free(background_);
        hal_free(frame_);
        background_ = nullptr;
        frame_ = nullptr;
        return false;
    }

    render_scene(background_);
    std::memcpy(frame_, background_, kFrameBytes);
    initialize_masks();
    initialize_flakes();
    for(const Flake & flake : flakes_) draw_flake(flake);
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
    for(int32_t i = 0; i < 256; ++i) {
        sine_[i] = static_cast<int16_t>(std::sin(i * 2.0 * 3.14159265358979323846 / 256.0) * 256.0);
    }

    const Color palette[] = {
        Color{244, 248, 241}, Color{213, 232, 239}, Color{184, 216, 232}, Color{255, 239, 201}};
    for(int32_t i = 0; i < kFlakeCount; ++i) {
        Flake & flake = flakes_[i];
        if(i < 24) {
            flake.size = 1;
            flake.depth = 0;
            flake.alpha = 75 + random() % 45;
            flake.fall_speed = 68 + random() % 30;
        }
        else if(i < 44) {
            flake.size = 2;
            flake.depth = 1;
            flake.alpha = 125 + random() % 55;
            flake.fall_speed = 108 + random() % 42;
        }
        else if(i < 58) {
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

        bool positioned = false;
        for(int attempt = 0; attempt < 32 && !positioned; ++attempt) {
            const int32_t x = 28 + random() % 304;
            const int32_t y = 22 + random() % 250;
            const int32_t dx = x - kSceneCenterX;
            const int32_t dy = y - kSceneCenterY;
            if(dx * dx + dy * dy <= (kSnowRadius - 8) * (kSnowRadius - 8)) {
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

void SnowGlobeMode::respawn(Flake & flake)
{
    const int32_t y = kSnowTop + random() % 25;
    flake.y = y * kFixedOne + kFixedOne / 2;
    bool positioned = false;
    for(int attempt = 0; attempt < 24 && !positioned; ++attempt) {
        const int32_t x = 28 + random() % 304;
        const int32_t dx = x - kSceneCenterX;
        const int32_t dy = y - kSceneCenterY;
        if(dx * dx + dy * dy <= (kSnowRadius - 8) * (kSnowRadius - 8)) {
            flake.x = x * kFixedOne + kFixedOne / 2;
            positioned = true;
        }
    }
    if(!positioned) flake.x = kSceneCenterX * kFixedOne;
    flake.vx = 0;
    flake.vy = flake.fall_speed;
    flake.phase = random() & 255;
}

void SnowGlobeMode::update_flakes()
{
    const int32_t wind = (sine((tick_count_ >> 2) & 255) * 18) >> 8;
    const int32_t center_x = kSceneCenterX * kFixedOne;
    const int32_t center_y = kSceneCenterY * kFixedOne;
    const int32_t limit = kSnowRadius - 5;

    for(Flake & flake : flakes_) {
        flake.previous_x = flake.draw_x;
        flake.previous_y = flake.draw_y;

        int32_t target_vx = wind + ((sine(tick_count_ + flake.phase) * flake.sway) >> 8);
        int32_t target_vy = flake.fall_speed;
        if(storm_ > 0) {
            const int32_t dx = (flake.x - center_x) >> 8;
            const int32_t dy = (flake.y - center_y) >> 8;
            const int32_t swirl = (storm_ * (6 + flake.depth * 2)) >> 8;
            target_vx += -dy * swirl - ((dx * storm_) >> 8) +
                         ((sine(tick_count_ + flake.phase) * storm_) >> 10);
            target_vy += dx * swirl - ((dy * storm_) >> 8) - (storm_ >> 3) +
                         ((sine(tick_count_ + flake.phase + 64) * storm_) >> 10);
        }

        flake.vx += (target_vx - flake.vx) >> 2;
        flake.vy += (target_vy - flake.vy) >> 2;
        flake.x += flake.vx;
        flake.y += flake.vy;

        int32_t pixel_x = flake.x >> 8;
        int32_t pixel_y = flake.y >> 8;
        int32_t dx = pixel_x - kSceneCenterX;
        int32_t dy = pixel_y - kSceneCenterY;
        const bool outside = dx * dx + dy * dy > limit * limit ||
                             pixel_y < kSnowTop || pixel_y > kSnowBottom;
        if(outside) {
            if(storm_ <= 24) {
                respawn(flake);
            }
            else {
                if(pixel_y < kSnowTop) {
                    flake.y = kSnowTop * kFixedOne;
                    if(flake.vy < 0) flake.vy = -flake.vy;
                }
                if(pixel_y > kSnowBottom) {
                    flake.y = kSnowBottom * kFixedOne;
                    if(flake.vy > 0) flake.vy = -flake.vy;
                }
                pixel_x = flake.x >> 8;
                pixel_y = flake.y >> 8;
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
                }
            }
        }

        flake.draw_x = static_cast<int16_t>((flake.x >> 8) - flake.size / 2);
        flake.draw_y = static_cast<int16_t>((flake.y >> 8) - flake.size / 2);
    }
    ++tick_count_;
    if(storm_ > 0) {
        storm_ = (storm_ * 248) >> 8;
        if(storm_ < 3) storm_ = 0;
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
    const Color tint = unpack_color(flake.color);
    for(int row = 0; row < flake.size; ++row) {
        const int32_t py = flake.draw_y + row;
        if(py < 0 || py >= kHeight) continue;
        for(int column = 0; column < flake.size; ++column) {
            const int32_t px = flake.draw_x + column;
            if(px < 0 || px >= kWidth) continue;
            const uint8_t mask = masks_[flake.size][row * flake.size + column];
            const uint8_t alpha = static_cast<uint8_t>((mask * flake.alpha) / 255);
            blend_pixel(&frame_[py * kWidth + px], tint, alpha);
        }
    }
}

void SnowGlobeMode::add_dirty(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    x1 = std::max(0, x1);
    y1 = std::max(0, y1);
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

    if(dirty_count_ < kMaxDirtyRects) {
        dirty_[dirty_count_++] = candidate;
        return;
    }

    /* This is only a defensive fallback; 64 flakes produce at most 128
     * rectangles before merging. Bound the redraw instead of overflowing
     * LVGL's invalidation buffer. */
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
    /* Restore every old sprite first, then paint every current sprite. This
     * makes overlapping flakes deterministic and prevents restoration from
     * erasing a neighboring flake. */
    for(const Flake & flake : flakes_) restore_flake(flake, flake.previous_x, flake.previous_y);
    for(const Flake & flake : flakes_) draw_flake(flake);
    for(const Flake & flake : flakes_) {
        if(!flake_position_changed(flake)) continue;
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
    storm_ = 256;
    for(Flake & flake : flakes_) {
        flake.vx += (static_cast<int32_t>(random() % 129) - 64) * 2;
        flake.vy -= 20 + random() % 40;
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
