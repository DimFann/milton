// SPDX-License-Identifier: GPL-3.0-or-later
// Clip before narrowing to editor coordinates. Two independently clamped
// endpoints can otherwise rotate a distant edge through the camera.
struct LargeMask {
    using Axis = mlt::experimental::Axis;
    using Frame = mlt::experimental::ScaleFrame;
    struct Vertex { Axis x,y,w; };
    StrokeMask mask{};
    std::vector<v2l> points;

    void prepare(StrokeMask& source,const std::vector<v2l>& original,
                 const Frame& from,const Frame& to,bool clip) {
        mask=source;
        mask.render_clip=nullptr;
        mask.owns_parent=false;
        if (mask.parent && mask.parent->render_clip) mask.parent=mask.parent->render_clip;
        source.render_clip=&mask;
        if (!clip) return;

        constexpr i64 extent=LargeDab::extent;
        std::vector<Vertex> polygon;
        polygon.reserve(original.size());
        Axis one;
        one.add(0,1);
        for (auto p : original) {
            auto q=from.at({p.x,p.y});
            polygon.push_back({q.x-to.origin.x,q.y-to.origin.y,one});
        }
        for (int side=0;side<4 && polygon.size()>=3;++side) {
            Axis plane;
            plane.add(to.level,side&1 ? extent : -extent);
            auto distance=[&](const Vertex& v) {
                return (side<2 ? v.x : v.y)-plane*v.w;
            };
            auto input=std::move(polygon);
            polygon.clear();
            const Vertex* prev=&input.back();
            auto a=distance(*prev);
            int sign=side&1 ? -1 : 1;
            for (auto& p : input) {
                auto b=distance(p);
                if (a.sign()*b.sign()<0) {
                    // Homogeneous intersection. Positive denominators keep
                    // all subsequent half-plane comparisons exact.
                    auto intersect=[&](const Axis& u,const Axis& v) {
                        return b.sign()>0 ? u*b-v*a : v*a-u*b;
                    };
                    polygon.push_back({intersect(prev->x,p.x),intersect(prev->y,p.y),
                                       intersect(prev->w,p.w)});
                }
                if (sign*b.sign()>=0) polygon.push_back(p);
                prev=&p;
                a=std::move(b);
            }
        }
        points.clear();
        for (auto& v : polygon) {
            i64 power=v.w.components().rbegin()->first;
            double w=v.w.relative(power);
            auto local=[&](const Axis& q) { return i64(llround(q.relative(power+to.level)/w)); };
            points.push_back({local(v.x),local(v.y)});
        }
        if (points.size()<3) points={{extent,extent},{extent+1,extent},{extent,extent+1}};
        mask.points=points.data();
        mask.count=i32(points.size());
        mask.bounds=bounding_rect_for_points(mask.points,mask.count);
        static u64 serial=u64(1)<<62;
        mask.shape=mask.serial=++serial;
    }
};
