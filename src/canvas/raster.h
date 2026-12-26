#pragma once
#include "brushes/composite.h"
#include "tile_plan.h"
#include <atomic>

namespace mlt {

// RGBA8 rows are tightly packed, with straight alpha. A cancelled render
// leaves the previous frame untouched. Only the host thread publishes frames.
struct Frame {
    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
    Snapshot source{};
    Viewport view{};
    std::size_t rendered_tiles = 0;
    // Union of changed tiles in pixel coordinates, relative to the previous frame.
    struct Update { int left, top, right, bottom; } update{};

    // Optional RGBA16 storage keeps low-opacity layers precise until
    // compositing against the editor background.
    std::vector<std::uint16_t> precise;

    bool same_view(const Viewport& v, int w, int h) const
    {
        return width == w && height == h && view.center.x == v.center.x && view.center.y == v.center.y
            && view.anchor.x == v.anchor.x && view.anchor.y == v.anchor.y && view.rotation == v.rotation
            && view.mirrored == v.mirrored && view.units_per_pixel == v.units_per_pixel;
    }

    bool matches(const Snapshot& snap, const Viewport& v, int w, int h) const
    {
        return source.scene == snap.scene && source.revision == snap.revision && same_view(v,w,h);
    }
};

namespace raster {

// Stable immutable stroke references make common-prefix reuse independent
// of the reader thread and of the graphics backend.
inline bool changes(const Scene& a, const Scene& b, Bounds& dirty)
{
    if (a.layers.size()!=b.layers.size()) return false;
    for (std::size_t i=0; i<a.layers.size(); ++i) {
        auto& l=a.layers[i];
        auto& r=b.layers[i];
        if (l.id!=r.id || l.visible!=r.visible || l.opacity!=r.opacity || l.blur!=r.blur || l.depth!=r.depth || l.keep!=r.keep || l.under!=r.under || l.extra_blurs!=r.extra_blurs) return false;
    }
    dirty = {{INT64_MAX,INT64_MAX},{INT64_MIN,INT64_MIN}};
    auto first=tiles::unchanged(a.strokes.size(),b.strokes.size(),
        [&](std::size_t i){ return a.strokes[i]==b.strokes[i]; });
    // Unchanged upper strokes only need replay where their input changed.
    // Tile padding already includes downstream filter footprints.
    std::size_t tail=0;
    while (first+tail<a.strokes.size() && first+tail<b.strokes.size()
        && a.strokes[a.strokes.size()-1-tail]==b.strokes[b.strokes.size()-1-tail]) ++tail;
    for (auto* scene : {&a,&b}) for (std::size_t i=first; i<scene->strokes.size()-tail; ++i) {
        // Liquefy can move several overlapping marks far apart in paint
        // order. Unchanged marks between them do not expand the edit area.
        if (a.strokes.size()==b.strokes.size() && a.strokes[i]==b.strokes[i]) continue;
        dirty.extend(scene->strokes[i]->bounds.low);
        dirty.extend(scene->strokes[i]->bounds.high);
    }
    return true;
}

inline int padding(const Scene& scene, const Viewport& view)
{
    constexpr int limit=composite::filter_support;
    // An upper bound for layer effects is the longest path from any
    // child to the root. Siblings never sample one another's blur.
    int children[66]{};
    int border=1;
    for (const auto& layer:scene.layers) {
        if (layer.depth>64) return limit;
        int nested=children[layer.depth+1];
        children[layer.depth+1]=0;
        if (!layer.visible || !layer.opacity) continue;
        int effects=layer.blur ? composite::kernel(layer.blur,view) : 0;
        for (auto radius:layer.extra_blurs) {
            effects+=composite::kernel(radius,view);
            if (effects>=limit) return limit;
        }
        int sum=0,largest=0;
        for (size_t i=layer.first;i<layer.end(scene.strokes.size());++i) {
            const auto& s=scene.strokes[i];
            if (s->layer==layer.id &&
                (s->brush.mode==PaintMode::blur || s->brush.mode==PaintMode::spectral_blur
                 || s->brush.mode==PaintMode::smooth_opacity)) {
                int radius=composite::kernel(s->brush.radius,view,true);
                if (radius>largest) largest=radius;
                if (sum<limit) sum+=radius;
            }
        }
        // Keep long local brush histories from forcing the widest workspace
        // on every tile. Always retain at least one full brush kernel.
        int allowance=largest>320 ? largest : 320;
        int reach=nested+effects+(sum<allowance ? sum : allowance);
        if (reach>=limit) return limit;
        auto& output = children[layer.depth + (layer.keep ? 1 : 0)];
        if (reach>output) output=reach;
        if (reach+1>border) border=reach+1;
    }
    return border;
}

inline bool tile(Frame& frame, int left, int top, int width, int height, int pad,
                 const std::atomic_bool* cancel, const Bounds* dirty)
{
    Viewport view = frame.view;
    if (!translate(view.anchor.x, double(pad-left), view.anchor.x)
        || !translate(view.anchor.y, double(pad-top), view.anchor.y)) return false;
    const int w = width+2*pad, h = height+2*pad;
    Bounds region{};
    for (Point corner : {Point{-2,-2}, Point{w+2,-2}, Point{-2,h+2}, Point{w+2,h+2}}) {
        Point p;
        if (!view.to_canvas(corner,p)) return false;
        if (corner.x == -2 && corner.y == -2) region = {p,p};
        else region.extend(p);
    }
    if (dirty && !region.overlaps(*dirty)) return true;
    auto& bounds = frame.update;
    if (!frame.rendered_tiles) bounds = {left,top,left+width,top+height};
    else {
        if (left < bounds.left) bounds.left = left;
        if (top < bounds.top) bounds.top = top;
        if (left+width > bounds.right) bounds.right = left+width;
        if (top+height > bounds.bottom) bounds.bottom = top+height;
    }
    ++frame.rendered_tiles;
    std::vector<Pixel> dst(w*h);
    std::vector<std::vector<Pixel>> levels;
    std::vector<float> mask;
    const Scene& scene = *frame.source.scene;
    for (const Layer& layer : scene.layers) {
        if (layer.depth > 64) return false;
        if (levels.size() <= layer.depth) levels.resize(layer.depth+1);
        auto& buffer = levels[layer.depth];
        if (!layer.visible || !layer.opacity) { buffer.clear(); continue; }
        bool used = !buffer.empty();
        if (!used) buffer.resize(dst.size());
        for (size_t j=layer.first;j<layer.end(scene.strokes.size());++j) {
            const auto& stroke=scene.strokes[j];
            if (cancel && cancel->load()) return false;
            if (layer.id != stroke->layer || !region.overlaps(stroke->bounds)) continue;
            if (!composite::paint(*stroke,view,w,h,buffer,mask,cancel)) return false;
            used = true;
        }
        if (!used) { buffer.clear(); continue; }
        auto soften = [&](std::int64_t radius) {
            auto taps = composite::weights(radius,view,false);
            return composite::blur(buffer,w,h,int(taps.size())-1,false,nullptr,1,false,
                            taps.front()==taps.back() ? nullptr : taps.data(),cancel);
        };
        if (layer.blur && !soften(layer.blur)) return false;
        for (auto radius : layer.extra_blurs) if (!soften(radius)) return false;
        if (layer.keep) {
            for (auto& pixel : buffer) pixel.alpha *= layer.opacity;
            continue;
        }
        auto& parent = layer.depth ? levels[layer.depth-1] : dst;
        if (parent.empty()) parent.resize(dst.size());
        for (int i=0; i<w*h; ++i) {
            if (layer.under) {
                buffer[i].alpha *= layer.opacity;
                buffer[i].over(parent[i],1);
                parent[i] = buffer[i];
            } else parent[i].over(buffer[i], layer.opacity);
        }
        buffer.clear();
    }
    for (int y=0; y<height; ++y) for (int x=0; x<width; ++x) {
        const auto& pixel = dst[(pad+y)*w+pad+x];
        auto* out = &frame.pixels[4*(std::size_t(y+top)*frame.width+left+x)];
        for (int i=0; i<3; ++i) out[i] = std::uint8_t(unit(pixel.rgb[i])*255+0.5f);
        out[3] = std::uint8_t(unit(pixel.alpha)*255+0.5f);
        if (!frame.precise.empty()) {
            auto* wide = frame.precise.data()+4*(std::size_t(y+top)*frame.width+left+x);
            for (int i=0;i<3;++i) wide[i]=std::uint16_t(unit(pixel.rgb[i])*65535+0.5f);
            wide[3]=std::uint16_t(unit(pixel.alpha)*65535+0.5f);
        }
    }
    return true;
}

} // namespace raster

inline bool render(const Snapshot& snapshot, const Viewport& view, int w, int h, Frame& output,
                   const std::atomic_bool* cancel = nullptr, int tile_size = 128, bool high_precision = false)
{
    if (!snapshot.scene || w <= 0 || h <= 0 || std::uint64_t(w)*h > (1ull<<26)
        || tile_size <= 0 || tile_size > 1024 || view.units_per_pixel <= 0
        || (cancel && cancel->load())) return false;
    const bool compatible = high_precision == !output.precise.empty();
    if (compatible && output.matches(snapshot,view,w,h)) return true;
    const int border = raster::padding(*snapshot.scene,view);
    Frame frame{w,h,{},snapshot,view};
    Bounds dirty{};
    const bool reuse = compatible && output.source.scene && output.same_view(view,w,h)
        && output.pixels.size()==std::size_t(w)*h*4
        && raster::changes(*output.source.scene,*snapshot.scene,dirty);
    if (high_precision) {
        if (reuse) frame.precise = output.precise;
        else frame.precise.resize(std::size_t(w)*h*4);
    }
    if (reuse) frame.pixels = output.pixels;
    else frame.pixels.resize(std::size_t(w)*h*4);
    for (int y=0; y<h; y+=tile_size) for (int x=0; x<w; x+=tile_size) {
        if (cancel && cancel->load()) return false;
        if (!raster::tile(frame,x,y,w-x < tile_size ? w-x : tile_size,
                          h-y < tile_size ? h-y : tile_size,border,cancel,reuse ? &dirty : nullptr)) return false;
    }
    if (cancel && cancel->load()) return false;
    output = std::move(frame);
    return true;
}

} // namespace mlt
