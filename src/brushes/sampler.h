#pragma once

#include "canvas/document.h"

namespace mlt {

// The sink receives pixel coordinates and can abort by returning false.
struct Dab {
    Tip tip;
    float x, y, radius, angle;
};

template<class Sink>
bool sample_stroke(const Stroke& stroke, const Viewport& viewport, int width, int height, Sink&& sink)
{
    if (width <= 0 || height <= 0 || viewport.units_per_pixel <= 0) return false;
    const auto tip = stroke.brush.tip;
    const float extent = tip == Tip::rectangle ? std::hypot(1.f, stroke.brush.aspect) : 1.f;
    auto stamp = [&](double x, double y, double radius, float angle) {
        if (tip != Tip::bristle)
            return sink(Dab{tip, float(x), float(y), float(radius), angle});
        for (int i = -2; i <= 2; ++i) {
            const double offset = radius * 0.4 * i;
            if (!sink(Dab{Tip::round, float(x - std::sin(angle)*offset),
                          float(y + std::cos(angle)*offset), float(radius*0.14), 0}))
                return false;
        }
        return true;
    };
    struct Position { double x, y; } previous{};
    float last_angle = 0;
    float last_radius = 0;
    bool connected = false;
    for (const auto& sample : stroke.samples) {
        Point pixel;
        if (!viewport.to_pixel(sample.point, pixel)) {
            connected = false;
            continue;
        }
        Position pos{double(pixel.x), double(pixel.y)};
        const float r = float(stroke.brush.radius) / viewport.units_per_pixel *
            pressure_factor(sample.pressure, stroke.brush.minimum_size, stroke.brush.pressure_size);
        const float radius = r < 0.5f ? 0.5f : r;
        if (connected) {
            const double dx = pos.x - previous.x, dy = pos.y - previous.y;
            const double length = std::hypot(dx, dy);
            if (length > 0) {
                // Clip the sampling interval before subdividing a long offscreen segment.
                double lo = 0, hi = 1;
                const float margin = extent * std::fmax(radius, last_radius);
                auto clip = [&](double origin, double delta, double edge) {
                    if (delta == 0) return origin >= -margin && origin <= edge + margin;
                    double a = (-margin - origin) / delta, b = (edge + margin - origin) / delta;
                    if (a > b) std::swap(a, b);
                    if (a > lo) lo = a;
                    if (b < hi) hi = b;
                    return lo <= hi;
                };
                if (clip(previous.x, dx, float(width)) && clip(previous.y, dy, float(height))) {
                    const float step = std::fmax(0.5f, std::fmin(radius, last_radius) * 0.35f);
                    const int count = int(std::fmin(32768.0f, std::ceil((hi - lo) * length / step)));
                    for (int i = lo == 0 ? 1 : 0; i <= count; ++i) {
                        if (i == count && hi == 1) break;
                        double t = count ? lo + (hi - lo) * i / count : lo;
                        if (!stamp(previous.x + t * dx,
                                 previous.y + t * dy, last_radius + t * (radius - last_radius),
                                 last_angle + float(t) * std::remainder(sample.tilt - last_angle, 3.14159265f))) return false;
                    }
                }
            }
        }
        if (pos.x >= -extent*radius && pos.y >= -extent*radius
            && pos.x <= width + extent*radius && pos.y <= height + extent*radius
            && !stamp(pos.x, pos.y, radius, sample.tilt)) return false;
        previous = pos;
        last_radius = radius;
        last_angle = sample.tilt;
        connected = true;
    }
    return true;
}

} // namespace mlt
