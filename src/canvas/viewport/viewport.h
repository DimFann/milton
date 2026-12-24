#pragma once

#include <cmath>
#include <cstdint>

namespace mlt {

struct Point {
    std::int64_t x, y;
};

// Subtract before conversion so nearby points retain precision at large offsets.
inline double distance_axis(std::int64_t a, std::int64_t b)
{
    using U = std::uint64_t;
    return a < b ? -double(U(b) - U(a)) : double(U(a) - U(b));
}

inline bool translate(std::int64_t origin, double step, std::int64_t& result)
{
    if (!(std::abs(step) < 0x1p64) || std::trunc(step) != step) return false;
    using U = std::uint64_t;
    constexpr U middle = U(1) << 63;
    U position = U(origin) + middle;
    U amount = U(std::abs(step));
    if (step < 0 ? amount > position : amount > UINT64_MAX - position) return false;
    position = step < 0 ? position - amount : position + amount;
    result = position >= middle ? std::int64_t(position - middle) : INT64_MIN + std::int64_t(position);
    return true;
}

struct Viewport {
    Point center{}, anchor{};
    std::int64_t units_per_pixel = 1024;
    double rotation = 0;
    bool mirrored = false;
    static constexpr std::int64_t local_limit = std::int64_t(1) << 40;

    bool to_canvas(Point pixel, Point& out) const { return convert(pixel, out, true); }
    bool to_pixel(Point point, Point& out) const { return convert(point, out, false); }

    // Keep fractional centers for rasterization. Input hit testing still
    // uses to_pixel's integer coordinates.
    bool project(Point point, double& x, double& y) const
    {
        if (units_per_pixel<=0 || units_per_pixel>INT32_MAX) return false;
        double dx=distance_axis(point.x,center.x), dy=distance_axis(point.y,center.y);
        if (std::abs(dx)>local_limit || std::abs(dy)>local_limit) return false;
        double c=std::cos(rotation), s=std::sin(rotation);
        x=anchor.x+(mirrored ? -1 : 1)*(dx*c+dy*s)/units_per_pixel;
        y=anchor.y+(dy*c-dx*s)/units_per_pixel;
        return std::isfinite(x) && std::isfinite(y);
    }

    bool zoom_at(Point pixel, std::int64_t units)
    {
        Point fixed;
        if (units < 1 || units > INT32_MAX || !to_canvas(pixel, fixed)) return false;
        anchor = pixel;
        center = fixed;
        units_per_pixel = units;
        return true;
    }

private:
    bool convert(Point in, Point& out, bool to_world) const
    {
        const auto scale = units_per_pixel;
        if (scale <= 0 || scale > INT32_MAX) return false;
        const Point from = to_world ? anchor : center;
        const Point to = to_world ? center : anchor;
        double x = distance_axis(in.x, from.x);
        double y = distance_axis(in.y, from.y);
        const double limit = double(local_limit) / (to_world ? scale : 1);
        if (std::abs(x) > limit || std::abs(y) > limit) return false;
        if (to_world && mirrored) x = -x;
        const double c = std::cos(rotation);
        const double s = std::sin(to_world ? rotation : -rotation);
        double u = x*c - y*s, v = y*c + x*s;
        if (to_world) {
            u *= scale;
            v *= scale;
            if (std::abs(u) > local_limit || std::abs(v) > local_limit) return false;
            u = std::round(u);
            v = std::round(v);
        } else {
            u = std::trunc(u / scale);
            v = std::trunc(v / scale);
            if (mirrored) u = -u;
        }
        Point tmp;
        if (!translate(to.x, u, tmp.x) || !translate(to.y, v, tmp.y)) return false;
        out = tmp;
        return true;
    }
};

} // namespace mlt
