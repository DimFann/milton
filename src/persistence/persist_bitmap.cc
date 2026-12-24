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

// BTP1 remains mandatory for rounded rectangles and SPKL in v18+.
static bool write_empty_tip_footer(FILE* file)
{
    const u32 empty[] = {BITMAP_TIPS_FOOTER_MAGIC,0,0,0};
    return write_data(empty,sizeof(u32),4,file);
}

static bool skip_legacy_pixels(FILE* file, size_t size)
{
    u8 buffer[8192];
    while (size) {
        size_t n = min(size,sizeof(buffer));
        if (fread(buffer,1,n,file)!=n) return false;
        size -= n;
    }
    return true;
}

using RetiredStrokes = std::unordered_map<i32,std::vector<u8>>;

static bool read_retired_tips(CanvasState* canvas, FILE* file, u32 version, RetiredStrokes& retired)
{
    u32 count = 0;
    if ( !fread_checked(&count, sizeof(count), 1, file) || (!count && version < MLT_VERSION_ROUNDED_RECT) || count > 4096 ) {
        return false;
    }

    size_t remaining = 256*1024*1024;
    for ( u32 i = 0; i < count; ++i ) {
        u32 dimensions[2] = {};
        if ( !fread_checked(dimensions, sizeof(u32), 2, file) ) { return false; }
        if (!dimensions[0] || !dimensions[1] || dimensions[0]>2048 || dimensions[1]>2048) return false;
        size_t size = dimensions[0]*dimensions[1];
        if (size>remaining || !skip_legacy_pixels(file,size)) return false;
        remaining -= size;
    }

    u64 stroke_count = 0;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) { stroke_count += layer->strokes.count; }
    u64 references = 0;
    if ( !fread_checked(&references, sizeof(references), 1, file)
         || (count != 0 && !references) || references > stroke_count ) { return false; }
    Layer* layer = nullptr;
    for ( u64 i = 0; i < references; ++i ) {
        BitmapTipReference ref = {};
        ref.spacing = 1;
        ref.draw_scale = 1;
        if ( !fread_checked(&ref.layer, sizeof(ref.layer), 1, file)
             || !fread_checked(&ref.stroke, sizeof(ref.stroke), 1, file)
             || !fread_checked(&ref.tip, sizeof(ref.tip), 1, file)
             || !fread_checked(&ref.phase, sizeof(ref.phase), 1, file)
             || (version >= MLT_VERSION_BITMAP_CONTROLS && !fread_checked(&ref.spacing, sizeof(ref.spacing), 1, file))
             || (version >= MLT_VERSION_BITMAP_DRAW_SCALE && !fread_checked(&ref.draw_scale, sizeof(ref.draw_scale), 1, file))
             || ref.draw_scale <= 0 || ref.draw_scale > INT32_MAX
             || !(ref.spacing >= 1 && ref.spacing <= 200) || ref.tip >= count || !(ref.phase >= 0.0 && ref.phase < 1.0) ) { return false; }
        if ( !layer || layer->id != ref.layer ) {
            layer = canvas->root_layer;
            while ( layer && layer->id != ref.layer ) { layer = layer->next; }
        }
        if ( !layer || ref.stroke < 0 || ref.stroke >= layer->strokes.count ) { return false; }
        Stroke* stroke = get(&layer->strokes, ref.stroke);
        if ( stroke->brush.shape != BrushShape_ROUND
             || (stroke->flags & (StrokeFlag_BLUR | StrokeFlag_FILL | StrokeFlag_OPACITY_SMOOTH)) ) { return false; }
        const double axis_length = hypot(stroke->brush.shape_axis_x, stroke->brush.shape_axis_y);
        if ( !(axis_length > 0.999 && axis_length < 1.001) ) { return false; }
        auto& flags = retired[layer->id];
        if (flags.empty()) flags.resize(layer->strokes.count);
        if (flags[ref.stroke]) return false;
        flags[ref.stroke] = 1;
    }
    return true;
}

// Footer indices refer to the original lists. Compact only after every mask
// and speckle reference has been resolved. History can cover just the newest
// strokes after a merge, so match adds backwards within each layer.
static void drop_retired_strokes(CanvasState* canvas, const RetiredStrokes& retired)
{
    std::unordered_map<i32,size_t> cursor;
    for (auto& pair : retired) cursor[pair.first] = pair.second.size();
    auto& history = canvas->history;
    std::vector<u8> drop(history.count);
    for (i64 i=history.count; i>0; --i) {
        auto h = history[i-1];
        if (h.type!=HistoryElement_STROKE_ADD && h.type!=HistoryElement_STROKE_ADD_JOINED) continue;
        auto it = cursor.find(h.layer_id);
        if (it!=cursor.end() && it->second) drop[i-1] = retired.at(h.layer_id)[--it->second];
    }
    i64 kept = 0;
    bool joined = false;
    for (i64 i=0; i<history.count; ++i) {
        auto h = history[i];
        if (h.type!=HistoryElement_STROKE_ADD_JOINED) joined = false;
        if (drop[i]) continue;
        if (!joined && h.type==HistoryElement_STROKE_ADD_JOINED) h.type = HistoryElement_STROKE_ADD;
        joined = h.type==HistoryElement_STROKE_ADD || h.type==HistoryElement_STROKE_ADD_JOINED;
        history[kept++] = h;
    }
    history.count = kept;
    for (auto* l=canvas->root_layer; l; l=l->next) {
        auto it = retired.find(l->id);
        if (it==retired.end()) continue;
        reset(&l->strokes);
        for (size_t i=0; i<it->second.size(); ++i)
            if (!it->second[i]) push(&l->strokes,*get(&l->strokes,i));
    }
}
