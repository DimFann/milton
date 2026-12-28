#pragma once

#include "canvas/viewport/viewport.h"
#include "brushes/brush.h"
#include <memory>
#include <string>
#include <vector>

namespace mlt {

struct Sample {
    Point point;
    float pressure = 1;
    float tilt = 0;
    bool valid() const { return pressure >= 0 && pressure <= 1 && std::isfinite(tilt); }
};

struct Mask {
    std::vector<Point> points;
    bool inverted = false;

    bool contains(Point p,double dx=0,double dy=0) const
    {
        bool inside = inverted;
        for (std::size_t i = 0, j = points.size()-1; i < points.size(); j = i++) {
            auto a = points[i], b = points[j];
            if ((distance_axis(a.y,p.y)>dy)==(distance_axis(b.y,p.y)>dy)) continue;
            double t = (distance_axis(p.y,a.y)+dy) / distance_axis(b.y,a.y);
            if (distance_axis(a.x,p.x)-dx+t*distance_axis(b.x,a.x)>0) inside = !inside;
        }
        return inside;
    }
};

struct Bounds {
    Point low, high;
    void extend(Point p)
    {
        if (p.x < low.x) low.x = p.x;
        if (p.y < low.y) low.y = p.y;
        if (p.x > high.x) high.x = p.x;
        if (p.y > high.y) high.y = p.y;
    }
    bool overlaps(const Bounds& b) const
    {
        return low.x <= b.high.x && low.y <= b.high.y && high.x >= b.low.x && high.y >= b.low.y;
    }
};

struct Stroke {
    Brush brush;
    std::vector<Sample> samples;
    std::uint32_t layer = 0;
    std::vector<Mask> masks;
    Bounds bounds{};
    // Editor contours follow the fragment centers used by the GL stencil.
    // Framework documents can also use integer pixel positions for masks.
    bool centered_mask=false;
    // Local proxy whose large coordinates preserve brush ratios.
    bool scaled_path=false;

    bool accepts(const Viewport& view,Point pixel) const {
        if (masks.empty()) return true;
        Point origin=view.center;
        double dx=0,dy=0;
        if (centered_mask) {
            double x=(distance_axis(pixel.x,view.anchor.x)+0.5)*(view.mirrored ? -1 : 1);
            double y=distance_axis(pixel.y,view.anchor.y)+0.5;
            double c=std::cos(view.rotation),s=std::sin(view.rotation);
            dx=(c*x-s*y)*view.units_per_pixel;
            dy=(c*y+s*x)*view.units_per_pixel;
        } else if (!view.to_canvas(pixel,origin)) return false;
        for (const auto& mask:masks) if (!mask.contains(origin,dx,dy)) return false;
        return true;
    }

    bool prepare()
    {
        if (samples.empty() || !brush.valid()) return false;
        for (const auto& mask : masks) if (mask.points.size() < 3) return false;
        bounds = {samples[0].point, samples[0].point};
        for (const auto& s : samples) {
            if (!s.valid()) return false;
            bounds.extend(s.point);
        }
        if (brush.mode == PaintMode::fill) {
            if (masks.empty()) return false;
            bounds = {{INT64_MIN, INT64_MIN}, {INT64_MAX, INT64_MAX}};
            for (const auto& m : masks) if (!m.inverted) {
                bounds = {m.points[0], m.points[0]};
                for (auto p : m.points) bounds.extend(p);
                break;
            }
        } else {
            const auto r = brush.radius > INT64_MAX/2 ? INT64_MAX : brush.radius*2;
            auto lower = [r](std::int64_t x) { return x < INT64_MIN+r ? INT64_MIN : x-r; };
            auto upper = [r](std::int64_t x) { return x > INT64_MAX-r ? INT64_MAX : x+r; };
            bounds.low = {lower(bounds.low.x), lower(bounds.low.y)};
            bounds.high = {upper(bounds.high.x), upper(bounds.high.y)};
        }
        return true;
    }
};

struct Layer {
    std::uint32_t id = 0;
    std::string name;
    float opacity = 1;
    bool visible = true;
    std::int64_t blur = 0;
    // In a snapshot, children precede their parent in paint order.
    unsigned depth = 0;
    std::vector<std::int64_t> extra_blurs;
    bool keep = false;  // Apply opacity in place for the next range.
    bool under = false; // Composite behind the suspended accumulator.
    // Immutable editor snapshots pack each range contiguously. General
    // framework scenes can still interleave strokes from several layers.
    std::size_t first = 0, limit = ~std::size_t(0);
    std::size_t end(std::size_t count) const { return limit < count ? limit : count; }
};

using StrokeRef = std::shared_ptr<const Stroke>;

struct Scene {
    std::vector<Layer> layers{{}};
    std::vector<StrokeRef> strokes;
    std::uint32_t active = 0;
    const Layer* find(std::uint32_t id) const
    {
        for (const auto& l : layers) if (l.id == id) return &l;
        return nullptr;
    }
};

struct Snapshot {
    std::shared_ptr<const Scene> scene;
    std::uint64_t revision;
    std::shared_ptr<const Scene> origin;

    template<class Visitor> bool visit(Visitor&& visitor, const Bounds* region = nullptr) const
    {
        for (const auto& layer : scene->layers) {
            if (!layer.visible || !layer.opacity) continue;
            for (const auto& s : scene->strokes)
                if (s->layer == layer.id && (!region || s->bounds.overlaps(*region))
                    && !visitor(*s)) return false;
        }
        return true;
    }
};

} // namespace mlt
