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
    if (!cached.scene || cached.scene->layers.front().id!=scene.layers.front().id) return false;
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
            if (source->strokes[i]->brush.mode==PaintMode::blur &&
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

bool prepare_blur(const Snapshot& scene,const Viewport& view,const std::vector<Rect>& bounds,
                  int w,int h,const std::atomic_bool* cancel) {
    auto& strokes=scene.scene->strokes;
    auto radius=[&](size_t i) {
        auto& s=*strokes[i];
        if (s.brush.mode!=PaintMode::blur || !s.masks.empty()) return 0;
        return composite::kernel(s.brush.radius,view,true);
    };
    // Include the transition into a neighboring tile or navigation strip.
    Rect visible{0,0,w,h}, domain{};
    int narrowest=512;
    for (size_t i=0;i<strokes.size();) {
        if (radius(i)<64) { ++i; continue; }
        size_t start=i;
        Rect box=bounds[i];
        int low=512,high=0;
        do {
            int r=radius(i);
            if (r<low) low=r;
            if (r>high) high=r;
            box.extend(bounds[i++]);
        } while (i<strokes.size() && radius(i)>=64);
        if (i-start<4 || box.intersect(visible.grow(512)).empty()) continue;
        // Retain the whole stroke footprint plus its source taps whenever
        // possible. Limit the offscreen extent at extreme magnification.
        Rect input=box.grow(high+48).intersect(visible.grow(2048));
        if (runs.empty()) domain=input;
        else domain.extend(input);
        runs.push_back({start,i,box});
        if (low<narrowest) narrowest=low;
    }
    if (runs.empty()) return false;
    run_ids.assign(strokes.size(),-1);
    for (size_t id=0;id<runs.size();++id)
        for (auto i=runs[id].first;i<runs[id].end;++i) run_ids[i]=int(id);

    // Keep at least four samples across the narrowest tap radius. The field buffer
    // and replay scratch are separate storage bindings, each below 128 MiB.
    spacing=4;
    int cols,rows;
    std::uint64_t bytes;
    for (;;) {
        if (spacing>narrowest/4 || view.units_per_pixel>INT32_MAX/spacing) return false;
        cols=(domain.r-domain.l)/spacing+5;
        rows=(domain.b-domain.t)/spacing+5;
        bytes=std::uint64_t(cols)*rows*32*runs.size();
        if (bytes<=96*1024*1024 && std::int64_t(cols)*rows<=750000) break;
        spacing+=2;
    }
    Viewport reduced=view;
    reduced.units_per_pixel*=spacing;
    // Align samples to the camera anchor across tiled output crops.
    reduced.anchor.x=std::int64_t(std::round((double(view.anchor.x)-domain.l)/spacing))+2;
    reduced.anchor.y=std::int64_t(std::round((double(view.anchor.y)-domain.t)/spacing))+2;
    field_grid={cols,rows,int(view.anchor.x-reduced.anchor.x*spacing),
                         int(view.anchor.y-reduced.anchor.y*spacing)};
    if (!reserve_fields(Word(bytes))) return false;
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
    bool ok=dispatch(tile,scene,reduced,0,clips,info,cancel);
    if (!ok) {
        if (cancel && cancel->load()) info.reason=TileFailure::cancelled;
        report(info,started,"native_replay");
    }
    building=false;
    if (ok) cached={scene.scene,view,w,h,field_grid,runs,spacing};
    return ok;
}
