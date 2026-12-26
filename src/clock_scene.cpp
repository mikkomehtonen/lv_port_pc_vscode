#include "clock_scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace winter {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr int32_t kQ15 = 32768;

template<typename T>
struct BasicPoint {
    T x;
    T y;
};
using Point = BasicPoint<double>;
using HandPoint = BasicPoint<float>;

Color rgb(int r, int g, int b)
{
    return Color{static_cast<uint8_t>(std::max(0, std::min(255, r))),
                 static_cast<uint8_t>(std::max(0, std::min(255, g))),
                 static_cast<uint8_t>(std::max(0, std::min(255, b)))};
}

Color adjust(Color value, int amount)
{
    return rgb(value.r + amount, value.g + amount, value.b + amount);
}

uint16_t swap_clock_rgb565(uint16_t value)
{
    return static_cast<uint16_t>((value >> 8) | (value << 8));
}

void write_clock_pixel(uint16_t * frame, int32_t x, int32_t y, uint16_t color,
                       const ClockFrameOutput * output)
{
    uint16_t next = color;
    if(output != nullptr && output->swapped) next = swap_clock_rgb565(next);
    uint16_t * pixel = &frame[y * kClockWidth + x];
    if(*pixel == next) return;
    if(output != nullptr) {
        if(output->changed_tiles != nullptr) {
            output->changed_tiles[(y / kClockDamageCellSize) * kClockDamageColumns +
                                  x / kClockDamageCellSize] = 1;
        }
        if(output->changed_pixels != nullptr) ++*output->changed_pixels;
    }
    *pixel = next;
}

void blend_clock_pixel(uint16_t * frame, int32_t x, int32_t y, Color tint, int alpha,
                       const ClockFrameOutput * output)
{
    if(output != nullptr && output->overlay_recorder != nullptr && alpha > 0) {
        const uint32_t rgba = (static_cast<uint32_t>(alpha) << 24) |
                              (static_cast<uint32_t>(tint.r) << 16) |
                              (static_cast<uint32_t>(tint.g) << 8) |
                              static_cast<uint32_t>(tint.b);
        output->overlay_recorder(x, y, rgba, output->overlay_recorder_user_data);
    }
    uint16_t * pixel = &frame[y * kClockWidth + x];
    if(output == nullptr) {
        blend_pixel(pixel, tint, static_cast<uint8_t>(alpha));
        return;
    }
    uint16_t native = output->swapped ? swap_clock_rgb565(*pixel) : *pixel;
    blend_pixel(&native, tint, static_cast<uint8_t>(alpha));
    write_clock_pixel(frame, x, y, native, output);
}

template<typename T>
Color mix(Color a, Color b, T amount)
{
    amount = std::max(T(0), std::min(T(1), amount));
    return rgb(static_cast<int>(a.r + (static_cast<int>(b.r) - a.r) * amount),
               static_cast<int>(a.g + (static_cast<int>(b.g) - a.g) * amount),
               static_cast<int>(a.b + (static_cast<int>(b.b) - a.b) * amount));
}

uint32_t hash(int x, int y)
{
    uint32_t value = static_cast<uint32_t>(x) * 0x9e3779b1u +
                     static_cast<uint32_t>(y) * 0x85ebca77u + 0x27d4eb2fu;
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

Point polar(double radius, double degrees, double center_x = kClockCenterX + 0.5,
            double center_y = kClockCenterY + 0.5)
{
    const double radians = degrees * kPi / 180.0;
    return Point{center_x + radius * std::cos(radians),
                 center_y + radius * std::sin(radians)};
}

template<typename T>
BasicPoint<T> operator+(BasicPoint<T> a, BasicPoint<T> b)
{
    return BasicPoint<T>{a.x + b.x, a.y + b.y};
}
template<typename T>
BasicPoint<T> operator-(BasicPoint<T> a, BasicPoint<T> b)
{
    return BasicPoint<T>{a.x - b.x, a.y - b.y};
}
template<typename T, typename S>
BasicPoint<T> operator*(BasicPoint<T> a, S scale)
{
    return BasicPoint<T>{static_cast<T>(a.x * scale), static_cast<T>(a.y * scale)};
}

lv_area_t clipped_area(double min_x, double min_y, double max_x, double max_y)
{
    lv_area_t area;
    area.x1 = std::max<int32_t>(0, static_cast<int32_t>(std::floor(min_x)));
    area.y1 = std::max<int32_t>(0, static_cast<int32_t>(std::floor(min_y)));
    area.x2 = std::min<int32_t>(kClockWidth - 1,
                                static_cast<int32_t>(std::ceil(max_x)));
    area.y2 = std::min<int32_t>(kClockHeight - 1,
                                static_cast<int32_t>(std::ceil(max_y)));
    return area;
}

template<typename T>
class BasicCanvas {
public:
    explicit BasicCanvas(uint16_t * pixels, const uint8_t * damage_mask = nullptr,
                         ClockFrameOutput * output = nullptr)
        : pixels_(pixels), damage_mask_(damage_mask), output_(output) {}

    void blend(int x, int y, Color tint, int alpha = 255)
    {
        if(pixels_ == nullptr || alpha <= 0 || x < 0 || y < 0 ||
           x >= kClockWidth || y >= kClockHeight) return;
        if(damage_mask_ != nullptr &&
           damage_mask_[(y / kClockDamageCellSize) * kClockDamageColumns +
                        x / kClockDamageCellSize] == 0) return;
        const T dx = static_cast<T>(x) + T(0.5) - static_cast<T>(kClockCenterX);
        const T dy = static_cast<T>(y) + T(0.5) - static_cast<T>(kClockCenterY);
        if(dx * dx + dy * dy > T(180.0) * T(180.0)) return;
        alpha = std::min(255, alpha);
        blend_clock_pixel(pixels_, x, y, tint, alpha, output_);
    }

    void circle(T cx, T cy, T radius, Color tint, int alpha = 255)
    {
        const int extent = static_cast<int>(std::ceil(radius + T(1.0)));
        for(int y = std::max(0, static_cast<int>(std::floor(cy)) - extent);
            y <= std::min<int>(kClockHeight - 1, static_cast<int>(std::ceil(cy)) + extent); ++y) {
            for(int x = std::max(0, static_cast<int>(std::floor(cx)) - extent);
                x <= std::min<int>(kClockWidth - 1, static_cast<int>(std::ceil(cx)) + extent); ++x) {
                if(damage_mask_ != nullptr &&
                   damage_mask_[(y / kClockDamageCellSize) * kClockDamageColumns +
                                x / kClockDamageCellSize] == 0) continue;
                const T distance = std::hypot(static_cast<T>(x) + T(0.5) - cx,
                                              static_cast<T>(y) + T(0.5) - cy);
                const T coverage = std::max(T(0), std::min(T(1), radius + T(0.5) - distance));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void ring(T cx, T cy, T radius, T width, Color tint, int alpha = 255)
    {
        const int extent = static_cast<int>(std::ceil(radius + width * T(0.5) + T(1.0)));
        for(int y = std::max(0, static_cast<int>(std::floor(cy)) - extent);
            y <= std::min<int>(kClockHeight - 1, static_cast<int>(std::ceil(cy)) + extent); ++y) {
            for(int x = std::max(0, static_cast<int>(std::floor(cx)) - extent);
                x <= std::min<int>(kClockWidth - 1, static_cast<int>(std::ceil(cx)) + extent); ++x) {
                if(damage_mask_ != nullptr &&
                   damage_mask_[(y / kClockDamageCellSize) * kClockDamageColumns +
                                x / kClockDamageCellSize] == 0) continue;
                const T distance = std::hypot(static_cast<T>(x) + T(0.5) - cx,
                                              static_cast<T>(y) + T(0.5) - cy);
                const T coverage = std::max(T(0), std::min(T(1),
                    width * T(0.5) + T(0.5) - std::fabs(distance - radius)));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void metal_ring(T cx, T cy, T radius, T width, Color dark, Color light)
    {
        const int extent = static_cast<int>(std::ceil(radius + width * T(0.5) + T(1.0)));
        for(int y = std::max(0, static_cast<int>(std::floor(cy)) - extent);
            y <= std::min<int>(kClockHeight - 1, static_cast<int>(std::ceil(cy)) + extent); ++y) {
            for(int x = std::max(0, static_cast<int>(std::floor(cx)) - extent);
                x <= std::min<int>(kClockWidth - 1, static_cast<int>(std::ceil(cx)) + extent); ++x) {
                if(damage_mask_ != nullptr &&
                   damage_mask_[(y / kClockDamageCellSize) * kClockDamageColumns +
                                x / kClockDamageCellSize] == 0) continue;
                const T dx = static_cast<T>(x) + T(0.5) - cx;
                const T dy = static_cast<T>(y) + T(0.5) - cy;
                const T distance = std::hypot(dx, dy);
                if(distance < T(0.001)) continue;
                const T coverage = std::max(T(0), std::min(T(1),
                    width * T(0.5) + T(0.5) - std::fabs(distance - radius)));
                if(coverage <= T(0)) continue;
                const T illumination = std::max(T(0), std::min(T(1),
                    T(0.50) - T(0.30) * dx / distance - T(0.42) * dy / distance));
                Color tint = mix(dark, light, illumination);
                tint = adjust(tint, static_cast<int>(hash(x, y) & 3u) - 1);
                blend(x, y, tint, static_cast<int>(T(255) * coverage));
            }
        }
    }

    void line(BasicPoint<T> a, BasicPoint<T> b, T width, Color tint, int alpha = 255)
    {
        const T dx = b.x - a.x;
        const T dy = b.y - a.y;
        const T length_squared = dx * dx + dy * dy;
        const int pad = static_cast<int>(std::ceil(width * T(0.5) + T(2.0)));
        const int min_x = std::max(0, static_cast<int>(std::floor(std::min(a.x, b.x))) - pad);
        const int max_x = std::min<int>(kClockWidth - 1,
                                   static_cast<int>(std::ceil(std::max(a.x, b.x))) + pad);
        const int min_y = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y))) - pad);
        const int max_y = std::min<int>(kClockHeight - 1,
                                   static_cast<int>(std::ceil(std::max(a.y, b.y))) + pad);

        const auto evaluate = [&](int x, int y) {
            if(damage_mask_ != nullptr &&
               damage_mask_[(y / kClockDamageCellSize) * kClockDamageColumns +
                            x / kClockDamageCellSize] == 0) return;
            T t = T(0);
            if(length_squared > T(0)) {
                t = ((static_cast<T>(x) + T(0.5) - a.x) * dx +
                     (static_cast<T>(y) + T(0.5) - a.y) * dy) / length_squared;
                t = std::max(T(0), std::min(T(1), t));
            }
            const T nearest_x = a.x + t * dx;
            const T nearest_y = a.y + t * dy;
            const T distance = std::hypot(static_cast<T>(x) + T(0.5) - nearest_x,
                                          static_cast<T>(y) + T(0.5) - nearest_y);
            const T coverage = std::max(T(0), std::min(T(1),
                width * T(0.5) + T(0.5) - distance));
            blend(x, y, tint, static_cast<int>(alpha * coverage));
        };

        if(length_squared <= T(0)) {
            for(int y = min_y; y <= max_y; ++y) {
                for(int x = min_x; x <= max_x; ++x) evaluate(x, y);
            }
            return;
        }

        /* A line is a capsule, not its bounding rectangle. Scan along the
         * dominant axis and visit only the strip around the segment plus its
         * round end caps. The extra search radius keeps the candidate bounds
         * conservative; evaluate() still computes the original coverage. */
        const T length = std::sqrt(length_squared);
        const T search_radius = width * T(0.5) + T(1.5);
        const T strip_radius = search_radius * length;
        if(std::fabs(dx) >= std::fabs(dy)) {
            for(int x = min_x; x <= max_x; ++x) {
                const T px = static_cast<T>(x) + T(0.5);
                const T center_y = a.y + dy * (px - a.x) / dx;
                const T delta = strip_radius / std::fabs(dx);
                T low = center_y - delta;
                T high = center_y + delta;
                if(std::fabs(px - a.x) <= search_radius) {
                    low = std::min(low, a.y - search_radius);
                    high = std::max(high, a.y + search_radius);
                }
                if(std::fabs(px - b.x) <= search_radius) {
                    low = std::min(low, b.y - search_radius);
                    high = std::max(high, b.y + search_radius);
                }
                const int first_y = std::max(min_y, static_cast<int>(std::floor(low)) - 1);
                const int last_y = std::min(max_y, static_cast<int>(std::ceil(high)) + 1);
                for(int y = first_y; y <= last_y; ++y) evaluate(x, y);
            }
        }
        else {
            for(int y = min_y; y <= max_y; ++y) {
                const T py = static_cast<T>(y) + T(0.5);
                const T center_x = a.x + dx * (py - a.y) / dy;
                const T delta = strip_radius / std::fabs(dy);
                T low = center_x - delta;
                T high = center_x + delta;
                if(std::fabs(py - a.y) <= search_radius) {
                    low = std::min(low, a.x - search_radius);
                    high = std::max(high, a.x + search_radius);
                }
                if(std::fabs(py - b.y) <= search_radius) {
                    low = std::min(low, b.x - search_radius);
                    high = std::max(high, b.x + search_radius);
                }
                const int first_x = std::max(min_x, static_cast<int>(std::floor(low)) - 1);
                const int last_x = std::min(max_x, static_cast<int>(std::ceil(high)) + 1);
                for(int x = first_x; x <= last_x; ++x) evaluate(x, y);
            }
        }
    }

private:
    uint16_t * pixels_;
    const uint8_t * damage_mask_;
    ClockFrameOutput * output_;
};

using Canvas = BasicCanvas<double>;
using HandCanvas = BasicCanvas<float>;

void draw_screw(Canvas & canvas, double x, double y, double radius = 4.0)
{
    canvas.circle(x + 1.0, y + 1.5, radius + 1.0, rgb(0, 3, 5), 170);
    canvas.circle(x, y, radius, rgb(30, 38, 43), 255);
    canvas.ring(x, y, radius - 0.8, 1.2, rgb(157, 169, 171), 245);
    canvas.circle(x, y, radius - 1.8, rgb(74, 86, 91), 255);
    canvas.line(Point{x - radius * 0.65, y + radius * 0.35},
                Point{x + radius * 0.65, y - radius * 0.35}, 1.0,
                rgb(8, 13, 16), 240);
    canvas.line(Point{x - radius * 0.55, y + radius * 0.15},
                Point{x + radius * 0.55, y - radius * 0.55}, 0.45,
                rgb(192, 201, 199), 170);
}

void draw_roman_glyph(Canvas & canvas, char glyph, double x, double y,
                      Color tint, int alpha)
{
    const double w = 8.0;
    const double h = 14.0;
    if(glyph == 'I') {
        canvas.line(Point{x + w * 0.5, y}, Point{x + w * 0.5, y + h}, 1.8, tint, alpha);
        canvas.line(Point{x + 1.0, y}, Point{x + w - 1.0, y}, 1.2, tint, alpha);
        canvas.line(Point{x + 1.0, y + h}, Point{x + w - 1.0, y + h}, 1.2, tint, alpha);
    }
    else if(glyph == 'V') {
        canvas.line(Point{x, y}, Point{x + w * 0.5, y + h}, 1.8, tint, alpha);
        canvas.line(Point{x + w * 0.5, y + h}, Point{x + w, y}, 1.8, tint, alpha);
    }
    else if(glyph == 'X') {
        canvas.line(Point{x, y}, Point{x + w, y + h}, 1.8, tint, alpha);
        canvas.line(Point{x + w, y}, Point{x, y + h}, 1.8, tint, alpha);
    }
}

void draw_roman(Canvas & canvas, const char * text, double center_x, double center_y)
{
    int count = 0;
    while(text[count] != '\0') ++count;
    const double width = count * 10.0 - 2.0;
    const double x = center_x - width * 0.5;
    const double y = center_y - 7.0;
    for(int pass = 0; pass < 2; ++pass) {
        const double offset = pass == 0 ? 1.0 : 0.0;
        const Color tint = pass == 0 ? rgb(2, 5, 7) : rgb(211, 184, 126);
        const int alpha = pass == 0 ? 190 : 245;
        for(int i = 0; i < count; ++i) {
            draw_roman_glyph(canvas, text[i], x + i * 10.0 + offset,
                             y + offset, tint, alpha);
        }
    }
}

void draw_bridge(Canvas & canvas, Point a, Point b, bool brass = false)
{
    const Point shadow{2.0, 3.0};
    canvas.line(a + shadow, b + shadow, 9.0, rgb(0, 3, 5), 165);
    canvas.line(a, b, 8.0, rgb(20, 26, 29), 255);
    canvas.line(a, b, 5.0, brass ? rgb(112, 77, 38) : rgb(72, 87, 95), 255);
    canvas.line(a + Point{-1.0, -1.0}, b + Point{-1.0, -1.0}, 1.2,
                brass ? rgb(190, 145, 79) : rgb(157, 174, 178), 210);
    canvas.circle(a.x, a.y, 5.0, rgb(24, 31, 35), 255);
    canvas.circle(b.x, b.y, 5.0, rgb(24, 31, 35), 255);
}

/* Keep the ruby highlight separate from the dark chaton so it remains visible
 * at the small sizes used on the 360px panel. */
template<typename CanvasType, typename T>
void draw_ruby(CanvasType & canvas, T x, T y, T radius)
{
    canvas.circle(x, y, radius, rgb(74, 10, 24), 255);
    canvas.circle(x, y, radius * T(0.78), rgb(166, 30, 60), 255);
    canvas.circle(x - radius * T(0.25), y - radius * T(0.25),
                  std::max(T(0.8), radius * T(0.25)), rgb(244, 168, 174), 235);
}

void draw_bearing_with_ruby(Canvas & canvas, double x, double y, double radius = 8.0)
{
    canvas.circle(x + 1.0, y + 2.0, radius + 1.0, rgb(0, 2, 4), 180);
    canvas.circle(x, y, radius, rgb(31, 39, 43), 255);
    canvas.metal_ring(x, y, radius - 1.0, 1.8, rgb(43, 52, 56), rgb(193, 202, 199));
    canvas.circle(x, y, radius - 2.7, rgb(9, 14, 17), 255);
    canvas.ring(x, y, radius - 3.0, 1.1, rgb(190, 145, 72), 245);
    draw_ruby(canvas, x, y, radius * 0.48);
}

struct SpriteParams {
    int32_t outer;
    int32_t root;
    int32_t inner;
    int32_t hub;
    int32_t teeth;
    int32_t spokes;
    uint8_t finish;
    bool balance;
};

struct SpriteSample {
    bool inside = false;
    Color color{};
};

void finish_colors(uint8_t finish, Color & dark, Color & base, Color & light)
{
    if(finish == 1) {
        dark = rgb(70, 42, 27);
        base = rgb(151, 94, 52);
        light = rgb(222, 163, 103);
    }
    else if(finish == 2) {
        dark = rgb(48, 61, 70);
        base = rgb(137, 154, 164);
        light = rgb(222, 232, 232);
    }
    else {
        dark = rgb(83, 56, 25);
        base = rgb(181, 134, 60);
        light = rgb(244, 211, 143);
    }
}

Color metal_color(uint8_t finish, double illumination)
{
    Color dark{};
    Color base{};
    Color light{};
    finish_colors(finish, dark, base, light);
    illumination = std::max(0.0, std::min(1.0, illumination));
    if(illumination < 0.5) return mix(dark, base, illumination * 2.0);
    return mix(base, light, (illumination - 0.5) * 2.0);
}

SpriteSample sample_sprite(const SpriteParams & params, double dx, double dy)
{
    const double radius = std::hypot(dx, dy);
    if(radius > params.outer) return SpriteSample{};
    const double angle = radius > 0.001 ? std::atan2(dy, dx) : 0.0;
    bool inside = radius >= params.inner || radius <= params.hub;
    double spoke_distance = 0.0;
    double spoke_width = 0.0;
    if(!inside && radius < params.inner) {
        const double phase = params.spokes * (angle + kPi) / kTwoPi;
        const double fraction = phase - std::floor(phase);
        const double distance = std::min(fraction, 1.0 - fraction);
        spoke_distance = distance * kTwoPi * radius / params.spokes;
        const double taper = (radius - params.hub) /
                             std::max(1.0, static_cast<double>(params.inner - params.hub));
        spoke_width = 1.0 + params.teeth / 35.0 + taper * 0.8;
        inside = spoke_distance <= spoke_width;
    }
    if(!inside) return SpriteSample{};

    if(!params.balance && radius > params.root) {
        const double phase = params.teeth * (angle + kPi) / kTwoPi;
        const double fraction = phase - std::floor(phase);
        const double distance = std::min(fraction, 1.0 - fraction);
        const double pitch = kTwoPi * radius / params.teeth;
        const double radial = (radius - params.root) /
                              std::max(1.0, static_cast<double>(params.outer - params.root));
        const double half_width = (0.30 - 0.12 * radial) * pitch;
        if(distance * pitch > half_width) return SpriteSample{};
    }

    const double directional = radius > 0.001 ?
        (-dx * 0.42 - dy * 0.58) / radius : 0.0;
    double illumination = 0.52 + 0.28 * directional +
                          0.20 * (1.0 - radius / params.outer);
    if(!params.balance && radius > params.root) illumination += 0.10;
    if(std::fabs(radius - params.inner) < 0.75 ||
       (!params.balance && std::fabs(radius - params.root) < 0.55)) illumination -= 0.17;
    if(radius > params.outer - 1.0) illumination += 0.16;
    if(spoke_width > 0.0 && spoke_distance < spoke_width * 0.32) illumination += 0.13;
    Color color = metal_color(params.finish, illumination);

    if(params.balance) {
        /* Four timing screws rotate with the balance rim. */
        for(int i = 0; i < 4; ++i) {
            const double a = i * kPi * 0.5;
            const double sx = std::cos(a) * (params.outer - 2.5);
            const double sy = std::sin(a) * (params.outer - 2.5);
            if(std::hypot(dx - sx, dy - sy) < 2.0) {
                color = metal_color(2, 0.72);
                if(std::hypot(dx - sx + 0.6, dy - sy + 0.6) < 0.8)
                    color = rgb(222, 229, 224);
            }
        }
    }
    return SpriteSample{true, color};
}

void build_sprite(uint32_t * destination, ClockSprite & sprite, const SpriteParams & params)
{
    const int32_t margin = 2;
    const int32_t extent = params.outer + margin;
    sprite.width = static_cast<uint16_t>(extent * 2 + 1);
    sprite.height = sprite.width;
    sprite.center = static_cast<uint16_t>(extent);
    sprite.pixels = destination;
    for(int32_t y = 0; y < sprite.height; ++y) {
        for(int32_t x = 0; x < sprite.width; ++x) {
            uint32_t red = 0;
            uint32_t green = 0;
            uint32_t blue = 0;
            uint32_t covered = 0;
            for(int32_t sy = 0; sy < 2; ++sy) {
                for(int32_t sx = 0; sx < 2; ++sx) {
                    const double dx = x - sprite.center + (sx == 0 ? -0.25 : 0.25);
                    const double dy = y - sprite.center + (sy == 0 ? -0.25 : 0.25);
                    const SpriteSample sample = sample_sprite(params, dx, dy);
                    if(!sample.inside) continue;
                    red += sample.color.r;
                    green += sample.color.g;
                    blue += sample.color.b;
                    ++covered;
                }
            }
            const uint8_t alpha = static_cast<uint8_t>(covered * 255 / 4);
            Color average{};
            if(covered != 0) {
                average = rgb(static_cast<int>(red / covered),
                              static_cast<int>(green / covered),
                              static_cast<int>(blue / covered));
            }
            destination[y * sprite.width + x] =
                (static_cast<uint32_t>(alpha) << 24) | pack_color(average);
        }
    }
}

SpriteParams gear_params(const ClockGearSpec & spec)
{
    const int32_t root = spec.teeth - 2;
    return SpriteParams{spec.teeth + 2, root, root - 5,
                        std::max<int32_t>(4, static_cast<int32_t>(spec.teeth * 0.27)),
                        spec.teeth, spec.teeth >= 40 ? 6 : (spec.teeth >= 28 ? 5 : 4),
                        spec.finish, false};
}

SpriteParams balance_params()
{
    return SpriteParams{kClockBalanceRadius, kClockBalanceRadius,
                        kClockBalanceRadius - 5, 5, 0, 3, 2, true};
}

} /* namespace */

void clock_gear_phases(int32_t * zero_angles, int32_t * offsets)
{
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        zero_angles[i] = 0;
        offsets[i] = 0;
    }
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const ClockGearSpec & spec = kClockGearSpecs[i];
        if(spec.parent < 0) continue;
        const ClockGearSpec & parent = kClockGearSpecs[spec.parent];
        double degrees = std::atan2(static_cast<double>(spec.y - parent.y),
                                    static_cast<double>(spec.x - parent.x)) * 180.0 / kPi;
        if(degrees < 0.0) degrees += 360.0;
        const int32_t line_angle = static_cast<int32_t>(
            degrees * kClockFullTurn / 360.0 + 0.5) & (kClockFullTurn - 1);
        const int32_t parent_zero = zero_angles[spec.parent];
        int32_t delta = (line_angle - parent_zero) & (kClockFullTurn - 1);
        if(delta >= static_cast<int32_t>(kClockFullTurn / 2)) delta -= kClockFullTurn;
        const int32_t driven_zero = line_angle + kClockFullTurn / 2 -
            static_cast<int32_t>((static_cast<int64_t>(delta) * parent.teeth) / spec.teeth) -
            kClockFullTurn / 2 / spec.teeth;
        zero_angles[i] = static_cast<int32_t>(static_cast<uint32_t>(driven_zero) &
                                               (kClockFullTurn - 1));
        const int32_t parent_ratio = static_cast<int32_t>(
            (static_cast<int64_t>(parent_zero) * parent.teeth) / spec.teeth);
        offsets[i] = static_cast<int32_t>(static_cast<uint32_t>(zero_angles[i] + parent_ratio) &
                                           (kClockFullTurn - 1));
    }
}

void clock_gear_angles(uint32_t movement_angle, const int32_t * offsets, uint32_t * angles)
{
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        const ClockGearSpec & spec = kClockGearSpecs[i];
        if(spec.parent < 0) {
            angles[i] = i == 6 ? (movement_angle * 3u) / 4u : movement_angle;
        }
        else {
            const ClockGearSpec & parent = kClockGearSpecs[spec.parent];
            const uint32_t rotated = (angles[spec.parent] * parent.teeth) / spec.teeth;
            angles[i] = (static_cast<uint32_t>(offsets[i]) - rotated) & (kClockFullTurn - 1);
        }
    }
}

namespace {

template<typename T>
BasicPoint<T> hand_direction(int32_t angle, const int16_t * sine)
{
    const uint32_t wrapped = static_cast<uint32_t>(angle) & (kClockFullTurn - 1);
    const int32_t index = static_cast<int32_t>(wrapped >> 5) & (kClockSineCount - 1);
    /* sine(a + 90 degrees) is cosine(a). */
    const int32_t cosine_index = (index + kClockSineCount / 4) & (kClockSineCount - 1);
    return BasicPoint<T>{static_cast<T>(sine[index]) / T(32767.0),
                         -static_cast<T>(sine[cosine_index]) / T(32767.0)};
}

struct HandDimensions {
    float length;
    float tail_length;
    float width;
};

HandDimensions hand_dimensions(ClockHand hand)
{
    if(hand == ClockHand::Minute) return HandDimensions{126.0f, 22.0f, 5.0f};
    if(hand == ClockHand::Second) return HandDimensions{151.0f, 28.0f, 1.25f};
    return HandDimensions{88.0f, 18.0f, 7.0f};
}

template<typename T>
lv_area_t hand_bounds(const BasicPoint<T> & tail, const BasicPoint<T> & tip, T padding)
{
    return clipped_area(std::min(tail.x, tip.x) - padding,
                        std::min(tail.y, tip.y) - padding,
                        std::max(tail.x, tip.x) + padding,
                        std::max(tail.y, tip.y) + padding);
}

} /* namespace */

std::size_t clock_sprite_storage_bytes()
{
    std::size_t pixels = 0;
    for(const ClockGearSpec & spec : kClockGearSpecs) {
        const int32_t extent = spec.teeth + 4;
        pixels += static_cast<std::size_t>(extent * 2 + 1) *
                  static_cast<std::size_t>(extent * 2 + 1);
    }
    const int32_t balance_extent = kClockBalanceRadius + 2;
    pixels += static_cast<std::size_t>(balance_extent * 2 + 1) *
              static_cast<std::size_t>(balance_extent * 2 + 1);
    return pixels * sizeof(uint32_t);
}

bool clock_build_sprites(uint32_t * storage, ClockSprite * gears, ClockSprite * balance)
{
    if(storage == nullptr || gears == nullptr || balance == nullptr) return false;
    uint32_t * cursor = storage;
    for(int32_t i = 0; i < kClockGearCount; ++i) {
        build_sprite(cursor, gears[i], gear_params(kClockGearSpecs[i]));
        cursor += gears[i].width * gears[i].height;
    }
    build_sprite(cursor, *balance, balance_params());
    return true;
}

void clock_draw_sprite(uint16_t * frame, const ClockSprite & sprite, int32_t center_x,
                       int32_t center_y, int32_t angle, const int16_t * sine,
                       int32_t clip_radius, const uint8_t * damage_mask,
                       ClockFrameOutput * output)
{
    if(frame == nullptr || sprite.pixels == nullptr || sine == nullptr) return;
    const uint32_t wrapped = static_cast<uint32_t>(angle) & (kClockFullTurn - 1);
    const int32_t index = static_cast<int32_t>(wrapped >> 5) & (kClockSineCount - 1);
    /* sine(a + 90 degrees) is cosine(a). */
    const int32_t cosine_index = (index + kClockSineCount / 4) & (kClockSineCount - 1);
    const int32_t sine_value = sine[index];
    const int32_t cosine_value = sine[cosine_index];
    const int32_t extent = sprite.center;
    const int32_t first_y = std::max<int32_t>(0, center_y - extent);
    const int32_t last_y = std::min(kClockHeight - 1, center_y + extent);
    const int32_t first_x = std::max<int32_t>(0, center_x - extent);
    const int32_t last_x = std::min(kClockWidth - 1, center_x + extent);

    const auto draw_span = [&](int32_t y, int32_t x1, int32_t x2,
                               int32_t map_x, int32_t map_y) {
        const int32_t dy = y - center_y;
        /* Advance the fixed-point source coordinates by one pixel instead of
         * performing four multiplications for every destination pixel. */
        for(int32_t x = x1; x <= x2; ++x, map_x += cosine_value, map_y -= sine_value) {
            const int32_t dx = x - center_x;
            const int32_t clip_dx = x + 0.5 - kClockCenterX;
            const int32_t clip_dy = y + 0.5 - kClockCenterY;
            if(clip_dx * clip_dx + clip_dy * clip_dy > clip_radius * clip_radius) continue;
            if(dx * dx + dy * dy > extent * extent) continue;
            const int32_t source_x = sprite.center + (map_x >> 15);
            const int32_t source_y = sprite.center + (map_y >> 15);
            if(source_x < 0 || source_y < 0 || source_x >= sprite.width ||
               source_y >= sprite.height) continue;
            const uint32_t pixel = sprite.pixels[source_y * sprite.width + source_x];
            const uint8_t alpha = static_cast<uint8_t>(pixel >> 24);
            if(alpha == 0) continue;
            const uint16_t color = static_cast<uint16_t>(pixel);
            if(alpha == 255) write_clock_pixel(frame, x, y, color, output);
            else blend_clock_pixel(frame, x, y, unpack_color(color), alpha, output);
        }
    };

    for(int32_t y = first_y; y <= last_y; ++y) {
        const int32_t dy = y - center_y;
        if(damage_mask == nullptr) {
            const int32_t map_x = cosine_value * (first_x - center_x) + sine_value * dy;
            const int32_t map_y = -sine_value * (first_x - center_x) + cosine_value * dy;
            draw_span(y, first_x, last_x, map_x, map_y);
            continue;
        }

        /* A localized redraw only needs pixels in damaged tiles. Walk runs of
         * those tiles instead of scanning the whole sprite square and testing
         * the mask once per pixel. */
        const int32_t tile_y = y / kClockDamageCellSize;
        int32_t tile_x = first_x / kClockDamageCellSize;
        const int32_t last_tile_x = last_x / kClockDamageCellSize;
        while(tile_x <= last_tile_x) {
            while(tile_x <= last_tile_x &&
                  damage_mask[tile_y * kClockDamageColumns + tile_x] == 0) ++tile_x;
            if(tile_x > last_tile_x) break;
            const int32_t first_damaged_tile = tile_x;
            while(tile_x <= last_tile_x &&
                  damage_mask[tile_y * kClockDamageColumns + tile_x] != 0) ++tile_x;
            const int32_t last_damaged_tile = tile_x - 1;
            const int32_t x1 = std::max(first_x, first_damaged_tile * kClockDamageCellSize);
            const int32_t x2 = std::min(last_x, (last_damaged_tile + 1) * kClockDamageCellSize - 1);
            const int32_t map_x = cosine_value * (x1 - center_x) + sine_value * dy;
            const int32_t map_y = -sine_value * (x1 - center_x) + cosine_value * dy;
            draw_span(y, x1, x2, map_x, map_y);
        }
    }
}

bool clock_sprite_damage(const ClockSprite & sprite, int32_t center_x, int32_t center_y,
                         int32_t old_angle, int32_t new_angle, const int16_t * sine,
                         int32_t clip_radius, uint8_t * damage_mask)
{
    if(sprite.pixels == nullptr || sine == nullptr || damage_mask == nullptr) return false;
    const auto maps = [&](int32_t angle, int32_t & sine_value, int32_t & cosine_value) {
        const uint32_t wrapped = static_cast<uint32_t>(angle) & (kClockFullTurn - 1);
        const int32_t index = static_cast<int32_t>(wrapped >> 5) & (kClockSineCount - 1);
        sine_value = sine[index];
        cosine_value = sine[(index + kClockSineCount / 4) & (kClockSineCount - 1)];
    };
    int32_t old_sine = 0;
    int32_t old_cosine = 0;
    int32_t new_sine = 0;
    int32_t new_cosine = 0;
    maps(old_angle, old_sine, old_cosine);
    maps(new_angle, new_sine, new_cosine);

    const int32_t extent = sprite.center;
    bool needs_redraw = false;
    for(int32_t y = center_y - extent; y <= center_y + extent; ++y) {
        if(y < 0 || y >= kClockHeight) continue;
        const int32_t dy = y - center_y;
        int32_t old_map_x = old_cosine * -extent + old_sine * dy;
        int32_t old_map_y = old_sine * extent + old_cosine * dy;
        int32_t new_map_x = new_cosine * -extent + new_sine * dy;
        int32_t new_map_y = new_sine * extent + new_cosine * dy;
        for(int32_t x = center_x - extent; x <= center_x + extent; ++x) {
            if(x < 0 || x >= kClockWidth) {
                old_map_x += old_cosine;
                old_map_y -= old_sine;
                new_map_x += new_cosine;
                new_map_y -= new_sine;
                continue;
            }
            const int32_t tile = (y / kClockDamageCellSize) * kClockDamageColumns +
                                 x / kClockDamageCellSize;
            if(damage_mask[tile] != 0) {
                /* The tile is already dirty, so no further source comparisons
                 * are needed. Preserve the redraw signal for callers even
                 * when every changed pixel happens to be in that tile. */
                needs_redraw = true;
                old_map_x += old_cosine;
                old_map_y -= old_sine;
                new_map_x += new_cosine;
                new_map_y -= new_sine;
                continue;
            }
            const int32_t dx = x - center_x;
            const int32_t clip_dx = x + 0.5 - kClockCenterX;
            const int32_t clip_dy = y + 0.5 - kClockCenterY;
            const bool visible = clip_dx * clip_dx + clip_dy * clip_dy <=
                                 clip_radius * clip_radius &&
                                 dx * dx + dy * dy <= extent * extent;
            uint32_t old_pixel = 0;
            uint32_t new_pixel = 0;
            if(visible) {
                const int32_t old_x = sprite.center + (old_map_x >> 15);
                const int32_t old_y = sprite.center + (old_map_y >> 15);
                const int32_t new_x = sprite.center + (new_map_x >> 15);
                const int32_t new_y = sprite.center + (new_map_y >> 15);
                if(old_x >= 0 && old_y >= 0 && old_x < sprite.width && old_y < sprite.height) {
                    old_pixel = sprite.pixels[old_y * sprite.width + old_x];
                    if((old_pixel >> 24) == 0) old_pixel = 0;
                }
                if(new_x >= 0 && new_y >= 0 && new_x < sprite.width && new_y < sprite.height) {
                    new_pixel = sprite.pixels[new_y * sprite.width + new_x];
                    if((new_pixel >> 24) == 0) new_pixel = 0;
                }
            }
            if(old_pixel != new_pixel) {
                damage_mask[(y / kClockDamageCellSize) * kClockDamageColumns +
                            x / kClockDamageCellSize] = 1;
                needs_redraw = true;
            }
            old_map_x += old_cosine;
            old_map_y -= old_sine;
            new_map_x += new_cosine;
            new_map_y -= new_sine;
        }
    }
    return needs_redraw;
}

void render_clock_scene(uint16_t * pixels)
{
    if(pixels == nullptr) return;
    Canvas canvas(pixels);
    for(int y = 0; y < kClockHeight; ++y) {
        for(int x = 0; x < kClockWidth; ++x) {
            const double dx = x + 0.5 - kClockCenterX;
            const double dy = y + 0.5 - kClockCenterY;
            const double distance = std::hypot(dx, dy);
            if(distance > 180.0) {
                pixels[y * kClockWidth + x] = pack_color(rgb(2, 5, 8));
                continue;
            }
            const double radial = std::min(1.0, distance / 180.0);
            Color base = mix(rgb(20, 27, 33), rgb(3, 7, 10), radial);
            const double directional = std::max(0.0, (-dx * 0.35 - dy * 0.55) / 180.0) *
                                       (1.0 - radial);
            base = adjust(base, static_cast<int>(directional * 10.0));
            const int ordered = ((x & 3) + ((y & 3) << 1)) % 4 - 1;
            const int brush = (static_cast<int>(hash(0, y) & 7u) - 3) / 3;
            base = adjust(base, ordered + brush);
            const double coverage = std::max(0.0, std::min(1.0, 180.5 - distance));
            canvas.blend(x, y, base, static_cast<int>(255.0 * coverage));
        }
    }

    /* A dark chapter annulus with separately machined inner and outer rims. */
    canvas.ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 145.0, 30.0,
                rgb(9, 14, 18), 245);
    canvas.metal_ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 129.0, 2.0,
                      rgb(5, 9, 12), rgb(93, 83, 60));
    canvas.metal_ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 151.0, 1.4,
                      rgb(14, 18, 20), rgb(126, 111, 78));
    canvas.metal_ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 162.0, 4.0,
                      rgb(8, 13, 17), rgb(126, 139, 143));
    canvas.metal_ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 173.0, 4.0,
                      rgb(9, 14, 18), rgb(154, 165, 164));
    canvas.metal_ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 178.0, 3.0,
                      rgb(3, 7, 10), rgb(70, 82, 87));
    canvas.ring(kClockCenterX + 0.5, kClockCenterY + 0.5, 167.0, 1.2,
                rgb(3, 7, 10), 220);

    /* Sixty minute divisions; hour divisions are longer and brighter. */
    for(int32_t i = 0; i < 60; ++i) {
        const double angle = -90.0 + i * 6.0;
        const bool major = i % 5 == 0;
        const Point a = polar(major ? 153.0 : 156.0, angle);
        const Point b = polar(160.0, angle);
        canvas.line(a + Point{1.0, 1.0}, b + Point{1.0, 1.0},
                    major ? 3.0 : 1.8, rgb(0, 3, 5), 180);
        canvas.line(a, b, major ? 2.0 : 1.0,
                    major ? rgb(218, 193, 139) : rgb(133, 151, 155),
                    major ? 250 : 215);
    }

    static const char * numerals[] = {
        "XII", "I", "II", "III", "IV", "V",
        "VI", "VII", "VIII", "IX", "X", "XI",
    };
    for(int32_t hour = 0; hour < 12; ++hour) {
        const Point center = polar(138.0, -90.0 + hour * 30.0);
        draw_roman(canvas, numerals[hour], center.x, center.y);
    }

    for(int32_t i = 0; i < 4; ++i) {
        const Point screw = polar(170.0, 45.0 + i * 90.0);
        draw_screw(canvas, screw.x, screw.y, 3.8);
    }
}

void draw_clock_overlays(uint16_t * pixels, ClockFrameOutput * output)
{
    if(pixels == nullptr) return;
    Canvas canvas(pixels, nullptr, output);
    draw_bridge(canvas, Point{106.5, 112.5}, Point{170.5, 160.5}, false);
    draw_bridge(canvas, Point{212.5, 216.5}, Point{236.5, 248.5}, false);
    draw_bridge(canvas, Point{112.5, 232.5}, Point{160.5, 268.5}, true);
    draw_bridge(canvas, Point{254.5, 144.5}, Point{274.5, 202.5}, false);
    draw_bridge(canvas, Point{274.5, 202.5}, Point{302.5, 174.5}, false);

    for(const ClockGearSpec & spec : kClockGearSpecs) {
        draw_bearing_with_ruby(canvas, spec.x + 0.5, spec.y + 0.5,
                               spec.teeth >= 40 ? 9.0 : 7.5);
    }
    draw_bearing_with_ruby(canvas, kClockBalanceX + 0.5, kClockBalanceY + 0.5, 8.0);
    draw_screw(canvas, 302.5, 174.5, 4.2);
}

void clock_blit_overlays(uint16_t * frame, const ClockOverlayPixel * pixels,
                         std::size_t count, const uint32_t * operations,
                         const uint8_t * damage_mask, ClockFrameOutput * output)
{
    if(frame == nullptr || pixels == nullptr || operations == nullptr) return;
    for(std::size_t i = 0; i < count; ++i) {
        const ClockOverlayPixel & pixel = pixels[i];
        if(pixel.x < 0 || pixel.y < 0 || pixel.x >= kClockWidth || pixel.y >= kClockHeight)
            continue;
        if(damage_mask != nullptr &&
           damage_mask[(pixel.y / kClockDamageCellSize) * kClockDamageColumns +
                       pixel.x / kClockDamageCellSize] == 0) continue;
        for(uint32_t j = 0; j < pixel.operation_count; ++j) {
            const uint32_t rgba = operations[pixel.first_operation + j];
            const uint8_t alpha = static_cast<uint8_t>(rgba >> 24);
            if(alpha == 0) continue;
            const Color source{static_cast<uint8_t>(rgba >> 16),
                               static_cast<uint8_t>(rgba >> 8),
                               static_cast<uint8_t>(rgba)};
            blend_clock_pixel(frame, pixel.x, pixel.y, source, alpha, output);
        }
    }
}

lv_area_t clock_hand_area(ClockHand hand, int32_t angle, const int16_t * sine)
{
    if(sine == nullptr) return clipped_area(0, 0, -1, -1);
    const HandDimensions dimensions = hand_dimensions(hand);
    const HandPoint center{kClockCenterX + 0.5f, kClockCenterY + 0.5f};
    const HandPoint direction = hand_direction<float>(angle, sine);
    const HandPoint tail = center - direction * dimensions.tail_length;
    const HandPoint tip = center + direction * dimensions.length;
    const float padding = hand == ClockHand::Second ? 7.0f : dimensions.width + 5.0f;
    return hand_bounds(tail, tip, padding);
}

lv_area_t clock_draw_hand(uint16_t * frame, ClockHand hand, int32_t angle,
                          const int16_t * sine, const uint8_t * damage_mask,
                          ClockFrameOutput * output)
{
    if(frame == nullptr || sine == nullptr) return clipped_area(0, 0, -1, -1);
    HandCanvas canvas(frame, damage_mask, output);
    const HandDimensions dimensions = hand_dimensions(hand);
    const float length = dimensions.length;
    const float tail_length = dimensions.tail_length;
    const float width = dimensions.width;
    const HandPoint center{kClockCenterX + 0.5f, kClockCenterY + 0.5f};
    const HandPoint direction = hand_direction<float>(angle, sine);
    const HandPoint perpendicular{-direction.y, direction.x};
    Color base = rgb(211, 169, 93);
    Color light = rgb(250, 224, 165);
    Color dark = rgb(70, 48, 23);
    if(hand == ClockHand::Minute) {
        base = rgb(184, 199, 202);
        light = rgb(242, 247, 241);
        dark = rgb(50, 65, 72);
    }
    else if(hand == ClockHand::Second) {
        base = rgb(70, 145, 177);
        light = rgb(174, 220, 229);
        dark = rgb(20, 50, 72);
    }

    const HandPoint tail = center - direction * tail_length;
    const HandPoint shoulder = center + direction * (length - 14.0f);
    const HandPoint tip = center + direction * length;
    const HandPoint shadow{2.0f, 3.0f};
    if(hand == ClockHand::Second) {
        canvas.line(tail + shadow, tip + shadow, 2.4, rgb(0, 3, 6), 155);
        canvas.line(tail, tip, 2.0, dark, 245);
        canvas.line(tail, tip, width, base, 255);
        canvas.line(tail - perpendicular * 0.25, tip - perpendicular * 0.25,
                    0.38, light, 230);
        canvas.circle(tail.x, tail.y, 4.5, dark, 255);
        canvas.circle(tail.x, tail.y, 3.2, base, 255);
        canvas.circle(tail.x - 0.8, tail.y - 0.8, 1.1, light, 220);
        canvas.circle(tip.x, tip.y, 1.25, light, 245);
    }
    else {
        canvas.line(tail + shadow, tip + shadow, width + 2.0, rgb(0, 3, 5), 165);
        canvas.line(tail, center - direction * 4.0f, width * 0.65f, dark, 255);
        canvas.line(center - direction * 4.0f, shoulder, width + 1.5f, dark, 255);
        canvas.line(center - direction * 4.0f, shoulder, width, base, 255);
        canvas.line(shoulder, tip, std::max(1.1f, width * 0.28f), light, 255);
        canvas.line(center + perpendicular * (width * 0.22f),
                    shoulder + perpendicular * (width * 0.22f), 0.8f, light, 215);
        canvas.circle(tail.x, tail.y, width * 0.42f, dark, 255);
        canvas.circle(tail.x, tail.y, width * 0.28f, base, 255);
        canvas.circle(tip.x, tip.y, std::max(1.0f, width * 0.20f), light, 245);
    }

    const float padding = hand == ClockHand::Second ? 7.0f : width + 5.0f;
    return hand_bounds(tail, tip, padding);
}

void clock_draw_hub(uint16_t * frame, const uint8_t * damage_mask,
                    ClockFrameOutput * output)
{
    if(frame == nullptr) return;
    HandCanvas canvas(frame, damage_mask, output);
    const float x = kClockCenterX + 0.5f;
    const float y = kClockCenterY + 0.5f;
    canvas.circle(x + 2.0f, y + 3.0f, 16.0f, rgb(0, 2, 4), 170);
    canvas.circle(x, y, 14.0f, rgb(20, 28, 32), 255);
    canvas.metal_ring(x, y, 12.0f, 2.2f, rgb(42, 52, 57), rgb(211, 219, 214));
    canvas.circle(x, y, 9.0f, rgb(60, 72, 77), 255);
    canvas.ring(x, y, 7.0f, 1.2f, rgb(196, 151, 79), 250);
    draw_ruby(canvas, x, y, 4.2f);
}

lv_area_t clock_hub_area()
{
    return clipped_area(160.0, 160.0, 200.0, 200.0);
}

lv_area_t clock_gear_area(int32_t index)
{
    if(index < 0 || index >= kClockGearCount) return clipped_area(0, 0, -1, -1);
    const ClockGearSpec & spec = kClockGearSpecs[index];
    const int32_t extent = spec.teeth + 5;
    return clipped_area(spec.x - extent, spec.y - extent,
                        spec.x + extent, spec.y + extent);
}

lv_area_t clock_balance_area()
{
    const int32_t extent = kClockBalanceRadius + 4;
    return clipped_area(kClockBalanceX - extent, kClockBalanceY - extent,
                        kClockBalanceX + extent, kClockBalanceY + extent);
}

} /* namespace winter */
