#pragma once

#include "canvas/document.h"

namespace mlt {

// The sink receives pixel coordinates and can abort by returning false.
struct Dab {
    Tip tip;
    float x, y, radius, angle, opacity;
    float aspect = 1;
    // Half of a rectangular sweep in screen space, centered on this dab.
    float hx=0, hy=0, dr=0, da=0;
};

template<bool Sweep, class Sink>
bool sample_path(const Stroke& stroke, const Viewport& viewport, int width, int height, Sink&& sink)
{
    if (!stroke.brush.valid() || width <= 0 || height <= 0 || viewport.units_per_pixel <= 0) return false;
    const auto tip = stroke.brush.tip;
    const float extent = tip == Tip::rectangle ? std::hypot(1.f, stroke.brush.aspect) : 1.f;
    float spacing = tip == Tip::speckle ? 0.09f : tip == Tip::bristle ? 0.14f
                  : tip == Tip::rectangle ? stroke.brush.aspect : 1.f;
    if (stroke.brush.bristles) {
        const auto& map = *stroke.brush.bristles;
        for (int i=0; i<map.count; ++i) {
            const auto& t = map.tips[i];
            spacing = std::fmin(spacing, (t.minor ? t.minor : t.radius)/1000.f);
        }
    }
    // Soft rectangles expose the gaps between discrete tips along
    // diagonals and in the center of a stroke.
    const bool soft_rect=tip==Tip::rectangle && stroke.brush.hardness<1;
    if (soft_rect) spacing*=0.65f;
    auto stamp = [&](double x, double y, double radius, float angle, float pressure) {
        const float alpha = pressure_factor(pressure, stroke.brush.minimum_opacity, true);
        if (tip == Tip::speckle) {
            for (int i = 0; i < 13; ++i) {
                const float a = angle + i*2.39996323f;
                const double r = radius * std::sqrt(i/15.f);
                if (!sink(Dab{Tip::round, float(x+r*std::cos(a)), float(y+r*std::sin(a)),
                              float(radius*0.09), 0, alpha})) return false;
            }
            return true;
        }
        if (tip != Tip::bristle)
            return sink(Dab{tip, float(x), float(y), float(radius), angle, alpha});
        if (stroke.brush.bristles) {
            const auto& map = *stroke.brush.bristles;
            const float c = std::cos(angle), s = std::sin(angle);
            const float flip = viewport.mirrored ? -1.f : 1.f;
            for (int i=0; i<map.count; ++i) {
                const auto& t = map.tips[i];
                const double u = flip*t.x*radius/1000, v = t.y*radius/1000;
                if (!sink(Dab{Tip::round, float(x+c*u-s*v), float(y+s*u+c*v),
                              float(radius*t.radius/1000), angle+flip*t.radians(), alpha,
                              t.minor ? float(t.minor)/t.radius : 1.f})) return false;
            }
            return true;
        }
        for (int i = -2; i <= 2; ++i) {
            const double offset = radius * 0.4 * i;
            if (!sink(Dab{Tip::round, float(x - std::sin(angle)*offset),
                          float(y + std::cos(angle)*offset), float(radius*0.14), 0, alpha}))
                return false;
        }
        return true;
    };
    struct Position { double x, y; } previous{};
    float last_pressure = 1;
    float last_angle = 0;
    float last_radius = 0;
    bool connected = false;
    const bool sweep=Sweep && tip==Tip::rectangle && stroke.samples.size()>1
        && double(stroke.brush.radius)/viewport.units_per_pixel>=2;
    for (const auto& sample : stroke.samples) {
        Position pos;
        if (!viewport.project(sample.point,pos.x,pos.y)) {
            connected = false;
            continue;
        }
        // Match the editor fragment center for rectangular feathering.
        if (soft_rect) { pos.x-=0.5; pos.y-=0.5; }
        const float angle = float((viewport.mirrored ? -1 : 1) * (sample.tilt - viewport.rotation));
        const float r = float(stroke.brush.radius) / viewport.units_per_pixel *
            pressure_factor(sample.pressure, stroke.brush.minimum_size, stroke.brush.pressure_size);
        // Subpixel rectangles need their true width and position. Snapping
        // many fine marks to a half-pixel stamp creates dark specks.
        const float radius = tip==Tip::rectangle ? std::fmax(r,0.00001f) : std::fmax(r,0.5f);
        // At overview scale preserve coincident marks for GPU reduction.
        // Snap in camera space so tile translations do not move a tie.
        if (tip!=Tip::rectangle && r<0.25f) {
            pos.x = viewport.anchor.x + std::round(pos.x-viewport.anchor.x);
            pos.y = viewport.anchor.y + std::round(pos.y-viewport.anchor.y);
        }
        if (connected) {
            const double dx = pos.x - previous.x, dy = pos.y - previous.y;
            if (dx!=0 || dy!=0) {
                // Clip the sampling interval before subdividing a long offscreen segment.
                double lo = 0, hi = 1;
                const float margin = extent * std::fmax(radius, last_radius)+0.5f;
                auto clip = [&](double origin, double delta, double edge) {
                    if (delta == 0) return origin >= -margin && origin <= edge + margin;
                    double a = (-margin - origin) / delta, b = (edge + margin - origin) / delta;
                    if (a > b) std::swap(a, b);
                    if (a > lo) lo = a;
                    if (b < hi) hi = b;
                    return lo <= hi;
                };
                if (clip(previous.x, dx, float(width)) && clip(previous.y, dy, float(height))) {
                    const double length = std::hypot(dx, dy);
                    if (sweep) {
                        // Keep spans local to a few bins and split rotating tips
                        // by corner travel. Fixed-angle motion is continuous.
                        const double turn=std::remainder(angle-last_angle,3.14159265f);
                        // Limit pressure changes within a span so the maximum
                        // over the ramp and its end caps stays continuous.
                        const double ramp=std::abs(sample.pressure-last_pressure)*16.;
                        const double span=std::fmax(128.,margin*0.5);
                        const double pieces=std::ceil(std::fmax(length/span,std::fmax(ramp,
                            std::fmin(256.,std::abs(turn)*margin*2.))));
                        const double first=std::fmax(0.,std::floor(lo*pieces));
                        const double end=std::fmin(pieces,std::ceil(hi*pieces));
                        const float a=pressure_factor(last_pressure,stroke.brush.minimum_opacity,true);
                        const float b=pressure_factor(sample.pressure,stroke.brush.minimum_opacity,true);
                        for (double i=first;i<end;) {
                            double next=std::fmax(i+1.,std::nextafter(i,INFINITY));
                            double mid=(i+next)*0.5/pieces, half=(next-i)*0.5/pieces;
                            if (!sink(Dab{tip,float(previous.x+mid*dx),float(previous.y+mid*dy),
                                float(last_radius+mid*(radius-last_radius)),float(last_angle+mid*turn),
                                float(a+mid*(b-a)),1,float(half*dx),float(half*dy),
                                float(half*(radius-last_radius)),float(half*(b-a))})) return false;
                            i=next;
                        }
                    } else {
                        const float step = std::fmax(0.5f, std::fmin(radius, last_radius) * 0.35f * spacing);
                        // Keep a global phase when the same segment crosses several tiles.
                        const double count = std::ceil(length / step);
                        const double first = std::fmax(1.,std::ceil(lo*count));
                        const double last = std::fmin(std::fmin(count-1,std::nextafter(count,0.)),
                                                      std::floor(hi*count));
                        // A long visible path still needs every dab at the narrow
                        // end of a pressure ramp. Split the sample interval into
                        // globally aligned blocks and skip only when the smaller
                        // radius in a block permits it. Avoid a stalled increment
                        // for sample indices above the exact integer range.
                        double stride=1, block_end=0;
                        for (double i=first; i<=last;) {
                            if (count>32768 && i>=block_end) {
                                // Grow blocks away from the thin end. Their
                                // boundaries and phase depend only on the
                                // original segment, never the tile's clip.
                                bool rising=radius>=last_radius;
                                double from_tip=rising ? i : count-i;
                                double low=0,high=32768;
                                while (rising ? from_tip>=high : from_tip>high) {
                                    low=high;
                                    high*=2;
                                }
                                block_end=rising ? high : count-low;
                                double local=std::fmin(radius,last_radius)
                                    +low/count*std::abs(radius-last_radius);
                                double allowed=local*0.35*spacing/step;
                                stride=1;
                                while (2*stride<=allowed && 2*stride<=high-low) stride*=2;
                                i=std::fmin(block_end,std::fmax(i,std::ceil(i/stride)*stride));
                                if (i>last) break;
                                if (i>=block_end) continue;
                            }
                            const double t = i / count;
                            if (!stamp(previous.x + t * dx,
                                     previous.y + t * dy, last_radius + t * (radius - last_radius),
                                     last_angle + float(t) * std::remainder(angle - last_angle, 3.14159265f),
                                     last_pressure + float(t)*(sample.pressure-last_pressure))) return false;
                            double next=count>32768 ? std::fmin(i+stride,block_end) : i+stride;
                            i=next>i ? next : std::nextafter(i,INFINITY);
                        }
                    }
                }
            }
        }
        const float reach = extent*radius+0.5f;
        if ((!sweep || !connected || (pos.x==previous.x && pos.y==previous.y)) && pos.x >= -reach && pos.y >= -reach
            && pos.x <= width + reach && pos.y <= height + reach
            && !stamp(pos.x, pos.y, radius, angle, sample.pressure)) return false;
        previous = pos;
        last_radius = radius;
        last_angle = angle;
        last_pressure = sample.pressure;
        connected = true;
    }
    return true;
}

// Point sinks (including the SDL geometry adapter) expect individual
// stamps. The coverage renderers also accept continuous rectangle spans.
template<class Sink>
bool sample_stroke(const Stroke& stroke,const Viewport& view,int width,int height,Sink&& sink)
{
    return sample_path<false>(stroke,view,width,height,sink);
}

} // namespace mlt
