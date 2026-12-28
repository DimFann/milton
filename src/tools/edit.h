#pragma once

#include "controller.h"

namespace mlt {

struct Rectangle : Freehand {
    Sample origin{};
    bool begin(Document& doc, const Brush& brush, Sample first) override
    {
        origin = first;
        return doc.begin(brush,first);
    }
    bool move(Document& doc, Sample end) override
    {
        return doc.preview_line({{end.point.x,origin.point.y},end.pressure,end.tilt})
            && doc.append(end) && doc.append({{origin.point.x,end.point.y},end.pressure,end.tilt})
            && doc.append(origin);
    }
};

struct Lasso : Tool {
    Mask selection;
    std::vector<Point> path;
    bool begin(Document&, const Brush&, Sample first) override
    {
        path = {first.point};
        return true;
    }
    bool move(Document&, Sample s) override { path.push_back(s.point); return true; }
    bool finish(Document&) override
    {
        if (path.size() < 3) return false;
        selection = {std::move(path),false};
        return true;
    }
    void cancel(Document&) override { path.clear(); }
};

inline bool fill(Document& doc, Brush brush, const Mask& region)
{
    if (region.points.size() < 3) return false;
    brush.mode = PaintMode::fill;
    return doc.begin(brush,{region.points.front()},{region}) && doc.commit();
}

inline bool project(Point origin, Point target, Point vanishing, Point& result)
{
    const double dx = distance_axis(vanishing.x,origin.x), dy = distance_axis(vanishing.y,origin.y);
    if (!dx && !dy) return false;
    const double t = (distance_axis(target.x,origin.x)*dx + distance_axis(target.y,origin.y)*dy)
                   / (dx*dx+dy*dy);
    Point p;
    if (!translate(origin.x,std::round(t*dx),p.x) || !translate(origin.y,std::round(t*dy),p.y))
        return false;
    result = p;
    return true;
}

template<class Warp> bool warp(Document& doc, Bounds region, Warp&& fn)
{
    return doc.edit(region,[&](Stroke& s) {
        for (auto& sample : s.samples) if (!fn(sample.point)) return false;
        for (auto& mask : s.masks) for (auto& p : mask.points) if (!fn(p)) return false;
        return true;
    });
}

inline bool transform(Document& doc, Bounds region, Point pivot, Point offset, double scale, double angle)
{
    if (!(scale > 0) || !std::isfinite(angle)) return false;
    const double c = std::cos(angle)*scale, s = std::sin(angle)*scale;
    auto change = [&](Point& p) {
        double x = distance_axis(p.x,pivot.x), y = distance_axis(p.y,pivot.y);
        return translate(pivot.x,std::round(x*c-y*s),p.x)
            && translate(pivot.y,std::round(y*c+x*s),p.y)
            && translate(p.x,double(offset.x),p.x) && translate(p.y,double(offset.y),p.y);
    };
    return doc.edit(region,[&](Stroke& stroke) {
        for (auto& sample : stroke.samples) {
            if (!change(sample.point)) return false;
            sample.tilt += float(angle);
        }
        for (auto& mask : stroke.masks) for (auto& p : mask.points) if (!change(p)) return false;
        double radius = std::round(stroke.brush.radius * scale);
        if (!(radius >= 1 && radius < 0x1p63)) return false;
        stroke.brush.radius = std::int64_t(radius);
        return true;
    });
}

inline bool liquefy(Document& doc, Point center, std::int64_t radius, Point delta)
{
    if (radius <= 0) return false;
    Bounds region;
    if (!translate(center.x,-double(radius),region.low.x) || !translate(center.y,-double(radius),region.low.y)
        || !translate(center.x,double(radius),region.high.x) || !translate(center.y,double(radius),region.high.y))
        return false;
    return warp(doc,region,[&](Point& p) {
        double r = std::hypot(distance_axis(center.x,p.x),distance_axis(center.y,p.y))/radius;
        if (r >= 1) return true;
        double weight = (1-r)*(1-r)*(1+2*r);
        return translate(p.x,std::round(delta.x*weight),p.x)
            && translate(p.y,std::round(delta.y*weight),p.y);
    });
}

} // namespace mlt
