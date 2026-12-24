#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace winter {
namespace {

constexpr int kWidth = 360;
constexpr int kHeight = 360;
constexpr double kPi = 3.14159265358979323846;

struct Point {
    int x;
    int y;
};

Color color(int r, int g, int b)
{
    return Color{static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)};
}

Color mix(Color a, Color b, int amount)
{
    amount = std::max(0, std::min(1024, amount));
    return Color{
        static_cast<uint8_t>(a.r + (static_cast<int>(b.r) - a.r) * amount / 1024),
        static_cast<uint8_t>(a.g + (static_cast<int>(b.g) - a.g) * amount / 1024),
        static_cast<uint8_t>(a.b + (static_cast<int>(b.b) - a.b) * amount / 1024)};
}

class Canvas {
public:
    explicit Canvas(uint16_t * pixels) : pixels_(pixels) {}

    void vertical_gradient(int x1, int y1, int x2, int y2, Color top, Color bottom)
    {
        if(y2 <= y1) return;
        for(int y = std::max(0, y1); y <= std::min(kHeight - 1, y2); ++y) {
            const int amount = (y - y1) * 1024 / (y2 - y1);
            const Color row = mix(top, bottom, amount);
            for(int x = std::max(0, x1); x <= std::min(kWidth - 1, x2); ++x) {
                /* A tiny ordered dither keeps the large night-sky gradient smooth
                 * after quantization to RGB565. */
                const int dither = ((x & 3) + ((y & 3) << 1)) % 4 - 1;
                blend(x, y, Color{static_cast<uint8_t>(std::max(0, std::min(255, row.r + dither))),
                                  static_cast<uint8_t>(std::max(0, std::min(255, row.g + dither))),
                                  static_cast<uint8_t>(std::max(0, std::min(255, row.b + dither)))});
            }
        }
    }

    void radial_glow(int cx, int cy, int radius, Color tint, int strength)
    {
        for(int y = std::max(0, cy - radius); y <= std::min(kHeight - 1, cy + radius); ++y) {
            for(int x = std::max(0, cx - radius); x <= std::min(kWidth - 1, cx + radius); ++x) {
                const double dx = x - cx;
                const double dy = y - cy;
                const double distance = std::sqrt(dx * dx + dy * dy);
                if(distance >= radius) continue;
                const double fade = 1.0 - distance / radius;
                blend(x, y, tint, static_cast<int>(strength * fade * fade));
            }
        }
    }

    void circle(int cx, int cy, double radius, Color tint, int alpha = 255)
    {
        const int extent = static_cast<int>(std::ceil(radius + 1.0));
        for(int y = std::max(0, cy - extent); y <= std::min(kHeight - 1, cy + extent); ++y) {
            for(int x = std::max(0, cx - extent); x <= std::min(kWidth - 1, cx + extent); ++x) {
                const double distance = std::hypot(x - cx, y - cy);
                const double coverage = std::max(0.0, std::min(1.0, radius + 0.5 - distance));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void ellipse(int cx, int cy, double rx, double ry, Color tint, int alpha = 255)
    {
        const int extent_x = static_cast<int>(std::ceil(rx + 1.0));
        const int extent_y = static_cast<int>(std::ceil(ry + 1.0));
        for(int y = std::max(0, cy - extent_y); y <= std::min(kHeight - 1, cy + extent_y); ++y) {
            for(int x = std::max(0, cx - extent_x); x <= std::min(kWidth - 1, cx + extent_x); ++x) {
                const double dx = (x - cx) / rx;
                const double dy = (y - cy) / ry;
                const double distance = std::sqrt(dx * dx + dy * dy);
                const double coverage = std::max(0.0, std::min(1.0, (1.0 - distance) *
                                                                    std::min(rx, ry) + 0.5));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void ring(int cx, int cy, double radius, double width, Color tint, int alpha = 255)
    {
        const int extent = static_cast<int>(std::ceil(radius + width));
        for(int y = std::max(0, cy - extent); y <= std::min(kHeight - 1, cy + extent); ++y) {
            for(int x = std::max(0, cx - extent); x <= std::min(kWidth - 1, cx + extent); ++x) {
                const double distance = std::hypot(x - cx, y - cy);
                const double coverage = std::max(0.0, std::min(1.0,
                    width * 0.5 + 0.5 - std::fabs(distance - radius)));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void rect(int x1, int y1, int x2, int y2, Color tint, int alpha = 255)
    {
        for(int y = std::max(0, y1); y <= std::min(kHeight - 1, y2); ++y) {
            for(int x = std::max(0, x1); x <= std::min(kWidth - 1, x2); ++x) {
                blend(x, y, tint, alpha);
            }
        }
    }

    void polygon(const Point * points, std::size_t count, Color tint, int alpha = 255)
    {
        if(count < 3) return;
        int min_x = points[0].x;
        int max_x = points[0].x;
        int min_y = points[0].y;
        int max_y = points[0].y;
        for(std::size_t i = 1; i < count; ++i) {
            min_x = std::min(min_x, points[i].x);
            max_x = std::max(max_x, points[i].x);
            min_y = std::min(min_y, points[i].y);
            max_y = std::max(max_y, points[i].y);
        }

        /* Four samples per pixel give the small roof and branch edges a soft
         * finish without a second, full-size supersampled frame buffer. */
        for(int y = std::max(0, min_y); y <= std::min(kHeight - 1, max_y); ++y) {
            for(int x = std::max(0, min_x); x <= std::min(kWidth - 1, max_x); ++x) {
                int inside = 0;
                for(int sy = 0; sy < 2; ++sy) {
                    for(int sx = 0; sx < 2; ++sx) {
                        const double px = x + 0.25 + sx * 0.5;
                        const double py = y + 0.25 + sy * 0.5;
                        bool hit = false;
                        for(std::size_t i = 0, j = count - 1; i < count; j = i++) {
                            const double xi = points[i].x;
                            const double yi = points[i].y;
                            const double xj = points[j].x;
                            const double yj = points[j].y;
                            if(((yi > py) != (yj > py)) &&
                               (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
                                hit = !hit;
                            }
                        }
                        if(hit) ++inside;
                    }
                }
                if(inside != 0) blend(x, y, tint, alpha * inside / 4);
            }
        }
    }

    void line(Point a, Point b, double width, Color tint, int alpha = 255)
    {
        const double dx = b.x - a.x;
        const double dy = b.y - a.y;
        const double length_squared = dx * dx + dy * dy;
        const int pad = static_cast<int>(std::ceil(width * 0.5 + 1.0));
        const int min_x = std::max(0, std::min(a.x, b.x) - pad);
        const int max_x = std::min(kWidth - 1, std::max(a.x, b.x) + pad);
        const int min_y = std::max(0, std::min(a.y, b.y) - pad);
        const int max_y = std::min(kHeight - 1, std::max(a.y, b.y) + pad);
        for(int y = min_y; y <= max_y; ++y) {
            for(int x = min_x; x <= max_x; ++x) {
                double t = 0.0;
                if(length_squared > 0.0) {
                    t = ((x - a.x) * dx + (y - a.y) * dy) / length_squared;
                    t = std::max(0.0, std::min(1.0, t));
                }
                const double nearest_x = a.x + t * dx;
                const double nearest_y = a.y + t * dy;
                const double distance = std::hypot(x - nearest_x, y - nearest_y);
                const double coverage = std::max(0.0, std::min(1.0, width * 0.5 + 0.5 - distance));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void arc(int cx, int cy, double radius, int start_degrees, int end_degrees,
             double width, Color tint, int alpha = 255)
    {
        Point previous{cx + static_cast<int>(radius * std::cos(start_degrees * kPi / 180.0)),
                       cy + static_cast<int>(radius * std::sin(start_degrees * kPi / 180.0))};
        for(int angle = start_degrees + 3; angle <= end_degrees; angle += 3) {
            const Point next{cx + static_cast<int>(radius * std::cos(angle * kPi / 180.0)),
                             cy + static_cast<int>(radius * std::sin(angle * kPi / 180.0))};
            line(previous, next, width, tint, alpha);
            previous = next;
        }
    }

    void circle_clip(int cx, int cy, int radius)
    {
        clip_ = true;
        clip_x_ = cx;
        clip_y_ = cy;
        clip_radius_ = radius;
    }

    void clear_clip() { clip_ = false; }

    /* Used for the existing cabin/path artwork so its carefully composed
     * shapes can be moved as a unit without another framebuffer. */
    void set_offset(int x, int y)
    {
        offset_x_ = x;
        offset_y_ = y;
    }

private:
    void blend(int x, int y, Color tint, int alpha = 255)
    {
        x += offset_x_;
        y += offset_y_;
        if(alpha <= 0 || x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
        if(clip_) {
            const int dx = x - clip_x_;
            const int dy = y - clip_y_;
            if(dx * dx + dy * dy > clip_radius_ * clip_radius_) return;
        }
        alpha = std::min(255, alpha);
        blend_pixel(&pixels_[y * kWidth + x], tint, static_cast<uint8_t>(alpha));
    }

    uint16_t * pixels_;
    bool clip_ = false;
    int clip_x_ = 0;
    int clip_y_ = 0;
    int clip_radius_ = 0;
    int offset_x_ = 0;
    int offset_y_ = 0;
};

uint32_t next_random(uint32_t & state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

void draw_stars(Canvas & canvas)
{
    uint32_t state = 0x91e10da5u;
    for(int i = 0; i < 78; ++i) {
        const int x = 12 + static_cast<int>(next_random(state) % 336);
        const int y = 8 + static_cast<int>(next_random(state) % 235);
        const int moon_dx = x - 270;
        const int moon_dy = y - 82;
        const int globe_dx = x - 180;
        const int globe_dy = y - 180;
        if(moon_dx * moon_dx + moon_dy * moon_dy < 38 * 38) continue;
        if(globe_dx * globe_dx + globe_dy * globe_dy > 176 * 176) continue;
        const bool bright = i % 9 == 0;
        canvas.circle(x, y, bright ? 1.15 : 0.65,
                      bright ? color(225, 235, 218) : color(157, 190, 211),
                      bright ? 220 : 105 + static_cast<int>(next_random(state) % 75));
        if(bright) {
            canvas.line({x - 3, y}, {x + 3, y}, 0.8, color(190, 216, 224), 95);
            canvas.line({x, y - 3}, {x, y + 3}, 0.8, color(190, 216, 224), 95);
        }
    }
}

void draw_moon(Canvas & canvas)
{
    canvas.radial_glow(270, 82, 78, color(112, 151, 177), 52);
    canvas.circle(270, 82, 24.0, color(244, 231, 190));
    canvas.circle(262, 74, 5.0, color(211, 207, 181), 32);
    canvas.circle(278, 91, 7.0, color(205, 202, 178), 25);
    canvas.circle(279, 70, 3.5, color(211, 207, 181), 28);
    canvas.circle(260, 94, 3.0, color(211, 207, 181), 22);
    canvas.arc(270, 82, 23.0, 195, 285, 1.2, color(255, 248, 213), 150);
}

void draw_mountains(Canvas & canvas)
{
    const Point far[] = {
        {0, 278}, {38, 238}, {70, 250}, {112, 196}, {151, 237},
        {184, 211}, {218, 247}, {257, 202}, {292, 239}, {326, 211},
        {360, 255}, {360, 340}, {0, 340}};
    canvas.polygon(far, sizeof(far) / sizeof(far[0]), color(43, 75, 99));

    const Point far_cap_1[] = {{112, 196}, {94, 219}, {105, 213}, {112, 222}, {121, 212}, {131, 220}};
    const Point far_cap_2[] = {{257, 202}, {239, 225}, {250, 219}, {257, 228}, {267, 218}, {277, 225}};
    const Point far_cap_3[] = {{184, 211}, {169, 232}, {180, 226}, {186, 234}, {195, 225}, {202, 232}};
    const Point far_cap_4[] = {{326, 211}, {311, 232}, {322, 226}, {328, 234}, {337, 225}, {344, 232}};
    canvas.polygon(far_cap_1, 6, color(145, 171, 185), 210);
    canvas.polygon(far_cap_2, 6, color(145, 171, 185), 210);
    canvas.polygon(far_cap_3, 6, color(145, 171, 185), 185);
    canvas.polygon(far_cap_4, 6, color(145, 171, 185), 185);

    const Point middle[] = {
        {0, 296}, {52, 263}, {91, 280}, {143, 238}, {184, 276},
        {226, 246}, {269, 280}, {316, 252}, {360, 286}, {360, 350}, {0, 350}};
    canvas.polygon(middle, sizeof(middle) / sizeof(middle[0]), color(35, 70, 88));
    const Point middle_cap[] = {{143, 238}, {123, 264}, {137, 256}, {144, 266}, {154, 255}, {163, 262}};
    canvas.polygon(middle_cap, 6, color(157, 184, 194), 205);
    const Point middle_cap_2[] = {{226, 246}, {208, 270}, {220, 263}, {227, 273}, {237, 262}, {246, 268}};
    canvas.polygon(middle_cap_2, 6, color(157, 184, 194), 190);
}

void draw_ground(Canvas & canvas)
{
    const Point back_hill[] = {
        {0, 292}, {55, 278}, {105, 288}, {157, 273}, {211, 285},
        {265, 270}, {318, 282}, {360, 274}, {360, 360}, {0, 360}};
    canvas.polygon(back_hill, sizeof(back_hill) / sizeof(back_hill[0]), color(164, 193, 205));
    const Point front_hill[] = {
        {0, 319}, {66, 302}, {124, 315}, {181, 296}, {237, 311},
        {292, 293}, {360, 306}, {360, 360}, {0, 360}};
    canvas.polygon(front_hill, sizeof(front_hill) / sizeof(front_hill[0]), color(211, 226, 230));
    canvas.line({2, 319}, {66, 302}, 2.0, color(137, 174, 193), 100);
    canvas.line({66, 302}, {124, 315}, 2.0, color(137, 174, 193), 80);
    canvas.line({181, 296}, {237, 311}, 2.0, color(137, 174, 193), 85);
    canvas.line({292, 293}, {358, 306}, 2.0, color(137, 174, 193), 85);
}

void draw_path(Canvas & canvas)
{
    canvas.set_offset(-5, 28);
    const Point path[] = {{183, 275}, {198, 275}, {222, 329}, {148, 329}};
    canvas.polygon(path, 4, color(142, 174, 190), 150);
    const Point path_center[] = {{187, 277}, {195, 277}, {208, 329}, {163, 329}};
    canvas.polygon(path_center, 4, color(218, 231, 233), 220);
    canvas.ellipse(177, 294, 4.0, 2.0, color(151, 181, 195), 100);
    canvas.ellipse(197, 305, 4.5, 2.2, color(151, 181, 195), 90);
    canvas.set_offset(0, 0);
}

void draw_distant_pine(Canvas & canvas, int cx, int base_y, int height, int width)
{
    canvas.rect(cx - 1, base_y - 9, cx + 1, base_y, color(42, 54, 57));
    for(int tier = 0; tier < 3; ++tier) {
        const int top = base_y - height + tier * height / 5;
        const int bottom = top + height * 2 / 3;
        const int half = width * (tier + 1) / 5;
        const Point triangle[] = {{cx, top}, {cx - half, bottom}, {cx + half, bottom}};
        canvas.polygon(triangle, 3, color(28, 65, 70));
        canvas.line({cx - half + 2, bottom - 2}, {cx + half - 2, bottom - 2},
                    1.5, color(137, 169, 179), 170);
    }
}

void draw_distant_trees(Canvas & canvas)
{
    draw_distant_pine(canvas,  28, 292,  48, 28);
    draw_distant_pine(canvas,  88, 294,  58, 31);
    draw_distant_pine(canvas, 129, 288,  44, 24);
    draw_distant_pine(canvas, 239, 286,  46, 25);
    draw_distant_pine(canvas, 282, 294,  60, 32);
    draw_distant_pine(canvas, 337, 296,  50, 27);
}

void draw_pine(Canvas & canvas, int cx, int base_y, int height, int width)
{
    canvas.rect(cx - 4, base_y - 22, cx + 4, base_y, color(60, 43, 35));
    canvas.rect(cx - 2, base_y - 22, cx + 1, base_y, color(104, 69, 48));

    constexpr int tiers = 6;
    for(int tier = tiers - 1; tier >= 0; --tier) {
        const int top = base_y - height + tier * height * 12 / 100;
        const int bottom = top + height * 32 / 100;
        const int half = width * (20 + 80 * tier / (tiers - 1)) / 200;
        const int tip_x = cx + ((tier * 5 + cx) % 5) - 2;
        const Point tip{tip_x, top};
        const Point branches[] = {
            tip,
            {cx + half / 4, top + height * 10 / 100},
            {cx + half / 5, top + height * 13 / 100},
            {cx + half * 7 / 10, bottom - 5},
            {cx + half * 12 / 25, bottom - 3},
            {cx + half, bottom},
            {cx + half * 9 / 20, bottom + 2},
            {cx, bottom + 4},
            {cx - half * 9 / 20, bottom + 2},
            {cx - half, bottom},
            {cx - half * 12 / 25, bottom - 3},
            {cx - half * 7 / 10, bottom - 5},
            {cx - half / 5, top + height * 13 / 100},
            {cx - half / 4, top + height * 10 / 100}};
        canvas.polygon(branches, sizeof(branches) / sizeof(branches[0]),
                       tier % 2 == 0 ? color(18, 60, 55) : color(22, 68, 59));

        const Color snow = color(218, 232, 233);
        const Color snow_shade = color(177, 207, 216);
        /* Snow sits on the upper slopes and branch tips, leaving irregular
         * dark needles visible between the white layers. */
        canvas.line(tip, {cx - half * 7 / 10, bottom - 5}, 3.4, snow, 235);
        canvas.line(tip, {cx + half * 7 / 10, bottom - 5}, 3.4, snow, 235);
        canvas.line({cx - half * 7 / 10, bottom - 5}, {cx - half, bottom - 1}, 3.0, snow, 235);
        canvas.line({cx + half * 7 / 10, bottom - 5}, {cx + half, bottom - 1}, 3.0, snow, 235);
        canvas.line({cx - half, bottom - 1}, {cx - half * 12 / 25, bottom - 3}, 2.2, snow_shade, 210);
        canvas.line({cx + half, bottom - 1}, {cx + half * 12 / 25, bottom - 3}, 2.2, snow_shade, 210);
        canvas.line({cx - half * 9 / 20, bottom + 1}, {cx, bottom + 2}, 1.6, snow_shade, 180);
        canvas.line({cx, bottom + 2}, {cx + half * 9 / 20, bottom + 1}, 1.6, snow_shade, 180);
        const Point cap[] = {{tip_x, top - 2}, {cx - half / 4, top + height * 10 / 100},
                             {tip_x, top + height * 7 / 100}, {cx + half / 4, top + height * 10 / 100}};
        canvas.polygon(cap, 4, color(235, 241, 237), 240);
    }
    canvas.ellipse(cx, base_y, width * 0.43, 7.0, color(224, 235, 235));
    canvas.ellipse(cx - width * 0.18, base_y + 2, width * 0.25, 4.0, color(157, 190, 202), 100);
}

void draw_foreground_trees(Canvas & canvas)
{
    draw_pine(canvas,  54, 326, 190, 116);
    draw_pine(canvas, 310, 328, 202, 120);
    draw_pine(canvas, 111, 306,  94,  58);
    draw_pine(canvas, 253, 304,  82,  52);
}

void draw_cabin(Canvas & canvas)
{
    /* Keep the original cabin artwork intact, but place it lower in the
     * expanded landscape. The offset is applied while blending, not by a
     * temporary full-screen image. */
    canvas.set_offset(-5, 28);

    /* Chimney smoke is deliberately soft and sparse, like a small painted
     * illustration rather than a particle effect. */
    canvas.line({218, 199}, {224, 184}, 5.0, color(137, 159, 171), 38);
    canvas.line({224, 184}, {217, 169}, 6.0, color(137, 159, 171), 32);
    canvas.line({217, 169}, {225, 153}, 5.0, color(137, 159, 171), 25);
    canvas.circle(226, 151, 5.0, color(151, 171, 181), 24);

    canvas.rect(211, 197, 224, 226, color( 60, 45, 40));
    canvas.rect(214, 200, 221, 224, color(112, 70, 53));
    canvas.rect(208, 194, 227, 200, color(218, 229, 230));
    canvas.line({211, 197}, {224, 197}, 2.0, color(244, 242, 224), 220);

    canvas.rect(150, 225, 231, 279, color(91, 58, 45));
    canvas.rect(218, 226, 231, 279, color(65, 44, 40));
    for(int y = 232; y < 278; y += 7) {
        canvas.line({151, y}, {230, y}, 1.0, color(49, 37, 35), 150);
        canvas.line({153, y + 1}, {217, y + 1}, 1.0, color(137, 87, 57), 90);
    }
    canvas.rect(148, 224, 154, 280, color(55, 39, 36));
    canvas.rect(227, 224, 233, 280, color(48, 35, 34));

    canvas.radial_glow(165, 247, 34, color(255, 174,  70), 72);
    canvas.radial_glow(211, 247, 34, color(255, 174,  70), 72);

    const Point roof[] = {{136, 229}, {190, 186}, {244, 229}, {235, 238}, {190, 201}, {145, 238}};
    canvas.polygon(roof, 6, color( 50,  40, 38));
    const Point roof_snow[] = {{133, 226}, {190, 180}, {247, 226}, {237, 233}, {190, 193}, {143, 233}};
    canvas.polygon(roof_snow, 6, color(226, 235, 234));
    canvas.line({143, 229}, {190, 185}, 2.0, color(248, 245, 226), 220);
    canvas.line({190, 185}, {237, 229}, 2.0, color(188, 211, 219), 180);
    canvas.line({145, 235}, {190, 201}, 2.0, color(126, 157, 174), 150);
    canvas.line({190, 201}, {235, 235}, 2.0, color(126, 157, 174), 150);

    /* Warm windows and their wooden cross frames. */
    canvas.rect(156, 236, 177, 259, color( 40, 31, 31));
    canvas.rect(159, 239, 174, 256, color(255, 190, 88));
    canvas.rect(161, 241, 172, 253, color(255, 215, 126));
    canvas.rect(165, 239, 167, 256, color( 90, 57, 39));
    canvas.rect(159, 246, 174, 248, color( 90, 57, 39));
    canvas.rect(157, 258, 177, 262, color( 70, 46, 37));
    canvas.line({157, 258}, {177, 258}, 2.0, color(229, 235, 229), 230);

    canvas.rect(202, 236, 223, 259, color( 40, 31, 31));
    canvas.rect(205, 239, 220, 256, color(255, 190, 88));
    canvas.rect(207, 241, 218, 253, color(255, 215, 126));
    canvas.rect(211, 239, 213, 256, color( 90, 57, 39));
    canvas.rect(205, 246, 220, 248, color( 90, 57, 39));
    canvas.rect(202, 258, 223, 262, color( 70, 46, 37));
    canvas.line({202, 258}, {223, 258}, 2.0, color(229, 235, 229), 230);

    canvas.rect(181, 242, 200, 279, color( 50, 36, 33));
    canvas.rect(184, 245, 197, 279, color( 90,  50, 38));
    canvas.circle(190, 253, 4.0, color(255, 199, 103));
    canvas.ring(190, 265, 5.0, 2.0, color( 30,  70,  50), 255);
    canvas.circle(193, 262, 1.4, color(178,  50, 48));
    canvas.circle(197, 269, 1.2, color(225, 178,  90));

    canvas.rect(147, 277, 234, 283, color( 90, 105, 108));
    for(int x = 151; x < 231; x += 13) {
        canvas.line({x, 278}, {x + 9, 278}, 1.0, color( 50, 66, 72), 160);
        canvas.line({x + 4, 281}, {x + 13, 281}, 1.0, color( 50, 66, 72), 130);
    }
    canvas.line({148, 277}, {233, 277}, 2.0, color(231, 238, 233), 230);

    /* A tiny string of colored lights follows the snowy roof. */
    const Point lights[] = {{151, 220}, {166, 207}, {181, 195}, {201, 196}, {217, 208}, {232, 221}};
    const Color light_colors[] = {
        color(255, 204, 111), color(220,  90,  70), color(255, 220, 139),
        color(160, 205, 155), color(255, 204, 111), color(220,  90,  70)};
    for(std::size_t i = 0; i < sizeof(lights) / sizeof(lights[0]); ++i) {
        canvas.circle(lights[i].x, lights[i].y, 4.0, light_colors[i],  30);
        canvas.circle(lights[i].x, lights[i].y, 1.7, light_colors[i], 245);
    }
    canvas.set_offset(0, 0);
}

void draw_ground_details(Canvas & canvas)
{
    canvas.set_offset(-5, 28);
    canvas.ellipse(111, 288, 24.0, 6.0, color(233, 240, 238), 180);
    canvas.ellipse(263, 286, 27.0, 6.0, color(233, 240, 238), 170);
    canvas.ellipse(67, 296, 30.0, 7.0, color(229, 238, 237), 160);
    canvas.ellipse(305, 299, 31.0, 7.0, color(229, 238, 237), 160);
    for(int i = 0; i < 18; ++i) {
        const int x =  30 + (i * 47) % 300;
        const int y = 268 + (i * 17) %  30;
        canvas.circle(x, y, 0.8, color(248, 248, 232), 150);
    }
    canvas.set_offset(0, 0);
}

void draw_glass(Canvas & canvas)
{
    /* The physical bezel is the frame. Only a few faint, hairline reflections
     * remain near the edge; there is no drawn wooden base or thick ring. */
    canvas.arc(180, 180, 174, 190, 250, 1.2, color(184, 218, 229), 70);
    canvas.arc(180, 180, 173, 198, 232, 0.8, color(225, 241, 240), 45);
    canvas.arc(180, 180, 174, 12, 48, 1.0, color(110, 153, 177), 45);
    canvas.arc(180, 180, 173, 28, 43, 0.8, color(184, 211, 219), 35);
}

} /* namespace */

void render_scene(uint16_t * pixels)
{
    Canvas canvas(pixels);
    canvas.vertical_gradient(0, 0, 359, 359, color(3, 8, 18), color(8, 18, 31));
    canvas.radial_glow(180, 180, 220, color(19, 42, 65), 35);

    /* Use the whole circular panel for the winter scene. The outer bezel is
     * supplied by the device, so the artwork stops at the display edge. */
    canvas.circle_clip(180, 180, 180);
    canvas.vertical_gradient(0, 0, 359, 250, color(5, 17, 39), color(20, 49, 79));
    canvas.vertical_gradient(0, 250, 359, 360, color(20, 49, 79), color(90, 119, 134));
    canvas.radial_glow(270, 82, 90, color(112, 151, 177), 42);
    draw_stars(canvas);
    draw_moon(canvas);
    draw_mountains(canvas);
    draw_distant_trees(canvas);
    draw_ground(canvas);
    draw_path(canvas);
    draw_cabin(canvas);
    draw_foreground_trees(canvas);
    draw_ground_details(canvas);
    canvas.clear_clip();

    draw_glass(canvas);

    /* Keep the unused corners dark even on a rectangular physical panel.
     * This is initialization-only work; moving snow stays inside the circle. */
    const Color outside = color(3, 8, 15);
    for(int y = 0; y < kHeight; ++y) {
        for(int x = 0; x < kWidth; ++x) {
            const double dx = x - 179.5;
            const double dy = y - 179.5;
            if(dx * dx + dy * dy > 180.0 * 180.0) {
                pixels[y * kWidth + x] = pack_color(outside);
            }
        }
    }
}

} /* namespace winter */
