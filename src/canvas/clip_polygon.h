#pragma once
#include <vector>

namespace mlt {

// Half-open horizontal runs outside a selection in top-down tile pixels.
struct ExportClip {
    struct Span { int row, first, end; };
    std::vector<Span> spans;
    unsigned char rgba[4]{};
};

struct ClipVertex { double x,y; };

// Keep the entire contour until clipping. Discarding offscreen edges first
// loses the parity of a mask that completely encloses the requested tile.
inline void clip_polygon(std::vector<ClipVertex>& polygon,double left,double top,double right,double bottom)
{
    std::vector<ClipVertex> out;
    auto clip = [&](double ClipVertex::*axis, double bound, bool lower) {
        if (polygon.empty()) return;
        out.clear();
        ClipVertex a=polygon.back();
        for (ClipVertex b : polygon) {
            bool insideA=lower ? a.*axis>=bound : a.*axis<=bound;
            bool insideB=lower ? b.*axis>=bound : b.*axis<=bound;
            if (insideA!=insideB) {
                double t=(bound-a.*axis)/(b.*axis-a.*axis);
                ClipVertex edge{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t};
                edge.*axis=bound;
                out.push_back(edge);
            }
            if (insideB) out.push_back(b);
            a=b;
        }
        polygon.swap(out);
    };
    clip(&ClipVertex::x,left,true);
    clip(&ClipVertex::x,right,false);
    clip(&ClipVertex::y,top,true);
    clip(&ClipVertex::y,bottom,false);
}

} // namespace mlt
