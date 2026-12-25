#include "instrument_scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace winter {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSegmentPitchDegrees = 240.0 / kInstrumentPrefillSegmentCount;
constexpr double kSegmentGapDegrees = 1.1;
constexpr double kSegmentCoreCenterRadius =
    (kInstrumentSegmentCoreInnerRadius + kInstrumentSegmentCoreOuterRadius) * 0.5;
constexpr double kSegmentGlowCenterRadius =
    (kInstrumentSegmentGlowInnerRadius + kInstrumentSegmentGlowOuterRadius) * 0.5;

struct Point {
    double x;
    double y;
};

Color color(int r, int g, int b)
{
    return Color{static_cast<uint8_t>(std::max(0, std::min(255, r))),
                 static_cast<uint8_t>(std::max(0, std::min(255, g))),
                 static_cast<uint8_t>(std::max(0, std::min(255, b)))};
}

Color adjust(Color value, int amount)
{
    return color(value.r + amount, value.g + amount, value.b + amount);
}

Color mix(Color a, Color b, double amount)
{
    amount = std::max(0.0, std::min(1.0, amount));
    return color(static_cast<int>(a.r + (static_cast<int>(b.r) - a.r) * amount),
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

Point polar(double radius, double degrees)
{
    const double radians = degrees * kPi / 180.0;
    return Point{kInstrumentCenterX + radius * std::cos(radians),
                 kInstrumentCenterY + radius * std::sin(radians)};
}

/* A compact, locally defined 5x7 font. Bits 4..0 are columns left to right. */
struct Glyph {
    char character;
    uint8_t rows[7];
};

constexpr Glyph kGlyphs[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'-', {0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04}},
    {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
    {'0', {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}},
    {'1', {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}},
    {'2', {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f}},
    {'3', {0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e}},
    {'4', {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}},
    {'5', {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}},
    {'6', {0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e}},
    {'7', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}},
    {'9', {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c}},
    {'A', {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
    {'B', {0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e}},
    {'C', {0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e}},
    {'D', {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e}},
    {'E', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}},
    {'F', {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10}},
    {'G', {0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f}},
    {'H', {0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11}},
    {'I', {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1f}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0c}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f}},
    {'M', {0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x19, 0x15, 0x13, 0x13, 0x11}},
    {'O', {0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}},
    {'P', {0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10}},
    {'Q', {0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d}},
    {'R', {0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11}},
    {'S', {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e}},
    {'T', {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a}},
    {'X', {0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f}},
    /* The unit is written as tok/s rather than TOK/S. */
    {'t', {0x04, 0x04, 0x1f, 0x04, 0x04, 0x05, 0x02}},
    {'o', {0x00, 0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e}},
    {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}},
    {'s', {0x00, 0x00, 0x0f, 0x10, 0x0e, 0x01, 0x1e}},
    {'?', {0x0e, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
};

const uint8_t * glyph_rows(char character)
{
    for(const Glyph & glyph : kGlyphs) {
        if(glyph.character == character) return glyph.rows;
    }
    if(character >= 'a' && character <= 'z') {
        const char upper = static_cast<char>(character - 'a' + 'A');
        for(const Glyph & glyph : kGlyphs) {
            if(glyph.character == upper) return glyph.rows;
        }
    }
    return kGlyphs[sizeof(kGlyphs) / sizeof(kGlyphs[0]) - 1].rows;
}

int text_width(const char * text, uint8_t scale)
{
    if(text == nullptr || scale == 0) return 0;
    int count = 0;
    for(const char * cursor = text; *cursor != '\0'; ++cursor) ++count;
    if(count == 0) return 0;
    return (count * 6 - 1) * scale;
}

/* Fixed-size formatting keeps runtime number drawing allocation-free. */
int format_unsigned(uint32_t value, char * buffer, std::size_t capacity)
{
    if(buffer == nullptr || capacity == 0) return 0;
    char reverse[16];
    int count = 0;
    do {
        reverse[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while(value != 0 && count < static_cast<int>(sizeof(reverse)));
    if(count + 1 > static_cast<int>(capacity)) {
        buffer[0] = '\0';
        return 0;
    }
    for(int i = 0; i < count; ++i) buffer[i] = reverse[count - i - 1];
    buffer[count] = '\0';
    return count;
}

class Canvas {
public:
    explicit Canvas(uint16_t * pixels) : pixels_(pixels) {}

    void set_circle_clip(int cx, int cy, int radius)
    {
        clip_ = true;
        clip_x_ = cx;
        clip_y_ = cy;
        clip_radius_ = radius;
    }

    void set_rect_clip(InstrumentRect rect)
    {
        rect_clip_ = true;
        clip_rect_ = rect;
    }

    void blend(int x, int y, Color tint, int alpha = 255)
    {
        if(pixels_ == nullptr || alpha <= 0 || x < 0 || y < 0 ||
           x >= kInstrumentWidth || y >= kInstrumentHeight) return;
        if(clip_) {
            const int dx = x - clip_x_;
            const int dy = y - clip_y_;
            if(dx * dx + dy * dy > clip_radius_ * clip_radius_) return;
        }
        if(rect_clip_ && (x < clip_rect_.x || y < clip_rect_.y ||
                          x >= clip_rect_.x + clip_rect_.width ||
                          y >= clip_rect_.y + clip_rect_.height)) return;
        alpha = std::min(255, alpha);
        blend_pixel(&pixels_[y * kInstrumentWidth + x], tint,
                    static_cast<uint8_t>(alpha));
    }

    void rect(int x1, int y1, int x2, int y2, Color tint, int alpha = 255)
    {
        for(int y = std::max(0, y1); y <= std::min(kInstrumentHeight - 1, y2); ++y) {
            for(int x = std::max(0, x1); x <= std::min(kInstrumentWidth - 1, x2); ++x) {
                blend(x, y, tint, alpha);
            }
        }
    }

    void circle(double cx, double cy, double radius, Color tint, int alpha = 255)
    {
        const int extent = static_cast<int>(std::ceil(radius + 1.0));
        for(int y = std::max(0, static_cast<int>(std::floor(cy)) - extent);
            y <= std::min(kInstrumentHeight - 1, static_cast<int>(std::ceil(cy)) + extent); ++y) {
            for(int x = std::max(0, static_cast<int>(std::floor(cx)) - extent);
                x <= std::min(kInstrumentWidth - 1, static_cast<int>(std::ceil(cx)) + extent); ++x) {
                const double distance = std::hypot(x + 0.5 - cx, y + 0.5 - cy);
                const double coverage = std::max(0.0, std::min(1.0, radius + 0.5 - distance));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void ring(double radius, double width, Color tint, int alpha = 255)
    {
        const int extent = static_cast<int>(std::ceil(radius + width));
        for(int y = kInstrumentCenterY - extent; y <= kInstrumentCenterY + extent; ++y) {
            for(int x = kInstrumentCenterX - extent; x <= kInstrumentCenterX + extent; ++x) {
                const double distance = std::hypot(x + 0.5 - kInstrumentCenterX,
                                                   y + 0.5 - kInstrumentCenterY);
                const double coverage = std::max(0.0, std::min(1.0,
                    width * 0.5 + 0.5 - std::fabs(distance - radius)));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void metal_ring(double radius, double width, Color dark, Color light)
    {
        const int extent = static_cast<int>(std::ceil(radius + width));
        for(int y = kInstrumentCenterY - extent; y <= kInstrumentCenterY + extent; ++y) {
            for(int x = kInstrumentCenterX - extent; x <= kInstrumentCenterX + extent; ++x) {
                const double dx = x + 0.5 - kInstrumentCenterX;
                const double dy = y + 0.5 - kInstrumentCenterY;
                const double distance = std::hypot(dx, dy);
                if(distance < 0.001) continue;
                const double coverage = std::max(0.0, std::min(1.0,
                    width * 0.5 + 0.5 - std::fabs(distance - radius)));
                if(coverage <= 0.0) continue;
                const double illumination = std::max(0.0, std::min(1.0,
                    0.50 - 0.30 * dx / distance - 0.42 * dy / distance));
                Color tint = mix(dark, light, illumination);
                tint = adjust(tint, static_cast<int>(hash(x, y) & 3u) - 1);
                blend(x, y, tint, static_cast<int>(255.0 * coverage));
            }
        }
    }

    void line(Point a, Point b, double width, Color tint, int alpha = 255)
    {
        const double dx = b.x - a.x;
        const double dy = b.y - a.y;
        const double length_squared = dx * dx + dy * dy;
        const int pad = static_cast<int>(std::ceil(width * 0.5 + 2.0));
        const int min_x = std::max(0, static_cast<int>(std::floor(std::min(a.x, b.x))) - pad);
        const int max_x = std::min(kInstrumentWidth - 1,
                                   static_cast<int>(std::ceil(std::max(a.x, b.x))) + pad);
        const int min_y = std::max(0, static_cast<int>(std::floor(std::min(a.y, b.y))) - pad);
        const int max_y = std::min(kInstrumentHeight - 1,
                                   static_cast<int>(std::ceil(std::max(a.y, b.y))) + pad);
        for(int y = min_y; y <= max_y; ++y) {
            for(int x = min_x; x <= max_x; ++x) {
                double t = 0.0;
                if(length_squared > 0.0) {
                    t = ((x + 0.5 - a.x) * dx + (y + 0.5 - a.y) * dy) / length_squared;
                    t = std::max(0.0, std::min(1.0, t));
                }
                const double nearest_x = a.x + t * dx;
                const double nearest_y = a.y + t * dy;
                const double distance = std::hypot(x + 0.5 - nearest_x, y + 0.5 - nearest_y);
                const double coverage = std::max(0.0, std::min(1.0,
                    width * 0.5 + 0.5 - distance));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    /* Flat-ended annular arcs keep the 60 sockets visibly separated. The
     * angular test is relative to the unwrapped start angle, so sweeps past
     * 360 degrees (including 150..390) work without special cases. */
    void arc(double radius, double width, double start_degrees, double end_degrees,
             Color tint, int alpha = 255)
    {
        if(end_degrees <= start_degrees || width <= 0.0) return;
        const int extent = static_cast<int>(std::ceil(radius + width * 0.5 + 2.0));
        for(int y = kInstrumentCenterY - extent; y <= kInstrumentCenterY + extent; ++y) {
            for(int x = kInstrumentCenterX - extent; x <= kInstrumentCenterX + extent; ++x) {
                const double dx = x + 0.5 - kInstrumentCenterX;
                const double dy = y + 0.5 - kInstrumentCenterY;
                const double distance = std::hypot(dx, dy);
                const double radial_coverage = std::max(0.0, std::min(1.0,
                    width * 0.5 + 0.5 - std::fabs(distance - radius)));
                if(radial_coverage <= 0.0 || distance < 0.001) continue;
                double angle = std::atan2(dy, dx) * 180.0 / kPi;
                if(angle < 0.0) angle += 360.0;
                while(angle < start_degrees) angle += 360.0;
                if(angle > end_degrees) continue;
                const double angular_distance = std::min(angle - start_degrees,
                                                          end_degrees - angle) *
                                                kPi / 180.0 * distance;
                const double angular_coverage = std::max(0.0, std::min(1.0,
                    angular_distance + 0.5));
                const double coverage = std::min(radial_coverage, angular_coverage);
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void rounded_rect(int x1, int y1, int x2, int y2, int radius,
                      Color tint, int alpha = 255)
    {
        const double cx = (x1 + x2 + 1) * 0.5;
        const double cy = (y1 + y2 + 1) * 0.5;
        const double half_width = (x2 - x1 + 1) * 0.5;
        const double half_height = (y2 - y1 + 1) * 0.5;
        for(int y = std::max(0, y1 - 1); y <= std::min(kInstrumentHeight - 1, y2 + 1); ++y) {
            for(int x = std::max(0, x1 - 1); x <= std::min(kInstrumentWidth - 1, x2 + 1); ++x) {
                const double qx = std::fabs(x + 0.5 - cx) - (half_width - radius);
                const double qy = std::fabs(y + 0.5 - cy) - (half_height - radius);
                const double outside = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0));
                const double inside = std::min(std::max(qx, qy), 0.0);
                const double distance = outside + inside - radius;
                const double coverage = std::max(0.0, std::min(1.0, 0.5 - distance));
                blend(x, y, tint, static_cast<int>(alpha * coverage));
            }
        }
    }

    void text(int x, int y, const char * text_value, uint8_t scale,
              Color tint, int alpha = 255)
    {
        if(text_value == nullptr || scale == 0) return;
        int pen_x = x;
        for(const char * cursor = text_value; *cursor != '\0'; ++cursor) {
            const uint8_t * rows = glyph_rows(*cursor);
            for(int row = 0; row < 7; ++row) {
                for(int column = 0; column < 5; ++column) {
                    if((rows[row] & (0x10u >> column)) == 0) continue;
                    for(int sy = 0; sy < scale; ++sy) {
                        for(int sx = 0; sx < scale; ++sx) {
                            blend(pen_x + column * scale + sx, y + row * scale + sy,
                                  tint, alpha);
                        }
                    }
                }
            }
            pen_x += 6 * scale;
        }
    }

private:
    uint16_t * pixels_;
    bool clip_ = false;
    int clip_x_ = 0;
    int clip_y_ = 0;
    int clip_radius_ = 0;
    bool rect_clip_ = false;
    InstrumentRect clip_rect_{0, 0, 0, 0};
};

void centered_text(Canvas & canvas, const char * text, int center_x, int y,
                   uint8_t scale, Color tint, int alpha = 255)
{
    const int width = text_width(text, scale);
    canvas.text(center_x - width / 2, y, text, scale, tint, alpha);
}

void draw_numeric(uint16_t * frame, const uint16_t * background,
                  const char * text, InstrumentRect well, int y, uint8_t scale,
                  Color tint)
{
    /* Restore the exact fixed well. Callers composite any foreground needle
     * and its shadow again after drawing the digits. */
    instrument_restore_rect(frame, background, well);
    Canvas canvas(frame);
    canvas.set_rect_clip(well);
    const int x = kInstrumentCenterX - text_width(text, scale) / 2;
    canvas.text(x + 1, y + 1, text, scale, color(1, 5, 8), 190);
    canvas.text(x, y, text, scale, tint, 255);
}

} /* namespace */

InstrumentSegmentGeometry instrument_prefill_segment_geometry(uint8_t index)
{
    if(index >= kInstrumentPrefillSegmentCount) {
        return InstrumentSegmentGeometry{{0, 0, 0, 0}, 0.0, 0.0, 0.0, 0.0,
                                         0.0, 0.0, false};
    }

    const double start = kInstrumentGaugeStartDegrees + index * kSegmentPitchDegrees +
                         kSegmentGapDegrees * 0.5;
    const double end = kInstrumentGaugeStartDegrees + (index + 1) * kSegmentPitchDegrees -
                       kSegmentGapDegrees * 0.5;

    /* Extrema of an annular sector occur at its ends or at a cardinal
     * direction. Use the glow radii so the restore rectangle covers both the
     * core and halo, plus a two-pixel antialiasing margin. */
    double angles[12];
    int angle_count = 0;
    angles[angle_count++] = start;
    angles[angle_count++] = end;
    for(int cardinal = 0; cardinal <= 720; cardinal += 90) {
        if(cardinal >= start && cardinal <= end) angles[angle_count++] = cardinal;
    }
    double min_x = kInstrumentWidth;
    double min_y = kInstrumentHeight;
    double max_x = 0.0;
    double max_y = 0.0;
    for(int i = 0; i < angle_count; ++i) {
        const double radii[2] = {kInstrumentSegmentGlowInnerRadius,
                                 kInstrumentSegmentGlowOuterRadius};
        for(double radius : radii) {
            const Point point = polar(radius, angles[i]);
            min_x = std::min(min_x, point.x);
            min_y = std::min(min_y, point.y);
            max_x = std::max(max_x, point.x);
            max_y = std::max(max_y, point.y);
        }
    }
    const int left = static_cast<int>(std::floor(min_x)) - 2;
    const int top = static_cast<int>(std::floor(min_y)) - 2;
    const int right = static_cast<int>(std::ceil(max_x)) + 2;
    const int bottom = static_cast<int>(std::ceil(max_y)) + 2;
    return InstrumentSegmentGeometry{
        InstrumentRect{left, top, right - left + 1, bottom - top + 1},
        start, end, kInstrumentSegmentCoreInnerRadius, kInstrumentSegmentCoreOuterRadius,
        kInstrumentSegmentGlowInnerRadius, kInstrumentSegmentGlowOuterRadius, true};
}

double instrument_gauge_angle(double value)
{
    if(!std::isfinite(value)) return kInstrumentGaugeStartDegrees;
    value = std::max(0.0, std::min(static_cast<double>(kInstrumentDecodeMaxTokS), value));
    return kInstrumentGaugeStartDegrees +
           value / kInstrumentDecodeMaxTokS * kInstrumentGaugeSweepDegrees;
}

void instrument_restore_rect(uint16_t * frame, const uint16_t * background,
                             InstrumentRect rect)
{
    if(frame == nullptr || background == nullptr || rect.width <= 0 || rect.height <= 0) return;
    const int left = std::max(0, rect.x);
    const int top = std::max(0, rect.y);
    const int right = std::min(kInstrumentWidth, rect.x + rect.width);
    const int bottom = std::min(kInstrumentHeight, rect.y + rect.height);
    for(int y = top; y < bottom; ++y) {
        for(int x = left; x < right; ++x) {
            frame[y * kInstrumentWidth + x] = background[y * kInstrumentWidth + x];
        }
    }
}

void instrument_restore_hub(uint16_t * frame, const uint16_t * background)
{
    if(frame == nullptr || background == nullptr) return;
    const int radius = kInstrumentHubRestoreRadius;
    for(int y = kInstrumentCenterY - radius; y <= kInstrumentCenterY + radius; ++y) {
        for(int x = kInstrumentCenterX - radius; x <= kInstrumentCenterX + radius; ++x) {
            const int dx = x - kInstrumentCenterX;
            const int dy = y - kInstrumentCenterY;
            if(dx * dx + dy * dy <= radius * radius) {
                frame[y * kInstrumentWidth + x] = background[y * kInstrumentWidth + x];
            }
        }
    }
}

Color instrument_prefill_segment_color(uint8_t index, bool rim)
{
    const bool high = index >= 48;
    if(rim) return high ? color(255, 190, 112) : color(157, 246, 250);
    return high ? color(238, 143, 69) : color(70, 220, 232);
}

void instrument_draw_prefill_segment(uint16_t * frame, uint8_t index, uint8_t intensity)
{
    if(frame == nullptr || intensity == 0) return;
    const InstrumentSegmentGeometry geometry = instrument_prefill_segment_geometry(index);
    if(!geometry.valid) return;
    const Color tint = instrument_prefill_segment_color(index);
    const Color rim = instrument_prefill_segment_color(index, true);
    Canvas canvas(frame);
    canvas.arc(kSegmentGlowCenterRadius,
               kInstrumentSegmentGlowOuterRadius - kInstrumentSegmentGlowInnerRadius,
               geometry.start_degrees, geometry.end_degrees, tint, intensity / 5);
    canvas.arc(kSegmentCoreCenterRadius,
               geometry.outer_radius - geometry.inner_radius,
               geometry.start_degrees, geometry.end_degrees, tint, intensity);
    canvas.arc(geometry.outer_radius - 1.0, 1.0, geometry.start_degrees,
               geometry.end_degrees, rim, intensity);
}

void instrument_draw_thinking_light(uint16_t * frame, const uint16_t * background,
                                    uint8_t intensity)
{
    if(frame == nullptr || background == nullptr) return;
    instrument_restore_rect(frame, background, kInstrumentThinkingLightWell);
    instrument_draw_thinking_light_overlay(frame, intensity);
}

void instrument_draw_thinking_light_overlay(uint16_t * frame, uint8_t intensity)
{
    if(frame == nullptr || intensity == 0) return;

    Canvas canvas(frame);
    const int cx = kInstrumentThinkingLightCenterX;
    const int cy = kInstrumentThinkingLightCenterY;
    canvas.circle(cx, cy, 11.0, color(91, 43, 176), intensity / 6);
    canvas.circle(cx, cy, 8.0, color(126, 66, 238), intensity / 3);
    canvas.circle(cx, cy, static_cast<double>(kInstrumentThinkingLightRadius),
                  color(157, 91, 255), intensity);
    canvas.circle(cx, cy, 4.0, color(190, 137, 255), intensity);
    canvas.circle(cx - 2.0, cy - 2.0, 1.8, color(239, 218, 255), intensity);
    const int label_alpha = 48 + static_cast<int>(intensity) * 207 / 255;
    canvas.text(kInstrumentThinkingLightTextX, kInstrumentThinkingLightTextY, "THINK",
                kInstrumentThinkingLightTextScale, color(190, 145, 255), label_alpha);
}

void instrument_draw_needle(uint16_t * frame, double value)
{
    if(frame == nullptr || !std::isfinite(value)) return;
    const double angle = instrument_gauge_angle(value);
    const Point center{kInstrumentCenterX, kInstrumentCenterY};
    const Point tip = polar(kInstrumentNeedleLength, angle);
    const Point tail = polar(10.0, angle + 180.0);
    Canvas canvas(frame);
    canvas.line(Point{center.x + 2.0, center.y + 3.0},
                Point{tip.x + 2.0, tip.y + 3.0}, 5.0, color(0, 3, 5), 145);
    canvas.line(tail, center, 3.0, color(92, 35, 15), 255);
    canvas.line(center, tip, 3.0, color(116, 42, 17), 255);
    canvas.line(center, tip, 1.8, color(255, 126, 45), 255);
    canvas.line(Point{center.x - 1.0, center.y - 1.0},
                Point{tip.x - 1.0, tip.y - 1.0}, 0.65, color(255, 218, 160), 230);
    canvas.circle(tip.x, tip.y, 2.2, color(255, 174, 82), 245);
}

int instrument_text_width(const char * text, uint8_t scale)
{
    return text_width(text, scale);
}

void draw_instrument_text(uint16_t * frame, const uint16_t * background,
                          int x, int y, const char * text, uint8_t scale,
                          Color color_value)
{
    if(frame == nullptr || background == nullptr || text == nullptr || scale == 0) return;
    const int width = text_width(text, scale);
    if(width <= 0) return;
    instrument_restore_rect(frame, background, InstrumentRect{x, y, width, 7 * scale});
    Canvas canvas(frame);
    canvas.text(x, y, text, scale, color_value, 255);
}

void draw_instrument_decode_value(uint16_t * frame,
                                  const uint16_t * background,
                                  uint32_t value_tenths)
{
    if(frame == nullptr || background == nullptr) return;
    /* Out-of-scale readings are valid measurements; only the well capacity
     * limits the digits. */
    const uint32_t value = std::min<uint32_t>(value_tenths,
                                              kInstrumentDecodeMaxDisplayTenths);
    const uint32_t whole = value / 10;
    const uint32_t fraction = value % 10;
    char text[16];
    int position = format_unsigned(whole, text, sizeof(text));
    if(position > 0 && position + 3 < static_cast<int>(sizeof(text))) {
        text[position++] = '.';
        text[position++] = static_cast<char>('0' + fraction);
        text[position] = '\0';
    }
    draw_numeric(frame, background, text, kInstrumentDecodeWell,
                 kInstrumentDecodeNumericY, kInstrumentDecodeNumericScale,
                 color(218, 241, 244));
}

void draw_instrument_prefill_value(uint16_t * frame,
                                   const uint16_t * background,
                                   uint32_t integer_value)
{
    if(frame == nullptr || background == nullptr) return;
    const uint32_t value = std::min<uint32_t>(integer_value,
                                              kInstrumentPrefillMaxDisplayValue);
    char text[16];
    format_unsigned(value, text, sizeof(text));
    draw_numeric(frame, background, text, kInstrumentPrefillWell,
                 kInstrumentPrefillNumericY, kInstrumentPrefillNumericScale,
                 color(232, 238, 240));
}

void render_instrument_scene(uint16_t * pixels)
{
    if(pixels == nullptr) return;
    for(int y = 0; y < kInstrumentHeight; ++y) {
        for(int x = 0; x < kInstrumentWidth; ++x) {
            pixels[y * kInstrumentWidth + x] = pack_color(color(3, 6, 9));
        }
    }

    Canvas canvas(pixels);
    canvas.set_circle_clip(kInstrumentCenterX, kInstrumentCenterY, 180);

    /* Radial gunmetal face with deterministic ordered dithering, fine
     * concentric brushing, and a restrained top-left light source. */
    for(int y = 0; y < kInstrumentHeight; ++y) {
        for(int x = 0; x < kInstrumentWidth; ++x) {
            const double dx = x + 0.5 - kInstrumentCenterX;
            const double dy = y + 0.5 - kInstrumentCenterY;
            const double distance = std::hypot(dx, dy);
            if(distance > 180.0) continue;
            const double radial = std::min(1.0, distance / 180.0);
            Color base = mix(color(29, 38, 46), color(7, 12, 17), radial);
            const double directional = std::max(0.0, (-dx * 0.35 - dy * 0.55) / 180.0) *
                                       (1.0 - radial);
            base = adjust(base, static_cast<int>(directional * 12.0));
            const int ordered = ((x & 3) + ((y & 3) << 1)) % 4 - 1;
            const int brush = (static_cast<int>(hash(0, y) & 7u) - 3) / 3;
            const int concentric = static_cast<int>(std::sin(distance * 2.2) * 1.2);
            base = adjust(base, ordered + brush + concentric);
            const double coverage = std::max(0.0, std::min(1.0, 180.5 - distance));
            canvas.blend(x, y, base, static_cast<int>(255.0 * coverage));
        }
    }

    /* Layered machined bezel: dark grooves alternate with directional metal
     * highlights so the ring reads as a solid machined part, not a flat stroke. */
    canvas.metal_ring(177.0, 3.0, color(5, 9, 13), color(72, 86, 94));
    canvas.metal_ring(173.0, 4.0, color(13, 20, 26), color(94, 108, 116));
    canvas.ring(169.0, 2.0, color(3, 7, 10), 230);
    canvas.metal_ring(167.0, 2.0, color(8, 14, 19), color(57, 73, 81));
    canvas.metal_ring(156.0, 3.0, color(8, 13, 18), color(70, 84, 92));
    canvas.ring(153.0, 1.0, color(25, 34, 40), 180);
    canvas.ring(151.0, 1.0, color(3, 7, 10), 160);

    /* Unlit segmented sockets. The core exactly spans radius 159..170 and the
     * subtle baked halo spans 155..175. The last twelve sockets are the
     * restrained orange 400..500 zone; all remain dark until runtime lighting. */
    for(int index = 0; index < kInstrumentPrefillSegmentCount; ++index) {
        const InstrumentSegmentGeometry geometry = instrument_prefill_segment_geometry(
            static_cast<uint8_t>(index));
        const bool high = index >= 48;
        const Color glow = high ? color(18, 13, 11) : color(4, 18, 23);
        const Color socket = high ? color(30, 25, 21) : color(7, 27, 33);
        const Color rim = high ? color(111, 65, 35) : color(20, 76, 85);
        const Color shadow = high ? color(8, 8, 9) : color(3, 12, 16);
        canvas.arc(kSegmentGlowCenterRadius,
                   kInstrumentSegmentGlowOuterRadius - kInstrumentSegmentGlowInnerRadius,
                   geometry.start_degrees, geometry.end_degrees, glow, 65);
        canvas.arc(kSegmentCoreCenterRadius,
                   geometry.outer_radius - geometry.inner_radius,
                   geometry.start_degrees, geometry.end_degrees, socket, 255);
        canvas.arc(geometry.outer_radius - 1.0, 1.0, geometry.start_degrees,
                   geometry.end_degrees, rim, 190);
        canvas.arc(geometry.inner_radius + 1.0, 1.0, geometry.start_degrees,
                   geometry.end_degrees, shadow, 220);
    }

    /* Fine decode ticks: ten tok/s per minor tick at the default scale, with
     * longer 50 and 100 graduations. Labels are centred at radius 126 (their
     * outer edge is about 132), leaving a clean gap before the ticks. */
    for(int tick = 0; tick <= 50; ++tick) {
        const int value = static_cast<int>(
            static_cast<int64_t>(kInstrumentDecodeMaxTokS) * tick / 50);
        const double angle = instrument_gauge_angle(value);
        const bool major = tick % 10 == 0;
        const bool medium = tick % 5 == 0;
        const double inner = major ? 136.0 : (medium ? 140.0 : 144.0);
        const Point a = polar(inner, angle);
        const Point b = polar(151.0, angle);
        const bool high = tick >= 40;
        const Color tint = high ? color(190, 117, 62)
                                : (major ? color(164, 190, 197) : color(70, 105, 113));
        canvas.line(a, b, major ? 3.0 : 2.0, color(2, 7, 10), 190);
        canvas.line(a, b, major ? 1.6 : 0.85, tint, major ? 245 : 205);
    }

    /* Six major scale labels. With the default maximum these are exactly
     * 0,100,200,300,400,500; optional maximum definitions regenerate them. */
    char label_storage[6][16];
    const char * labels[6];
    for(int i = 0; i < 6; ++i) {
        const uint32_t value = static_cast<uint32_t>(
            static_cast<int64_t>(kInstrumentDecodeMaxTokS) * i / 5);
        labels[i] = label_storage[i];
        format_unsigned(value, label_storage[i], sizeof(label_storage[i]));
        const double angle = instrument_gauge_angle(value);
        const Point center = polar(126.0, angle);
        const int width = text_width(labels[i], 2);
        const int x = static_cast<int>(std::lround(center.x)) - width / 2;
        const int y = static_cast<int>(std::lround(center.y)) - 7;
        canvas.text(x + 1, y + 1, labels[i], 2, color(2, 6, 9), 190);
        canvas.text(x, y, labels[i], 2,
                    i >= 4 ? color(202, 132, 76) : color(181, 204, 209), 245);
    }

    /* Exact fixed dynamic wells. The outer rectangle is always dark, including
     * its corners; the inner rounded highlight is only a subtle machined inset. */
    const int decode_right = kInstrumentDecodeWell.x + kInstrumentDecodeWell.width - 1;
    const int decode_bottom = kInstrumentDecodeWell.y + kInstrumentDecodeWell.height - 1;
    canvas.rect(kInstrumentDecodeWell.x, kInstrumentDecodeWell.y,
                decode_right, decode_bottom, color(4, 10, 15), 245);
    canvas.rounded_rect(kInstrumentDecodeWell.x + 1, kInstrumentDecodeWell.y + 1,
                        decode_right - 1, decode_bottom - 1, 5,
                        color(8, 17, 23), 105);
    const int prefill_right = kInstrumentPrefillWell.x + kInstrumentPrefillWell.width - 1;
    const int prefill_bottom = kInstrumentPrefillWell.y + kInstrumentPrefillWell.height - 1;
    canvas.rect(kInstrumentPrefillWell.x, kInstrumentPrefillWell.y,
                prefill_right, prefill_bottom, color(4, 10, 15), 245);
    canvas.rounded_rect(kInstrumentPrefillWell.x + 1, kInstrumentPrefillWell.y + 1,
                        prefill_right - 1, prefill_bottom - 1, 5,
                        color(8, 16, 22), 100);

    /* Static labels and units sit outside the numeric wells. The decode unit
     * is scale 2 at y=248 below the well ending at row 246. The prefill label
     * is scale 1 at y=264 and its scale-2 unit is at y=300, bracketing the
     * prefill well at rows 272..297. */
    centered_text(canvas, "DECODE", kInstrumentCenterX, 204, 1, color(105, 155, 165), 235);
    centered_text(canvas, "tok/s", kInstrumentCenterX, 248, 2, color(105, 155, 165), 235);
    centered_text(canvas, "PREFILL", kInstrumentCenterX, 264, 1, color(125, 145, 153), 235);
    centered_text(canvas, "tok/s", kInstrumentCenterX, 300, 2, color(105, 155, 165), 235);

    /* Unlit THINK warning lamp in the upper-left gap. Runtime lighting
     * recomposites this exact well above the needle before applying a restrained
     * violet breath. */
    canvas.circle(kInstrumentThinkingLightCenterX + 1.0,
                  kInstrumentThinkingLightCenterY + 2.0, 9.0, color(1, 3, 6), 170);
    canvas.circle(kInstrumentThinkingLightCenterX, kInstrumentThinkingLightCenterY, 7.0,
                  color(54, 37, 70), 255);
    canvas.circle(kInstrumentThinkingLightCenterX, kInstrumentThinkingLightCenterY, 5.5,
                  color(28, 20, 40), 255);
    canvas.circle(kInstrumentThinkingLightCenterX, kInstrumentThinkingLightCenterY, 4.0,
                  color(35, 25, 49), 255);
    canvas.circle(kInstrumentThinkingLightCenterX - 2.0,
                  kInstrumentThinkingLightCenterY - 2.0, 1.5, color(70, 50, 88), 120);
    canvas.text(kInstrumentThinkingLightTextX, kInstrumentThinkingLightTextY, "THINK",
                kInstrumentThinkingLightTextScale, color(100, 78, 120), 245);

    centered_text(canvas, "RADAR 360", kInstrumentCenterX, 82, 2, color(75, 100, 110), 190);
    centered_text(canvas, "LLM THROUGHPUT", kInstrumentCenterX, 101, 1, color(62, 85, 94), 175);

    /* Baked 3D needle hub, radius 17. Runtime needle drawing goes underneath
     * this region; instrument_restore_hub() restores all of it from background. */
    canvas.circle(181.0, 182.0, 19.0, color(0, 2, 4), 115);
    canvas.circle(180.0, 180.0, 17.0, color(7, 12, 16), 255);
    canvas.metal_ring(15.5, 2.5, color(12, 18, 23), color(139, 153, 159));
    canvas.circle(180.0, 180.0, 13.5, color(17, 24, 30), 255);
    canvas.metal_ring(12.0, 1.2, color(8, 14, 19), color(105, 120, 127));
    canvas.circle(180.0, 180.0, 10.0, color(9, 15, 20), 255);
    canvas.metal_ring(8.5, 1.5, color(18, 26, 32), color(112, 127, 134));
    canvas.circle(180.0, 180.0, 6.5, color(25, 33, 39), 255);
    canvas.circle(180.0, 180.0, 4.5, color(12, 18, 23), 255);
    canvas.circle(178.0, 177.0, 2.8, color(70, 82, 88), 85);
    canvas.circle(180.0, 180.0, 3.0, color(50, 62, 70), 255);
    canvas.circle(179.0, 179.0, 1.8, color(105, 119, 125), 180);
    canvas.circle(180.0, 180.0, 1.0, color(160, 174, 178), 220);
    canvas.line(Point{177.0, 182.0}, Point{183.0, 178.0}, 0.9, color(4, 8, 11), 220);
    canvas.line(Point{177.3, 181.5}, Point{183.3, 177.5}, 0.45, color(137, 151, 156), 170);
}

} /* namespace winter */
