// Visibility in canvas coordinates. A mask chain is an intersection of
// even-odd regions. Inverted contours remove space instead of adding it.
static Rect
mask_unbounded_rect()
{
    Rect result{};
    result.left=result.top=INT64_MIN;
    result.right=result.bottom=INT64_MAX;
    return result;
}

static bool
clip_mask_bounds(Rect& bounds, const StrokeMask* mask)
{
    for (; mask; mask=mask->parent) {
        if (mask->inverted) continue;
        bounds.left=max(bounds.left,mask->bounds.left);
        bounds.top=max(bounds.top,mask->bounds.top);
        bounds.right=min(bounds.right,mask->bounds.right);
        bounds.bottom=min(bounds.bottom,mask->bounds.bottom);
        if (bounds.left>=bounds.right || bounds.top>=bounds.bottom) return false;
    }
    return true;
}

// A redrawn outline gets a new shape id. Compare the vertices as well,
// including a reversed winding or a different first vertex.
static bool
sel_same_outline(const StrokeMask* a,const StrokeMask* b)
{
    if (a==b || (a->shape && a->shape==b->shape)) return true;
    if (a->count!=b->count || memcmp(&a->bounds,&b->bounds,sizeof(Rect))) return false;
    i64 n=a->count, budget=4*n;
    for (i64 i=0;i<n && budget>0;++i) {
        if (!(a->points[0]==b->points[i])) continue;
        for (int sign : {1,-1}) {
            i64 j=1;
            while (j<n && --budget>0 && a->points[j]==b->points[(i+n+sign*j)%n]) ++j;
            if (j==n) return true;
        }
    }
    return false;
}

// Express the clipped contours directly in the handle axes. Rotating a
// canvas-aligned bounding rectangle would introduce large empty corners.
struct SelExtent {
    v2l origin;
    double cs,sn;
    double left=1e300,right=-1e300,top=1e300,bottom=-1e300;
    void include(v2l base,double x=0,double y=0) {
        x+=canvas_coordinate_difference(base.x,origin.x);
        y+=canvas_coordinate_difference(base.y,origin.y);
        double u=x*cs+y*sn,v=y*cs-x*sn;
        left=min(left,u);
        right=max(right,u);
        top=min(top,v);
        bottom=max(bottom,v);
    }
};

// Between vertices and edge crossings the order of the polygon edges
// is constant. A horizontal scan gives the exact clipped spans throughout
// such a band, including holes and self-intersections. Work relative to
// the query so a distant canvas origin does not affect the comparisons.
// If the arrangement exceeds the work budget, keep the conservative box.
static bool
sel_clip_area(Rect& bounds,const StrokeMask* chain,const StrokeMask* region=nullptr,bool outside=false,SelExtent* extent=nullptr)
{
    if (!clip_mask_bounds(bounds,chain)) return false;
    if (region && !outside && !clip_mask_bounds(bounds,region)) return false;
    if (!chain && !region) return true;
    if (bounds.left>=bounds.right || bounds.top>=bounds.bottom) return false;
    struct Edge {
        double top,bottom,x,dx;
        size_t contour;
        double at(double y) const { return x+(y-top)*dx; }
    };
    const double width=canvas_coordinate_difference(bounds.right,bounds.left);
    const double height=canvas_coordinate_difference(bounds.bottom,bounds.top);
    if (width>CANVAS_LOCAL_TRANSFORM_LIMIT || height>CANVAS_LOCAL_TRANSFORM_LIMIT) return true;
    std::vector<double> rows{0,height};
    std::vector<Edge> edges{{0,height,0,0,0},{0,height,width,0,0}};
    std::vector<u8> initial{0},inside;
    size_t count=0;
    auto add=[&](const StrokeMask* m,bool inverted) {
        if (m->bounds.right<=bounds.left || m->bounds.left>=bounds.right ||
            m->bounds.bottom<=bounds.top || m->bounds.top>=bounds.bottom) return true;
        count+=m->count;
        if (count>65536) return false;
        auto index=initial.size();
        initial.push_back(inverted);
        for (i32 i=0,j=m->count-1;i<m->count;j=i++) {
            auto a=m->points[j], b=m->points[i];
            if (a.y>b.y) std::swap(a,b);
            if (a.y==b.y || a.y>=bounds.bottom || b.y<=bounds.top) continue;
            // Only crossings to the left affect parity inside the query.
            if (min(a.x,b.x)>bounds.right) continue;
            double y=canvas_coordinate_difference(a.y,bounds.top);
            double end=canvas_coordinate_difference(b.y,bounds.top);
            double x=canvas_coordinate_difference(a.x,bounds.left);
            double dx=canvas_coordinate_difference(b.x,a.x);
            if (max(max(fabs(x),fabs(dx)),max(fabs(y),fabs(end)))>CANVAS_LOCAL_TRANSFORM_LIMIT) return false;
            edges.push_back({y,end,x,dx/(end-y),index});
            if (y>0) rows.push_back(y);
            if (end<height) rows.push_back(end);
        }
        return true;
    };
    if (region && !add(region,outside)) return true;
    for (auto* m=chain;m;m=m->parent) if (!add(m,m->inverted)) return true;
    std::sort(rows.begin(),rows.end());
    rows.erase(std::unique(rows.begin(),rows.end()),rows.end());
    constexpr size_t budget=8000000;
    if (rows.size()>budget/edges.size()) return true;
    size_t work=rows.size()*edges.size();
    std::vector<size_t> active;
    std::vector<double> cuts;
    SelExtent projected{};
    if (extent) projected=*extent;
    double left=width,right=0,top=height,bottom=0;
    for (size_t row=1;row<rows.size();++row) {
        double y=rows[row-1],end=rows[row];
        active.clear();
        cuts={y,end};
        for (size_t i=0;i<edges.size();++i) {
            auto& a=edges[i];
            if (a.top>=end || a.bottom<=y) continue;
            for (size_t j:active) {
                if (++work>budget) return true;
                auto& b=edges[j];
                double u=a.at(y)-b.at(y),v=a.at(end)-b.at(end);
                if ((u<0 && v>0) || (u>0 && v<0))
                    cuts.push_back(y+(end-y)*(u/(u-v)));
            }
            active.push_back(i);
        }
        std::sort(cuts.begin(),cuts.end());
        for (size_t k=1;k<cuts.size();++k) {
            double lo=cuts[k-1],hi=cuts[k];
            if (lo>=hi) continue;
            work+=active.size();
            if (work>budget) return true;
            double mid=(lo+hi)*.5;
            std::sort(active.begin(),active.end(),[&](size_t a,size_t b) {
                return edges[a].at(mid)<edges[b].at(mid);
            });
            inside=initial;
            size_t missing=std::count(inside.begin(),inside.end(),u8(0));
            const Edge* start=nullptr;
            for (size_t i:active) {
                auto& e=edges[i];
                if (!missing && start && start->at(mid)<e.at(mid)) {
                    if (!extent) return true;
                    v2l base{bounds.left,bounds.top};
                    for (double y0:{lo,hi}) {
                        projected.include(base,start->at(y0),y0);
                        projected.include(base,e.at(y0),y0);
                    }
                    left=min(left,min(start->at(lo),start->at(hi)));
                    right=max(right,max(e.at(lo),e.at(hi)));
                    top=min(top,lo);
                    bottom=max(bottom,hi);
                }
                if (inside[e.contour]) ++missing;
                else --missing;
                inside[e.contour]^=1;
                if (!missing) start=&e;
            }
        }
    }
    if (left>=right || top>=bottom) return false;
    if (extent) *extent=projected;
    bounds.right=bounds.left+i64(ceil(min(width,right)));
    bounds.bottom=bounds.top+i64(ceil(min(height,bottom)));
    bounds.left+=i64(floor(max(0.,left)));
    bounds.top+=i64(floor(max(0.,top)));
    return true;
}

// Include rectangle corners that can reach past the centerline box.
static Rect
sel_paint_box(const Stroke* stroke)
{
    Rect box=stroke->bounding_rect;
    const auto& brush=stroke->brush;
    if (brush.shape==BrushShape_RECTANGLE) {
        double extra=ceil(brush.radius*(hypot(1.,brush.shape_aspect)-1.));
        if (extra>0) box=rect_enlarge(box,extra>=double(INT64_MAX)?INT64_MAX:i64(extra));
    }
    return box;
}

// A raster fringe may reach beyond the geometric tip. Cull only if the
// positive masks themselves are disjoint, independent of zoom.
static bool
masked_render_bounds(const Stroke* stroke, Rect& bounds)
{
    Rect tip=sel_paint_box(stroke);
    bounds=tip;
    if (clip_mask_bounds(bounds,stroke->mask)) return true;
    bounds=tip;
    Rect mask=mask_unbounded_rect();
    return clip_mask_bounds(mask,stroke->mask);
}
