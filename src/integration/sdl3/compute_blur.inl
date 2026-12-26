// Private ComputeCanvas implementation. A long sequence of wide blurs
// can propagate further than any single tile's scratch halo. Evaluate it
// once on a common grid, then reconstruct only the filtered contribution
// over the original, native-resolution pixels in each destination tile.
struct FieldCache {
    std::shared_ptr<const Scene> scene;
    Viewport view{};
    int w=0,h=0;
    FieldGrid grid{};
    std::vector<BlurRun> runs;
    int spacing=1;
} cached;

// The input graph is immutable. Edits following the last captured blur
// cannot change its field. Retain the same grid for adjacent pan strips.
bool reuse_blur(const Scene& scene,const Viewport& view,int w,int h) {
    if (!cached.scene || cached.scene->layers.size()!=scene.layers.size()) return false;
    for (size_t i=0;i<scene.layers.size();++i) {
        auto& a=cached.scene->layers[i];
        auto& b=scene.layers[i];
        if (a.id!=b.id || a.first!=b.first || a.limit!=b.limit ||
            a.visible!=b.visible || a.opacity!=b.opacity || a.blur!=b.blur ||
            a.extra_blurs!=b.extra_blurs) return false;
    }
    int x,y;
    if (!offset(cached.view,view,x,y) || x < -256 || y < -256 ||
        x+w>cached.w+256 || y+h>cached.h+256) return false;
    auto end=cached.runs.back().end;
    if (scene.strokes.size()<end) return false;
    for (size_t i=0;i<end;++i)
        if (scene.strokes[i].get()!=cached.scene->strokes[i].get()) return false;
    // A following stroke may extend a run, so rebuild on changes to the
    // remaining blur operations, even when the common prefix is unchanged.
    for (auto* source:{cached.scene.get(),&scene})
        for (size_t i=end;i<source->strokes.size();++i)
            if ((source->strokes[i]->brush.mode==PaintMode::blur ||
                 source->strokes[i]->brush.mode==PaintMode::spectral_blur) &&
                (i>=scene.strokes.size() || i>=cached.scene->strokes.size() ||
                 scene.strokes[i].get()!=cached.scene->strokes[i].get())) return false;
    runs=cached.runs;
    run_ids.assign(scene.strokes.size(),-1);
    for (size_t id=0;id<runs.size();++id) {
        auto& r=runs[id];
        r.bounds.l-=x; r.bounds.r-=x;
        r.bounds.t-=y; r.bounds.b-=y;
        for (auto i=r.first;i<r.end;++i) run_ids[i]=int(id);
    }
    spacing=cached.spacing;
    field_grid=cached.grid;
    field_grid.x-=x;
    field_grid.y-=y;
    return true;
}

bool reserve_fields(Word bytes) {
    if (bytes<=field_bytes) return true;
    SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,bytes};
    auto* next=SDL_CreateGPUBuffer(device,&info);
    if (!next) return false;
    if (fields) SDL_ReleaseGPUBuffer(device,fields);
    fields=next;
    field_bytes=bytes;
    return true;
}

bool plan_fields(const Snapshot& scene,const Viewport& view,const std::vector<Rect>& bounds,
                 int w,int h,int minimum,Rect& domain,int& cols,int& rows,Word& bytes) {
    runs.clear();
    auto& strokes=scene.scene->strokes;
    auto radius=[&](size_t i) {
        auto& s=*strokes[i];
        if (s.brush.mode!=PaintMode::blur && s.brush.mode!=PaintMode::spectral_blur) return 0;
        return composite::kernel(s.brush.radius,view,true);
    };
    // Include the transition into a neighboring tile or navigation strip.
    Rect visible{0,0,w,h};
    int narrowest=512;
    for (size_t i=0;i<strokes.size();) {
        int first_radius=radius(i);
        if (first_radius<minimum) { ++i; continue; }
        // Keep narrower chains separate so their finer grid requirement
        // cannot disqualify an adjacent run of broad kernels.
        bool wide=first_radius>=64;
        size_t start=i;
        Rect box=bounds[i], overlap=box;
        const auto* layer=scene.scene->find(strokes[i]->layer);
        if (!layer || !layer->visible || !layer->opacity || i<layer->first || i>=layer->end(strokes.size())) {
            ++i;
            continue;
        }
        int low=512,high=0,reach=0;
        double squares=0;
        do {
            int r=radius(i);
            if (reach<2048) reach+=r;
            squares+=double(r)*r;
            if (r<low) low=r;
            if (r>high) high=r;
            overlap=overlap.intersect(bounds[i]);
            box.extend(bounds[i++]);
        } while (i<layer->end(strokes.size()) && strokes[i]->layer==layer->id
                 && radius(i)>=minimum && (radius(i)>=64)==wide);
        // A kernel spans three sigma. Switch to a shared field when
        // four combined sigmas would exceed the local narrow halo.
        // A long sequence spread over separate areas is inexpensive
        // locally. Only promote narrow kernels with a common footprint.
        bool share=wide ? i-start>=4 || reach>512 || high>brush_halo : !overlap.empty() && squares>240.*240.;
        if (!share || box.intersect(visible.grow(928)).empty()) continue;
        // Retain the whole stroke footprint plus its source taps whenever
        // possible. Limit the offscreen extent at extreme magnification.
        Rect input=box.grow(high+48).intersect(visible.grow(2048));
        // Narrow brushes need a finer grid. Keep them local if their
        // footprint would force lower quality or displace a broad field.
        Rect combined=runs.empty() ? input : domain;
        combined.extend(input);
        if (!wide && std::int64_t(combined.r-combined.l+5)*(combined.b-combined.t+5)>750000)
            continue;
        domain=combined;
        // A grid interpolates color and replacement weight. Break at
        // mask changes so each replacement can still be clipped exactly
        // at native resolution, even along a one-pixel selection edge.
        auto key=[&](size_t k) {
            return MaskKey{&strokes[k]->masks,strokes[k]->centered_mask};
        };
        while (start<i) {
            size_t end=start+1;
            Rect part=bounds[start];
            while (end<i && key(start)==key(end)) part.extend(bounds[end++]);
            runs.push_back({start,end,part});
            start=end;
        }
        if (low<narrowest) narrowest=low;
    }
    if (runs.empty()) return false;
    // Keep at least four samples across the narrowest tap radius. The field buffer
    // and replay scratch are separate storage bindings, each below 128 MiB.
    spacing=narrowest<64 ? 1 : 4;
    for (;;) {
        if (spacing>narrowest/4 || view.units_per_pixel>INT32_MAX/spacing) return false;
        cols=(domain.r-domain.l)/spacing+5;
        rows=(domain.b-domain.t)/spacing+5;
        auto samples=std::uint64_t(cols)*rows;
        if (samples<=750000 && runs.size()<=96*1024*1024/(32*samples)) {
            bytes=Word(samples*32*runs.size());
            return true;
        }
        spacing=spacing==1 ? 2 : spacing+2;
    }
}

bool prepare_blur(const Snapshot& scene,const Viewport& view,const std::vector<Rect>& bounds,
                  int w,int h,const std::atomic_bool* cancel) {
    // Partition by kernel support under pressure. Replay finer strokes locally,
    // retaining them in the input history for every subsequent field. Even an
    // isolated kernel wider than the local halo can force tiny native tiles.
    Rect domain{};
    int cols=0,rows=0;
    Word bytes=0;
    for (int minimum:{16,128,256,brush_halo+1}) {
        if (plan_fields(scene,view,bounds,w,h,minimum,domain,cols,rows,bytes)) break;
        if (runs.empty() || (cancel && cancel->load())) return false;
    }
    // Keep a lone filter on the native convolution path.
    if (runs.size()==1 && runs.front().end==runs.front().first+1) return false;
    if (!bytes || !reserve_fields(bytes)) return false;
    auto& strokes=scene.scene->strokes;
    run_ids.assign(strokes.size(),-1);
    for (size_t id=0;id<runs.size();++id)
        for (auto i=runs[id].first;i<runs[id].end;++i) run_ids[i]=int(id);

    Viewport reduced=view;
    reduced.units_per_pixel*=spacing;
    // Align samples to the camera anchor across tiled output crops.
    reduced.anchor.x=std::int64_t(std::round((double(view.anchor.x)-domain.l)/spacing))+2;
    reduced.anchor.y=std::int64_t(std::round((double(view.anchor.y)-domain.t)/spacing))+2;
    field_grid={cols,rows,int(view.anchor.x-reduced.anchor.x*spacing),
                         int(view.anchor.y-reduced.anchor.y*spacing)};
    std::vector<Rect> clips(strokes.size());
    Rect full{0,0,cols,rows};
    for (size_t i=0;i<runs.back().end;++i)
        clips[i]=full.intersect(Rect::project(strokes[i]->bounds,reduced,full));
    // Slot zero holds accumulated premultiplied color, slot one the
    // working layer, and slot two the replaced fraction of the input.
    Tile tile{cols,rows,0,0,0,3};
    TileReport info{TileFailure::geometry,reduced,{},scene.revision,0,0,cols,rows};
    auto started=SDL_GetTicksNS();
    building=true;
    // Each root starts with transparent paint. Preserve its native
    // opacity and layer effects for final composition, never bake a lower
    // layer into the next layer's field.
    bool ok=true;
    for (field_layer=0;field_layer<scene.scene->layers.size();++field_layer) {
        auto& layer=scene.scene->layers[field_layer];
        field_end=0;
        for (auto& run:runs)
            if (strokes[run.first]->layer==layer.id) field_end=run.end;
        if (field_end && !dispatch(tile,scene,reduced,0,clips,info,cancel)) {
            ok=false;
            break;
        }
    }
    if (!ok) {
        if (cancel && cancel->load()) info.reason=TileFailure::cancelled;
        report(info,started,"native_replay");
    }
    building=false;
    if (ok) cached={scene.scene,view,w,h,field_grid,runs,spacing};
    return ok;
}
