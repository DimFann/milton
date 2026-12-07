static constexpr u32 BITMAP_TIPS_FOOTER_MAGIC = 0x31505442;  // BTP1

struct BitmapTipReference
{
    i32 layer;
    i64 stroke;
    u32 tip;
    double phase;
    f32 spacing;
    i64 draw_scale;
};

static u32
bitmap_tip_save_version(CanvasState* canvas, u32 version)
{
    if ( canvas->bitmap_tips.count ) {
        for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
            for ( i64 i = 0; i < layer->strokes.count; ++i ) {
                if ( get(&layer->strokes, i)->brush.bitmap ) { return MLT_VERSION_BITMAP_DRAW_SCALE; }
            }
        }
    }
    return version >= MLT_VERSION_BITMAP_TIPS ? MLT_VERSION_WIDE_BRUSH : version;
}

static bool
write_bitmap_tips_footer(CanvasState* canvas, FILE* file)
{
    std::vector<const BitmapTip*> tips;
    std::vector<BitmapTipReference> references;

    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        const BitmapTip* previous = nullptr;
        u32 index = 0;
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            const Brush& brush = get(&layer->strokes, i)->brush;
            const BitmapTip* tip = brush.bitmap;
            if ( !tip ) { continue; }
            if ( tip != previous ) {
                index = 0;
                while ( index < tips.size() && tips[index] != tip ) { ++index; }
                if ( index == tips.size() ) { tips.push_back(tip); }
                previous = tip;
            }
            const f32 spacing = bitmap_spacing_valid(brush.bitmap_spacing) ? brush.bitmap_spacing : BITMAP_SPACING_DEFAULT;
            references.push_back({layer->id, i, index, brush.bitmap_phase, spacing, brush.bitmap_draw_scale});
        }
    }

    const u32 count = (u32)tips.size();
    if ( !write_data(&BITMAP_TIPS_FOOTER_MAGIC, sizeof(u32), 1, file)
         || !write_data(&count, sizeof(count), 1, file) ) { return false; }
    for ( const BitmapTip* tip : tips ) {
        const u32 dimensions[] = {tip->width, tip->height};
        if ( !write_data(dimensions, sizeof(u32), 2, file)
             || !write_data(tip->pixels, 1, bitmap_tip_size(tip->width, tip->height), file) ) { return false; }
    }
    const u64 reference_count = references.size();
    if ( !write_data(&reference_count, sizeof(reference_count), 1, file) ) { return false; }
    for ( const BitmapTipReference& ref : references ) {
        if ( !write_data(&ref.layer, sizeof(ref.layer), 1, file)
             || !write_data(&ref.stroke, sizeof(ref.stroke), 1, file)
             || !write_data(&ref.tip, sizeof(ref.tip), 1, file)
             || !write_data(&ref.phase, sizeof(ref.phase), 1, file)
             || !write_data(&ref.spacing, sizeof(ref.spacing), 1, file)
             || !write_data(&ref.draw_scale, sizeof(ref.draw_scale), 1, file) ) { return false; }
    }
    return true;
}

static bool
read_bitmap_tips_footer(CanvasState* canvas, FILE* file, u32 version, i64 saved_view_scale)
{
    u32 count = 0;
    if ( !fread_checked(&count, sizeof(count), 1, file) || (!count && version < MLT_VERSION_ROUNDED_RECT) || count > BITMAP_TIP_MAX_COUNT ) {
        return false;
    }

    std::vector<BitmapTip*> tips;
    std::vector<u8> pixels;
    size_t remaining = BITMAP_TIP_MAX_BYTES;
    for ( u32 i = 0; i < count; ++i ) {
        u32 dimensions[2] = {};
        if ( !fread_checked(dimensions, sizeof(u32), 2, file) ) { return false; }
        const size_t size = bitmap_tip_size(dimensions[0], dimensions[1]);
        if ( !size || size > remaining ) { return false; }
        remaining -= size;
        pixels.resize(size);
        if ( !fread_checked(pixels.data(), 1, size, file) ) { return false; }
        BitmapTip* tip = canvas_bitmap_tip(canvas, dimensions[0], dimensions[1], pixels.data());
        if ( !tip ) { return false; }
        tips.push_back(tip);
    }

    u64 stroke_count = 0;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) { stroke_count += layer->strokes.count; }
    u64 references = 0;
    if ( !fread_checked(&references, sizeof(references), 1, file)
         || (count != 0 && !references) || references > stroke_count ) { return false; }
    Layer* layer = nullptr;
    for ( u64 i = 0; i < references; ++i ) {
        BitmapTipReference ref = {};
        ref.spacing = BITMAP_SPACING_DEFAULT;
        ref.draw_scale = min(max(saved_view_scale, (i64)1), (i64)INT32_MAX);
        if ( !fread_checked(&ref.layer, sizeof(ref.layer), 1, file)
             || !fread_checked(&ref.stroke, sizeof(ref.stroke), 1, file)
             || !fread_checked(&ref.tip, sizeof(ref.tip), 1, file)
             || !fread_checked(&ref.phase, sizeof(ref.phase), 1, file)
             || (version >= MLT_VERSION_BITMAP_CONTROLS && !fread_checked(&ref.spacing, sizeof(ref.spacing), 1, file))
             || (version >= MLT_VERSION_BITMAP_DRAW_SCALE && !fread_checked(&ref.draw_scale, sizeof(ref.draw_scale), 1, file))
             || ref.draw_scale <= 0 || ref.draw_scale > INT32_MAX
             || !bitmap_spacing_valid(ref.spacing) || ref.tip >= count || !(ref.phase >= 0.0 && ref.phase < 1.0) ) { return false; }
        if ( !layer || layer->id != ref.layer ) {
            layer = canvas->root_layer;
            while ( layer && layer->id != ref.layer ) { layer = layer->next; }
        }
        if ( !layer || ref.stroke < 0 || ref.stroke >= layer->strokes.count ) { return false; }
        Stroke* stroke = get(&layer->strokes, ref.stroke);
        if ( stroke->brush.bitmap || stroke->brush.shape != BrushShape_ROUND
             || (stroke->flags & (StrokeFlag_BLUR | StrokeFlag_FILL | StrokeFlag_OPACITY_SMOOTH)) ) { return false; }
        const double axis_length = hypot(stroke->brush.shape_axis_x, stroke->brush.shape_axis_y);
        if ( !(axis_length > 0.999 && axis_length < 1.001) ) { return false; }
        stroke->brush.bitmap = tips[ref.tip];
        stroke->brush.bitmap_phase = ref.phase;
        stroke->brush.bitmap_spacing = ref.spacing;
        stroke->brush.bitmap_draw_scale = ref.draw_scale;
    }
    return true;
}
