#include "canvas/document.h"

static std::uint32_t framework_rgba(float r, float g, float b, float a)
{
    auto byte = [](float value) { return std::uint32_t(mlt::unit(value)*255+0.5f); };
    return byte(r)<<24 | byte(g)<<16 | byte(b)<<8 | byte(a);
}

static bool framework_stroke(mlt::Document& doc, const Stroke& s)
{
    if (s.brush.bitmap || s.num_points <= 0 || s.group_id) return false;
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
        b.bristles = std::make_shared<const mlt::SpeckleMap>(*s.bristles);
    } else if (brush.shape == BrushShape_RECTANGLE) {
        b.tip = mlt::Tip::rectangle;
        b.aspect = brush.shape_aspect;
    } else if (brush.shape != BrushShape_ROUND) return false;
    if (s.flags & StrokeFlag_ERASER) {
        b.mode = mlt::PaintMode::erase;
        b.rgba = framework_rgba(0,0,0,brush.alpha);
    } else if (s.flags & StrokeFlag_FILL) b.mode = mlt::PaintMode::fill;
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
    const float angle = std::atan2(brush.shape_axis_y,brush.shape_axis_x);
    for (int i=0; i<s.num_points; ++i) {
        mlt::Sample point{{s.points[i].x,s.points[i].y},s.pressures[i],s.angles ? s.angles[i] : angle};
        if (!(i ? doc.append(point) : doc.begin(b,point,std::move(masks)))) return false;
    }
    return doc.commit();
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
            if (!framework_stroke(doc,*s)) return false;
        doc.clear_history();
    }
    const auto bg = view.background_color;
    if (!doc.select_layer(active)) return false;
    out = {std::move(doc),canvas_viewport(view,view.scale),framework_rgba(bg.r,bg.g,bg.b,1)};
    return true;
}
