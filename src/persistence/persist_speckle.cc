static constexpr u32 SPECKLE_MAPS_FOOTER_MAGIC = 0x314B5053; // SPK1

static bool
write_speckle_map(FILE* file, const SpeckleMap& map)
{
    static_assert(sizeof(Speckle) == 5 * sizeof(i32), "SPKL binary layout changed");
    return speckle_map_valid(map)
        && write_data(&map.count, sizeof(i32), 1, file)
        && write_data(map.tips, sizeof(Speckle), map.count, file);
}

static bool
read_speckle_map(FILE* file, SpeckleMap* map)
{
    *map = {};
    return fread_checked(&map->count, sizeof(i32), 1, file)
        && map->count >= 1 && map->count <= MAX_BRISTLES
        && fread_checked(map->tips, sizeof(Speckle), map->count, file)
        && speckle_map_valid(*map);
}

static bool
write_speckle_maps_footer(CanvasState* canvas, FILE* file)
{
    struct Reference { i32 layer; i64 stroke; u32 map; };
    std::vector<const SpeckleMap*> maps;
    std::vector<Reference> references;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            Stroke* stroke = get(&layer->strokes, i);
            if ( !stroke->bristles ) { continue; }
            u32 index = 0;
            while ( index < maps.size() && !speckle_map_equal(*maps[index], *stroke->bristles) ) { ++index; }
            if ( index == maps.size() ) { maps.push_back(stroke->bristles); }
            references.push_back({layer->id, i, index});
        }
    }
    const u32 count = (u32)maps.size();
    const u64 refs = references.size();
    if ( count > 4096
         || !write_data(&SPECKLE_MAPS_FOOTER_MAGIC, sizeof(u32), 1, file)
         || !write_data(&count, sizeof(count), 1, file) ) { return false; }
    for ( const SpeckleMap* map : maps ) {
        if ( !write_speckle_map(file, *map) ) { return false; }
    }
    if ( !write_data(&refs, sizeof(refs), 1, file) ) { return false; }
    for ( const Reference& ref : references ) {
        if ( !write_data(&ref.layer, sizeof(ref.layer), 1, file)
             || !write_data(&ref.stroke, sizeof(ref.stroke), 1, file)
             || !write_data(&ref.map, sizeof(ref.map), 1, file) ) { return false; }
    }
    return true;
}

static bool
read_speckle_maps_footer(CanvasState* canvas, FILE* file, bool allow_empty = false)
{
    u32 count = 0;
    if ( !fread_checked(&count, sizeof(count), 1, file) || (!count && !allow_empty) || count > 4096 ) { return false; }
    std::vector<const SpeckleMap*> maps;
    for ( u32 i = 0; i < count; ++i ) {
        SpeckleMap map = {};
        if ( !read_speckle_map(file, &map) ) { return false; }
        const SpeckleMap* saved = canvas_speckle_map(canvas, map);
        if ( !saved ) { return false; }
        maps.push_back(saved);
    }
    u64 strokes = 0, refs = 0;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) { strokes += layer->strokes.count; }
    if ( !fread_checked(&refs, sizeof(refs), 1, file) || (!refs != !count) || refs > strokes ) { return false; }
    for ( u64 i = 0; i < refs; ++i ) {
        i32 id = 0;
        i64 index = 0;
        u32 map = 0;
        if ( !fread_checked(&id, sizeof(id), 1, file)
             || !fread_checked(&index, sizeof(index), 1, file)
             || !fread_checked(&map, sizeof(map), 1, file) || map >= count ) { return false; }
        Layer* layer = layer::get_by_id(canvas->root_layer, id);
        if ( !layer || index < 0 || index >= layer->strokes.count ) { return false; }
        Stroke* stroke = get(&layer->strokes, index);
        if ( stroke->bristles || stroke->num_points <= 0
             || stroke->brush.shape != BrushShape_BRISTLE
             || (stroke->flags & (StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_FILL | StrokeFlag_OPACITY_SMOOTH))
             || !(stroke->brush.pressure_size_min >= 0 && stroke->brush.pressure_size_min <= 1)
             || !(stroke->brush.shape_aspect >= 0.05f && stroke->brush.shape_aspect <= 1.0f)
             || !(hypot(stroke->brush.shape_axis_x, stroke->brush.shape_axis_y) > 0.999
                  && hypot(stroke->brush.shape_axis_x, stroke->brush.shape_axis_y) < 1.001) ) { return false; }
        for ( i32 p = 0; p < stroke->num_points; ++p ) {
            if ( !bristle_point_fits(stroke->points[p], stroke->brush.radius)
                 || !(stroke->pressures[p] >= 0 && stroke->pressures[p] <= 1) ) { return false; }
        }
        stroke->bristles = maps[map];
    }
    return true;
}
