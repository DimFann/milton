bool
speckle_map_valid(const SpeckleMap& map)
{
    if ( map.count < 1 || map.count > MAX_BRISTLES ) { return false; }
    for ( i32 i = 0; i < map.count; ++i ) {
        const Speckle& s = map.tips[i];
        if ( s.radius < 1 || s.radius > 1000 || s.x < -1000 || s.x > 1000 || s.y < -1000 || s.y > 1000
             || s.minor < 0 || s.minor > s.radius || (s.minor && s.minor * 20 < s.radius)
             || s.angle < -360 || s.angle > 360 || (!s.minor && s.angle)
             || s.x*s.x + s.y*s.y > (1000 - s.radius)*(1000 - s.radius) ) { return false; }
    }
    return true;
}

bool
speckle_map_equal(const SpeckleMap& a, const SpeckleMap& b)
{
    return a.count == b.count && memcmp(a.tips, b.tips, a.count * sizeof(Speckle)) == 0;
}

static bool
speckle_map_parse(const u8* source, size_t bytes, SpeckleMap* map)
{
    char data[8193] = {};
    if ( bytes >= sizeof(data) || memchr(source, 0, bytes) ) { return false; }
    memcpy(data, source, bytes);
    char* cursor = data;
    auto token = [&]() {
        cursor += strspn(cursor, " \t\r\n");
        char* start = cursor;
        cursor += strcspn(cursor, " \t\r\n");
        if ( *cursor ) { *cursor++ = 0; }
        return start;
    };
    if ( strcmp(token(), "SPKL") ) { return false; }
    const char* version = token();
    const bool v2 = !strcmp(version, "2");
    if ( !v2 && strcmp(version, "1") ) { return false; }
    SpeckleMap parsed = {};
    for (;;) {
        const char* kind = token();
        if ( !*kind ) { break; }
        const bool ellipse = v2 && !strcmp(kind, "ellipse");
        if ( (!ellipse && strcmp(kind, "circle")) || parsed.count == MAX_BRISTLES ) { return false; }
        Speckle& s = parsed.tips[parsed.count++];
        i32* fields[] = {&s.x, &s.y, &s.radius, &s.minor, &s.angle};
        for ( i32 i = 0; i < (ellipse ? 5 : 3); ++i ) {
            char* start = token();
            char* end = nullptr;
            const long value = strtol(start, &end, 10);
            if ( end == start || *end || value < -1000 || value > 1000 ) { return false; }
            *fields[i] = (i32)value;
        }
        if ( ellipse && s.minor == 0 ) { return false; }
    }
    if ( !speckle_map_valid(parsed) ) { return false; }
    *map = parsed;
    return true;
}

bool
speckle_map_load(const PATH_CHAR* path, SpeckleMap* map)
{
    FILE* file = platform_fopen(path, TO_PATH_STR("rb"));
    if ( !file ) { return false; }
    u8 data[8193];
    const size_t bytes = fread(data, 1, sizeof(data), file);
    const bool ok = !ferror(file) && speckle_map_parse(data, bytes, map);
    fclose(file);
    return ok;
}

const SpeckleMap*
canvas_speckle_map(CanvasState* canvas, const SpeckleMap& map)
{
    if ( !speckle_map_valid(map) ) { return nullptr; }
    for ( const SpeckleMap* saved : canvas->speckle_maps ) {
        if ( speckle_map_equal(*saved, map) ) { return saved; }
    }
    if ( canvas->speckle_maps.count >= 4096 ) { return nullptr; }
    SpeckleMap* saved = arena_alloc_elem(&canvas->arena, SpeckleMap);
    *saved = map;
    const SpeckleMap* immutable = saved;
    push(&canvas->speckle_maps, immutable);
    return saved;
}

bool
bristle_point_fits(v2l point, i64 radius)
{
    // Include the tolerance allowed for stored brush axes.
    const double extent = ceil((double)radius * 1.001);
    i64 limit;
    return radius > 0
        && canvas_add_integral_offset(point.x, -extent, &limit)
        && canvas_add_integral_offset(point.x, extent, &limit)
        && canvas_add_integral_offset(point.y, -extent, &limit)
        && canvas_add_integral_offset(point.y, extent, &limit);
}

static Brush
bristle_tip_brush(const Brush& b, const Speckle& tip)
{
    Brush brush = b;
    brush.shape = BrushShape_ROUND;
    brush.radius = max((i64)1, (i64)round(b.radius * (tip.radius / 1000.0)));
    brush.tilt_angle = 0;
    if ( tip.minor && tip.minor != tip.radius ) {
        const f32 a = tip.radians(), c = cosf(a), s = sinf(a);
        brush.shape = BrushShape_ELLIPSE;
        brush.shape_aspect = (f32)tip.minor / tip.radius;
        brush.shape_axis_x = b.shape_axis_x*c - b.shape_axis_y*s;
        brush.shape_axis_y = b.shape_axis_x*s + b.shape_axis_y*c;
    }
    return brush;
}

// Only rendering expands a master path; selection, history and persistence keep it intact.
bool
bristle_strand(const Stroke& path, const Speckle& tip, v2l* points, f32* angles, Stroke* strand)
{
    const Brush& b = path.brush;
    for ( i32 i = 0; i < path.num_points; ++i ) {
        const double c = path.angles ? cos(path.angles[i]) : b.shape_axis_x;
        const double s = path.angles ? sin(path.angles[i]) : b.shape_axis_y;
        double radius = (double)b.radius;
        if ( b.pressure_size ) { radius *= b.pressure_size_min + (1.0 - b.pressure_size_min) * path.pressures[i]; }
        const double x = tip.x / 1000.0, y = tip.y / 1000.0 * b.shape_aspect;
        if ( !canvas_add_integral_offset(path.points[i].x, round(radius * (x*c - y*s)), &points[i].x)
             || !canvas_add_integral_offset(path.points[i].y, round(radius * (x*s + y*c)), &points[i].y) ) {
            return false;
        }
    }
    *strand = path;
    strand->bristles = nullptr;
    strand->points = points;
    strand->angles = nullptr;
    strand->render_handle = 0;
    strand->brush = bristle_tip_brush(b, tip);
    if ( strand->brush.shape == BrushShape_ELLIPSE ) {
        const f32 a = tip.radians();
        if ( path.angles ) {
            strand->angles = angles;
            for ( i32 i = 0; i < path.num_points; ++i ) {
                angles[i] = atan2f(sinf(path.angles[i] + a), cosf(path.angles[i] + a));
            }
        }
    }
    strand->bounding_rect = bounding_box_for_stroke(strand);
    return true;
}
