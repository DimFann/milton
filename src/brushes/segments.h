#pragma once

#include "sampler.h"

namespace mlt::segments {

// One projected axis and pressure per master sample. The tip table is
// independent of the length of the stroke. Positions use pixel centers.
struct PointData { float x,y,u,v,size,pressure; };
struct TipData { float x,y,radius,aspect,angle; };
struct Endpoint { float x,y,r; };

inline Endpoint endpoint(const PointData& p,const TipData& t)
{
    return {p.x+p.u*t.x-p.v*t.y,p.y+p.v*t.x+p.u*t.y,p.size*t.radius};
}

inline float feather(float x,float hardness)
{
    if (hardness>=1) return 1;
    float core=hardness*hardness;
    float a=unit((x-core)/std::fmax(1-core,0.0001f));
    return (std::exp(-4*a*a)-0.018315639f)/0.981684361f;
}

struct Path {
    std::vector<PointData> points;
    TipData tips[MAX_BRISTLES];
    int count;
    float mean;

    bool project(const Stroke& stroke,const Viewport& view) {
        const auto& b=stroke.brush;
        if (!b.continuous || b.mode==PaintMode::fill || b.mode==PaintMode::cut
            || (!b.bristles && b.tip!=Tip::round) || stroke.samples.empty()) return false;
        float flip=view.mirrored ? -1.f : 1.f;
        float radius=float(double(b.radius)/view.units_per_pixel);
        // Very distant endpoints need the double-precision path clipper.
        if (!stroke.scaled_path && radius>1048576) return false;
        points.clear();
        points.reserve(stroke.samples.size()+1);
        for (const auto& sample : stroke.samples) {
            double x,y;
            // A rescaled infinite path must stay on the continuous
            // segment shader. Clipping to dabs changes opacity and buildup.
            if (stroke.scaled_path) {
                double dx=distance_axis(sample.point.x,view.center.x)/view.units_per_pixel;
                double dy=distance_axis(sample.point.y,view.center.y)/view.units_per_pixel;
                double c=std::cos(view.rotation),s=std::sin(view.rotation);
                x=view.anchor.x+flip*(dx*c+dy*s);
                y=view.anchor.y+dy*c-dx*s;
            } else if (!view.project(sample.point,x,y) || std::abs(x)>1048576 || std::abs(y)>1048576) return false;
            float angle=float(flip*(sample.tilt-view.rotation));
            float size=pressure_factor(sample.pressure,b.minimum_size,b.pressure_size);
            points.push_back({float(x-0.5),float(y-0.5),std::cos(angle)*size,std::sin(angle)*size,size,sample.pressure});
        }
        if (points.size()==1) points.push_back(points.front());
        count=b.bristles ? b.bristles->count : 1;
        tips[0]={0,0,radius,1,0};
        if (b.bristles) for (int i=0;i<count;++i) {
            const auto& t=b.bristles->tips[i];
            tips[i]={flip*t.x*radius/1000,t.y*radius*b.aspect/1000,
                     float(std::fmax(1.,std::round(double(b.radius)*t.radius/1000))/view.units_per_pixel),
                     t.minor ? float(t.minor)/t.radius : 1.f,flip*t.radians()};
        }
        mean=0;
        for (int i=0;i<8;++i) mean+=feather((i+0.5f)/8,b.hardness)/8;
        return true;
    }
};

} // namespace mlt::segments
