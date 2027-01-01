#include "canvas/document.h"

static std::uint32_t framework_rgba(float r, float g, float b, float a)
{
    auto byte = [](float value) { return std::uint32_t(mlt::unit(value)*255+0.5f); };
    return byte(r)<<24 | byte(g)<<16 | byte(b)<<8 | byte(a);
}

static bool framework_stroke(mlt::Stroke& out, const Stroke& s)
{
    Stroke local{};
    if ((s.large_dab || (s.mask && s.mask->render_clip)) && &local_dab_geometry(s,local)==&local) {
        if (!framework_stroke(out,local)) return false;
        out.scaled_path=s.large_dab && !s.large_dab->replay.empty();
        return true;
    }
    if (s.num_points <= 0) return false;
    const auto& brush = s.brush;
    mlt::Brush b;
    b.radius = brush.radius;
    const auto c = brush.color;
    const float inv = c.a > 0 ? 1.f/c.a : 0;
    b.rgba = framework_rgba(c.r*inv,c.g*inv,c.b*inv,c.a);
    b.pressure_size = brush.pressure_size != 0;
    b.minimum_size = mlt::unit(brush.pressure_size_min);
    b.minimum_opacity = s.flags & StrokeFlag_PRESSURE_TO_OPACITY ? mlt::unit(brush.pressure_opacity_min) : 1;
    b.corner = mlt::unit(brush.corner_radius);
    b.preserve_opacity = (s.flags & StrokeFlag_PRESERVE_OPACITY) != 0;
    if (s.flags & StrokeFlag_DISTANCE_TO_OPACITY) b.hardness = mlt::unit(brush.hardness/k_max_hardness);
    if (s.bristles) {
        b.tip = mlt::Tip::bristle;
        b.aspect = brush.shape_aspect>0 ? brush.shape_aspect : 1;
        b.isolated = (s.flags & StrokeFlag_BRISTLE_ISOLATED) != 0 && !b.preserve_opacity;
        b.bristles = std::make_shared<const mlt::SpeckleMap>(*s.bristles);
    } else if (brush.shape == BrushShape_RECTANGLE) {
        b.tip = mlt::Tip::rectangle;
        b.aspect = brush.shape_aspect;
        if (s.flags & StrokeFlag_DISTANCE_TO_OPACITY)
            b.hardness = mlt::unit((brush.hardness-1.f)/(k_max_hardness-1.f));
    } else if (brush.shape != BrushShape_ROUND) return false;
    if (s.flags & StrokeFlag_ERASER) {
        b.mode = mlt::PaintMode::erase;
        b.rgba = framework_rgba(0,0,0,brush.alpha);
    } else if (s.flags & StrokeFlag_FILL) b.mode = mlt::PaintMode::fill;
    else if (s.flags & StrokeFlag_OPACITY_SMOOTH) {
        b.mode = mlt::PaintMode::smooth_opacity;
        b.rgba = framework_rgba(0,0,0,brush.alpha);
    }
    else if (s.flags & StrokeFlag_BLUR) {
        b.mode = s.flags & StrokeFlag_SPECTRAL_BLUR ? mlt::PaintMode::spectral_blur : mlt::PaintMode::blur;
        b.rgba = framework_rgba(0,0,0,brush.alpha);
    }
    std::vector<mlt::Mask> masks;
    for (auto* m = s.mask; m; m = m->parent) {
        mlt::Mask mask;
        mask.inverted = m->inverted != 0;
        for (int i=0; i<m->count; ++i) mask.points.push_back({m->points[i].x,m->points[i].y});
        masks.push_back(std::move(mask));
    }
    b.continuous = b.mode!=mlt::PaintMode::fill && (b.bristles || b.tip==mlt::Tip::round);
    if (b.continuous && (s.flags & StrokeFlag_DISTANCE_TO_OPACITY))
        b.hardness = mlt::unit((brush.hardness-1.f)/(k_max_hardness-1.f));
    out.brush = std::move(b);
    out.centered_mask=true;
    out.masks = std::move(masks);
    out.samples.reserve(s.num_points);
    const float angle = std::atan2(brush.shape_axis_y,brush.shape_axis_x);
    for (int i=0; i<s.num_points; ++i) {
        mlt::Sample point{{s.points[i].x,s.points[i].y},s.pressures[i],s.angles ? s.angles[i] : angle};
        out.samples.push_back(point);
    }
    return out.prepare();
}

// Copy a supported editor scene without a file conversion. Build into a
// temporary so an unsupported feature never leaves a partial drawing.
struct EditorScene {
    mlt::Document document;
    mlt::Viewport view;
    std::uint32_t background;
};

static bool editor_scene(const CanvasState* canvas, const CanvasView& view, EditorScene& out)
{
    mlt::Document doc;
    std::uint32_t id = 0, active = 0;
    for (Layer* l = canvas->root_layer; l; l=l->next, ++id) {
        if (l->groups) return false;
        mlt::Layer layer{id,l->name,l->alpha,(l->flags & LayerFlags_VISIBLE) != 0};
        for (auto* fx=l->effects; fx; fx=fx->next) if (fx->enabled) {
            if (layer.blur || fx->type != LayerEffectType_BLUR) return false;
            layer.blur = std::int64_t(fx->blur.original_scale)*fx->blur.kernel_size/2;
        }
        if (!doc.set_layer(layer)) return false;
        if (l == canvas->working_layer) active = id;
        StrokeIterator iterator{};
        for (auto* s = stroke_iter_init(&l->strokes,&iterator); s; s=stroke_iter_next(&iterator))
        {
            if (!l->shows(*s)) continue;
            mlt::Stroke converted;
            if (s->group_id || !framework_stroke(converted,*s)
                || !doc.begin(converted.brush,converted.samples.front(),std::move(converted.masks))) return false;
            for (size_t i=1; i<converted.samples.size(); ++i)
                if (!doc.append(converted.samples[i])) return false;
            if (!doc.commit()) return false;
        }
        doc.clear_history();
    }
    const auto bg = view.background_color;
    if (!doc.select_layer(active)) return false;
    out = {std::move(doc),canvas_viewport(view,view.scale),framework_rgba(bg.r,bg.g,bg.b,1)};
    return true;
}
