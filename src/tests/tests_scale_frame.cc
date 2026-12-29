// SPDX-License-Identifier: GPL-3.0-or-later
#include "canvas/viewport/scale_frame.h"

namespace mlt::experimental {

// Slow oracle for a single hard, circular brush sample. Compare the sign
// before any conversion to pixel coordinates, including at exact tangency.
static int circle_side(const Position& center, const Axis& radius, const Position& sample)
{
    return (radius.squared() - (sample.x-center.x).squared()
                             - (sample.y-center.y).squared()).sign();
}

static bool test_scale_frame()
{
    Axis edge;
    edge.add(0, INT64_MAX);
    edge.add(0, INT64_MIN);
    edge.add(0, 1);
    if (edge.occupied()) return false;

    ScaleFrame parent{};
    ScaleFrame child{parent.at({-1,1}), -1};
    if (!(child.at({4096,-4096}) == parent.origin)) return false;
    ScaleCamera camera;
    double x, y;
    if (!camera.project(child.at({4095,-4097}), x, y) ||
        x != -1.0/4096 || y != -1.0/4096) return false;

    // A 4096-pixel span at the drawing scale becomes one pixel at overview.
    // Keep a shared stroke frame while the camera moves around a remote origin.
    ScaleCamera overview;
    overview.pan(71,-53);
    if (!overview.zoom_at(0,0,-1000,1)) return false;
    ScaleFrame drawing{overview.at(0,0),-1000};
    Position end = drawing.at({4096,-4096});
    if (!overview.project(end,x,y) || x!=4096 || y!=-4096 ||
        !overview.zoom_at(0,0,-999,1) ||
        !overview.project(end,x,y) || x!=1 || y!=-1 ||
        !overview.zoom_at(1,-1,-1000,2) ||
        !overview.project(drawing.origin,x,y) || x!=-2047 || y!=2047) return false;

    // A sparse excursion in either direction must retain the tiny offset.
    for (int direction : {-1,1}) {
        ScaleCamera view;
        if (!view.zoom_at(0,0,direction*1000000,1)) return false;
        view.pan(1,-1);
        if (!view.zoom_at(0,0,0,1)) return false;
        view.pan(-1,1);
        Position p = view.at(0,0);
        if (p.x.occupied()!=2 || p.y.occupied()!=2) return false;
        if (!view.project(view.at(45,-23),x,y) || x!=45 || y!=-23) return false;
        if (direction>0 && view.project(parent.origin,x,y)) return false;
    }

    // Reverse every wheel event at its original pivot without a position history.
    for (int direction : {-1,1}) {
        auto scale = [](int step) { return unsigned(1 + step%17); };
        for (int i=1; i<=1024; ++i) {
            Position fixed = camera.at(i%13,-i%19);
            if (!camera.zoom_at(i%13,-i%19,direction*i,scale(i)) ||
                !(camera.at(i%13,-i%19)==fixed)) return false;
        }
        for (int i=1024; i>0; --i)
            if (!camera.zoom_at(i%13,-i%19,direction*(i-1),scale(i-1))) return false;
        if (!(camera.at(1,-1)==parent.at({1,-1}))) return false;
    }
    if (camera.zoom_at(1,2,5,0) || !(camera.at(0,0)==parent.origin)) return false;

    // A 3-4-5 circle touches the origin. The tangent offset (4,-3)
    // lies strictly outside even when the linear term cancels exactly.
    Position center = parent.at({-3,-4});
    Axis radius;
    radius.add(0,5);
    for (int level : {-1,-64,-1000}) {
        ScaleFrame detail{parent.origin,level};
        if (circle_side(center,radius,detail.origin)!=0 ||
            circle_side(center,radius,detail.at({-1,0}))!=1 ||
            circle_side(center,radius,detail.at({1,0}))!=-1 ||
            circle_side(center,radius,detail.at({4,-3}))!=-1) return false;
    }
    return true;
}

} // namespace mlt::experimental
