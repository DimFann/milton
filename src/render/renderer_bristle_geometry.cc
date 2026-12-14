// Limit float endpoint error and leave long segments to the CPU precision clipper.
static double
gpu_master_limit(const RenderBackend* r)
{
    // Keep one unit of offset rounding within 1/256 pixel. With 12 low bits
    // stored separately, the high part is exact throughout this range.
    if ( r->scale < 256 ) { return 0; }
    return min((double)(1LL << 35), min(16384.0 * r->scale, 8.0 * r->precision_view_extent));
}

// One set of endpoint and corner buffers per master. Each tip still has its
// own depth, brush parameters, revision and ordered draw.
static bool
gpu_can_expand_bristles(RenderBackend* r, const Stroke* stroke, double* extent)
{
#if defined(TESTING)
    if ( r->cpu_bristles ) { return false; }
#endif
    const Brush& b = stroke->brush;
    if ( STROKE_DEBUG_VIZ || b.bitmap || stroke->num_points < 1 || b.radius <= 0
         || b.radius > (i64)r->scale * 1024 || b.pressure_size_min < 0 || b.pressure_size_min > 1 ) {
        return false;
    }
    const double limit = gpu_master_limit(r);
    if ( !limit ) { return false; }
    for ( i32 i = 0; i < stroke->num_points; ++i ) {
        v2l point = stroke->points[i];
        double x = fabs(canvas_coordinate_difference(point.x, r->render_center.x));
        double y = fabs(canvas_coordinate_difference(point.y, r->render_center.y));
        *extent = max(*extent, max(x, y) + 1.001 * b.radius);
        if ( *extent > limit || !bristle_point_fits(point, b.radius)
             || !(stroke->pressures[i] >= 0 && stroke->pressures[i] <= 1)
             || (stroke->angles && fabsf(stroke->angles[i]) > 4.0f) ) { return false; }
    }
    return true;
}

static void
gpu_pack_master_segment(RenderBackend* r, v2l a, v2l b, v2f* high_a, v2f* high_b, v4f* corners)
{
    // Split before converting to float so the tip offset is added before
    // rounding large coordinates. Bias the low bits by one to encode the
    // quad corner in the signs of x/y even when both remainders are zero.
    auto split = [](i64 value, f32* high) {
        i64 low = value & 4095;
        *high = (f32)(value - low);
        return (f32)(low + 1);
    };
    f32 ax = split(a.x - r->render_center.x, &high_a->x);
    f32 ay = split(a.y - r->render_center.y, &high_a->y);
    f32 bx = split(b.x - r->render_center.x, &high_b->x);
    f32 by = split(b.y - r->render_center.y, &high_b->y);
    corners[0] = {-ax, -ay, bx, by};
    corners[1] = {-ax,  ay, bx, by};
    corners[2] = { ax,  ay, bx, by};
    corners[3] = { ax, -ay, bx, by};
}

static void
gpu_set_bristle_tips(RenderBackend* r, const Stroke* stroke, RenderElement* root)
{
    RenderElement* first = root->bristle_elements;
    const Brush& b = stroke->brush;
    for ( i32 i = 0; i < root->bristle_count; ++i ) {
        RenderElement& child = root->bristle_elements[i];
        if ( i ) {
            child = *first;
            child.borrows_buffers = true;
            child.revision = ++r->stroke_revision;
            r->stroke_z = (r->stroke_z + 1) % (MAX_DEPTH_VALUE - 1);
        }
        const Speckle& tip = stroke->bristles->tips[i];
        const Brush brush = bristle_tip_brush(b, tip);
        child.shape = brush.shape;
        child.radius = brush.radius;
        child.shape_axis_x = brush.shape_axis_x;
        child.shape_axis_y = brush.shape_axis_y;
        child.shape_aspect = brush.shape_aspect;
        const double x = tip.x / 1000.0, y = tip.y / 1000.0 * b.shape_aspect;
        const double c = stroke->angles ? 1.0 : b.shape_axis_x;
        const double s = stroke->angles ? 0.0 : b.shape_axis_y;
        child.tip = {(f32)(b.radius * (x*c - y*s)), (f32)(b.radius * (x*s + y*c)),
                     tip.radians(), (f32)(r->stroke_z + 1)};
    }
}
