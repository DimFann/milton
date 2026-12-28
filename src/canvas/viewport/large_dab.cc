// SPDX-License-Identifier: GPL-3.0-or-later
// Build a local coverage mask for hard tips too large for direct projection.
// The mask is transient. Never attach it to the document mask list.
struct LargeDab {
    using Frame = mlt::experimental::ScaleFrame;
    using Axis = mlt::experimental::Axis;
    static constexpr i64 extent = i64(1)<<37;
    v2l point{};
    std::vector<v2l> expected;
    i64 radius = 0;
    StrokeMask boundary{};
    std::vector<v2l> polygon;
    bool crossing = false;
    float opacity = 1;

    // Preserve relative distances, tip spacing and sample order when
    // project() would clamp the centerline and radius independently.
    // The normal GPU path still applies pressure, hardness and buildup.
    std::vector<v2l> replay;
    i64 replay_radius=0;
    void rescale(const std::vector<v2l>& points,i64 r,const Frame& source,const Frame& target) {
        crossing=false;
        replay_radius=i64(1)<<48;
        double scale=double(replay_radius)/r;
        auto coordinate=[&](const Axis& value) {
            return i64(llround(clamp(value.relative(source.level)*scale,-0x1p60,0x1p60)));
        };
        replay.reserve(points.size());
        for (auto p:points) {
            auto center=source.at({p.x,p.y});
            replay.push_back({coordinate(center.x-target.origin.x),coordinate(center.y-target.origin.y)});
        }
    }

    void finish() {
        if (polygon.size()<3) { point.x=8*extent; return; }
        boundary = {};
        boundary.points = polygon.data();
        boundary.count = i32(polygon.size());
        boundary.bounds = bounding_rect_for_points(boundary.points,boundary.count);
        boundary.depth = 1;
        static u64 serial = u64(1)<<63;
        boundary.shape = boundary.serial = ++serial;
        crossing = true;
    }

    void clip(double x,double y,double offset) {
        if (polygon.empty()) return;
        if (offset>2*extent) { polygon.clear(); return; }
        if (offset>=-2*extent) {
            auto input = std::move(polygon);
            polygon.clear();
            v2l prev = input.back();
            double a = x*prev.x+y*prev.y-offset;
            for (auto p : input) {
                double b = x*p.x+y*p.y-offset;
                if ((a<0)!=(b<0)) {
                    double t = a/(a-b);
                    polygon.push_back({i64(llround(prev.x+t*(p.x-prev.x))),
                                       i64(llround(prev.y+t*(p.y-prev.y)))});
                }
                if (b>=0) polygon.push_back(p);
                prev=p;
                a=b;
            }
        }
    }

    // At radii above 2^78 units the curvature over this window contributes
    // less than one unit. A tapered capsule is the union of disks. Minimize
    // |center + t*delta|^2 - (r + t*dr)^2 over [0,1] to find its boundary.
    // The complement of a union of local half-planes is a convex polygon.
    bool path(const std::vector<v2l>& points,i64 r,const Stroke& st,
              const Frame& source,const Frame& target) {
        if (st.flags & StrokeFlag_PRESSURE_TO_OPACITY) {
            for (int i=1; i<st.num_points; ++i)
                if (st.pressures[i]!=st.pressures[0]) return false;
        }
        auto sample_radius = [&](int i) {
            Axis value;
            value.add(source.level,r);
            return value.scaled(mlt::pressure_factor(st.pressures[i],
                st.brush.pressure_size_min,st.brush.pressure_size));
        };
        point={};
        crossing=false;
        bool intersects=false;
        polygon={{-extent,-extent},{extent,-extent},{extent,extent},{-extent,extent}};
        for (int i=1; i<st.num_points; ++i) {
            auto start=source.at({points[i-1].x,points[i-1].y});
            auto end=source.at({points[i].x,points[i].y});
            Axis x=start.x-target.origin.x, y=start.y-target.origin.y;
            Axis u=end.x-start.x, v=end.y-start.y;
            Axis a=sample_radius(i-1), b=sample_radius(i), dr=b-a;
            if (a.relative(target.level)<0x1p78 || b.relative(target.level)<0x1p78) return false;
            Axis denom=u.squared()+v.squared()-dr.squared();
            Axis dot=x*u+y*v-a*dr;
            Axis field=x.squared()+y.squared()-a.squared();
            double dx=x.relative(source.level), dy=y.relative(source.level);
            double scale=1;
            i64 power=i64(source.level)+target.level;
            if (denom.sign()>0 && dot.sign()<0 && (dot+denom).sign()>0) {
                scale=denom.relative(2LL*source.level);
                double t=-dot.relative(2LL*source.level)/scale;
                dx+=t*u.relative(source.level);
                dy+=t*v.relative(source.level);
                field=field*denom-dot.squared();
                power+=2LL*source.level;
            } else if ((denom+dot.scaled(2)).sign()<0) {
                x=end.x-target.origin.x;
                y=end.y-target.origin.y;
                dx=x.relative(source.level);
                dy=y.relative(source.level);
                field=x.squared()+y.squared()-b.squared();
            }
            double length=hypot(dx,dy);
            if (!std::isfinite(length)) continue;
            if (length==0) return true;
            double offset=field.relative(power)/(2*length*scale);
            if (offset>2*extent) continue;
            if (offset< -2*extent) return true;
            intersects=true;
            clip(-dx/length,-dy/length,-offset);
            if (polygon.size()<3) return true;
        }
        if (!intersects) point.x=8*extent;
        else {
            finish();
            boundary.inverted=true;
        }
        return true;
    }

    // Isolated hard bristles resolve as the union of their tips. At this
    // magnification each curved boundary is locally a half-plane. Keep the
    // complement as one convex clip, including rotated elliptical tips.
    bool bristle(v2l center,i64 radius,double pressure,const Stroke& st,
                 const Frame& source,const Frame& target) {
        Stroke master=st;
        master.points=&center;
        master.brush.radius=radius;
        master.large_dab=nullptr;
        point={};
        crossing=false;
        polygon={{-extent,-extent},{extent,-extent},{extent,extent},{-extent,extent}};
        bool hit=false;
        for (int i=0;i<st.bristles->count;++i) {
            Stroke strand{};
            v2l tip{};
            f32 angle=0;
            if (!bristle_strand(master,st.bristles->tips[i],&tip,&angle,&strand)) return false;
            auto p=source.at({tip.x,tip.y});
            Axis x=p.x-target.origin.x, y=p.y-target.origin.y, size;
            size.add(source.level,strand.brush.radius);
            size=size.scaled(pressure);
            if (size.relative(target.level)<0x1p90) return false;
            Axis u=x,v=y;
            double c=1,s=0,aspect=1;
            if (strand.brush.shape==BrushShape_ELLIPSE) {
                c=strand.angles ? cos(angle) : strand.brush.shape_axis_x;
                s=strand.angles ? sin(angle) : strand.brush.shape_axis_y;
                aspect=strand.brush.shape_aspect;
                u=x.scaled(c)+y.scaled(s);
                v=y.scaled(c)-x.scaled(s);
            }
            double a=u.relative(source.level)*aspect*aspect,b=v.relative(source.level);
            double nx=a*c-b*s, ny=a*s+b*c, length=hypot(nx,ny);
            if (!std::isfinite(length)) continue;
            if (!length) return true;
            auto residual=u.scaled(aspect).squared()+v.squared()-size.scaled(aspect).squared();
            double offset=residual.relative(i64(source.level)+target.level)/(2*length);
            if (offset>2*extent) continue;
            if (offset< -2*extent) return true;
            hit=true;
            clip(-nx/length,-ny/length,-offset);
            if (polygon.size()<3) return true;
        }
        if (!hit) point.x=8*extent;
        else { finish(); boundary.inverted=true; }
        return true;
    }

    // Clip a rotated hard rectangle against a bounded work area. Subtract
    // the extent before converting each signed side distance to double.
    void rectangle(const Axis& dx,const Axis& dy,const Axis& size,
                   const Stroke& st,i32 level) {
        double x = st.angles ? cos(st.angles[0]) : st.brush.shape_axis_x;
        double y = st.angles ? sin(st.angles[0]) : st.brush.shape_axis_y;
        double length = hypot(x,y);
        if (!(length>0)) { x=1; y=0; }
        else { x/=length; y/=length; }
        polygon = {{-extent,-extent},{extent,-extent},{extent,extent},{-extent,extent}};
        for (int i=0; i<4 && !polygon.empty(); ++i) {
            Axis reach = (i&1) ? size.scaled(st.brush.shape_aspect) : size;
            double offset = (dx.scaled(x)+dy.scaled(y)-reach).relative(level);
            clip(x,y,offset);
            double next = -y;
            y=x;
            x=next;
        }
        finish();
    }

    void prepare(v2l center,i64 radius_units,double pressure,const Stroke& st,
                 const Frame& source,const Frame& target) {
        auto p = source.at({center.x,center.y});
        auto dx = p.x-target.origin.x, dy = p.y-target.origin.y;
        Axis size;
        size.add(source.level,radius_units);
        size = size.scaled(pressure);
        double r = radius_units*pressure;
        point = {};
        crossing = false;
        polygon.clear();
        bool soft = (st.flags & StrokeFlag_DISTANCE_TO_OPACITY) && st.brush.hardness<k_max_hardness;
        bool box = st.brush.shape==BrushShape_RECTANGLE;
        double aspect = box ? st.brush.shape_aspect : 1;
        double x=dx.relative(source.level)/r, y=dy.relative(source.level)/r;
        double profile=hypot(x,y);
        if (box && (soft || st.brush.corner_radius>0)) {
            double c=st.angles ? cos(st.angles[0]) : st.brush.shape_axis_x;
            double s=st.angles ? sin(st.angles[0]) : st.brush.shape_axis_y;
            double length=hypot(c,s);
            if (!(length>0)) { c=1; s=0; }
            else { c/=length; s/=length; }
            double u=x*c+y*s, v=y*c-x*s;
            if (!std::isfinite(u) || !std::isfinite(v)) { point.x=8*extent; return; }
            double corner=aspect*st.brush.corner_radius;
            double a=fabs(u)-1+corner, b=fabs(v)-aspect+corner;
            profile=max(fabs(u),fabs(v)/aspect);
            if (corner>0) {
                double dist=hypot(max(0.,a),max(0.,b))+min(max(a,b),0.)-corner;
                profile=max(profile,1+dist/aspect);
                if (a>0 && b>0) {
                    // At a rounded corner use the disk tangent to both
                    // sides. Subtract its inset in sparse coordinates.
                    Axis radius=size.scaled(aspect).scaled(st.brush.corner_radius);
                    auto along=(size-radius).scaled(copysign(1.,u));
                    auto across=(size.scaled(aspect)-radius).scaled(copysign(1.,v));
                    dx=dx-along.scaled(c)+across.scaled(s);
                    dy=dy-along.scaled(s)-across.scaled(c);
                    size=radius;
                    r*=corner;
                    box=false;
                }
            }
        }
        if (soft) {
            // Only used when the feather is effectively constant over
            // the local window. Preserve premultiplied paint and erasers.
            double h=clamp((st.brush.hardness-1.)/(k_max_hardness-1.),0.,1.);
            double t=clamp((profile-h*h)/max(1.-h*h,0.0001),0.,1.);
            opacity=float((exp(-4*t*t)-exp(-4.))/(1-exp(-4.)));
        }
        if (box) {
            rectangle(dx,dy,size,st,target.level);
            return;
        }
        double nx = dx.relative(source.level)/r, ny = dy.relative(source.level)/r;
        if (hypot(nx,ny)>1.01) { point.x = 8*extent; return; }
        if (hypot(nx,ny)<0.99) return;

        // In target units the disk satisfies
        // n dot p >= (|center|^2 - r^2)/(2r) + |p|^2/(2r).
        // Cancel the constant exactly before reducing it to a scalar.
        auto residual = size.squared()-dx.squared()-dy.squared();
        double offset = -residual.relative(i64(source.level)+target.level)/(2.0*r);
        if (offset > 2*extent) { point.x = 8*extent; return; }
        if (offset < -2*extent) return;
        double inv = 1.0/size.relative(target.level);
        bool flip = fabs(ny)>fabs(nx);
        double major = flip ? ny : nx, minor = flip ? nx : ny;
        // Solve for the dominant coordinate with the cancellation-free
        // quadratic root. The far root is outside the local window.
        auto edge = [&](double t) {
            double c = offset-minor*t+0.5*inv*t*t;
            return 2*c/(major+copysign(sqrt(major*major-2*inv*c),major));
        };
        auto append = [&](double u,i64 t) {
            i64 coord = i64(llround(u));
            polygon.push_back(flip ? v2l{t,coord} : v2l{coord,t});
        };
        // The second derivative is bounded by 4/r in this window.
        // Keep chord error below two local units (1/512 px at scale 1024).
        i64 pieces = 1;
        while (pieces<65536 && extent*double(extent)*inv>double(pieces)*pieces) pieces*=2;
        for (i64 i=0; i<=pieces; ++i) {
            i64 t = -extent + (2*extent/pieces)*i;
            append(edge(double(t)),t);
        }
        double inside = copysign(8.0*extent,major);
        append(inside,extent);
        append(inside,-extent);
        finish();
    }
};

static const Stroke& local_dab_geometry(const Stroke& input, Stroke& local)
{
    if (input.mask && input.mask->render_clip) {
        Stroke clipped=input;
        clipped.mask=input.mask->render_clip;
        if (&local_dab_geometry(clipped,local)!=&local) local=clipped;
        return local;
    }
    auto* dab = input.large_dab;
    if (!dab || (dab->crossing && input.mask != dab->boundary.parent) || input.brush.radius!=dab->radius ||
        dab->expected.size()!=size_t(input.num_points) ||
        memcmp(dab->expected.data(),input.points,sizeof(v2l)*input.num_points)) return input;
    local = input;
    local.large_dab = nullptr;
    if (!dab->replay.empty()) {
        local.points=dab->replay.data();
        local.brush.radius=dab->replay_radius;
        local.bounding_rect=bounding_box_for_stroke(&local);
        return local;
    }
    local.points = &dab->point;
    local.num_points = 1;
    local.bristles = nullptr;
    local.flags &= ~StrokeFlag_BRISTLE_ISOLATED;
    local.brush.shape = BrushShape_ROUND;
    local.brush.radius = 3*LargeDab::extent;
    local.brush.pressure_size = 0;
    local.flags &= ~StrokeFlag_DISTANCE_TO_OPACITY;
    local.brush.alpha *= dab->opacity;
    local.brush.color.r *= dab->opacity;
    local.brush.color.g *= dab->opacity;
    local.brush.color.b *= dab->opacity;
    local.brush.color.a *= dab->opacity;
    local.mask = dab->crossing ? &dab->boundary : input.mask;
    local.bounding_rect = bounding_box_for_stroke(&local);
    return local;
}
