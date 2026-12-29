// Exercise the real editor command, history, export and MLT reader with
// the same camera sequence on both graphics backends.
static bool test_mask_fill(SDL_Window* window)
{
    constexpr int size=128;
    auto editor=std::make_unique<Milton>();
    auto* m=editor.get();
    milton_init(m,size,size,1,nullptr,MiltonInit_FOR_TEST);
    PlatformState platform{};
    platform.window=window;
    platform.width=platform.height=size;
    m->platform=&platform;
    milton_reset_canvas_and_set_default(m);
    if (!gpu_init(m->renderer,m->view,&m->gui->picker)) return false;
    bool passed=true;
    auto check=[&](bool ok,const char* label) {
        if (!ok) { fprintf(stderr,"Full-mask fill failed at %s\n",label); passed=false; }
    };
    PATH_CHAR path[64];
    PATH_SNPRINTF(path,64,TO_PATH_STR("TEST_mask_%d.mlt"),int(m->renderer->portable_canvas));
    std::vector<u8> reference(size*size*4),pixels(reference.size());
    for (bool close : {false,true}) {
        milton_reset_canvas_and_set_default(m);
        m->flags|=MiltonStateFlags_AUTOSAVE_BLOCKED;
        m->mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING]=false;
        m->persist->mlt_file_path=path;
        auto& view=*m->view;
        view.scale=4096;
        view.zoom_center={0,0};
        view.pan_center={0,0};
        CanvasView whole=view;
        auto box=[&](int left,int right) {
            v2l p[]={{4096LL*left,4096LL*left},{4096LL*right,4096LL*left},
                     {4096LL*right,4096LL*right},{4096LL*left,4096LL*right}};
            auto mask=stroke_mask_create(p,4);
            push(&m->canvas->masks,mask);
            return mask;
        };
        auto hole=box(88,104);
        hole->inverted=true;
        auto outer=box(8,120);
        outer->parent=hole;
        outer->depth=2;
        m->selection->region=outer;
        if (close) {
            view.scale/=16;
            view.pan_center={32*4096,32*4096};
        }
        m->settings->fill_opacity=0.5f;
        m->settings->fill_preserve_opacity=false;
        m->gui->picker.data.hsv={0,1,1};
        sel_fill(m);
        m->settings->fill_preserve_opacity=true;
        m->gui->picker.data.hsv={120,1,1};
        sel_fill(m);
        auto capture=[&](const CanvasView& camera) {
            return gpu_read_export_view(m,pixels.data(),camera,0);
        };
        auto alpha=[&](int x) { return pixels[(x*size+x)*4+3]; };
        check(capture(whole) && abs(int(alpha(32))-128)<=1 && !alpha(96) && !alpha(4)
              && abs(int(alpha(114))-128)<=1,"offscreen export and preserved opacity");
        if (!close) { reference=pixels; continue; }
        check(pixels==reference,"fill at 16x");
        view.pan_center={92*4096,92*4096};
        check(capture(view) && !alpha(64),"pan to hole");
        view=whole;
        check(capture(view) && pixels==reference,"zoom out");
        auto history=[&](int flags) {
            MiltonInput input{};
            input.mode_to_set=MiltonMode::MODE_COUNT;
            input.flags=flags|MiltonInputFlags_IMGUI_GRABBED_INPUT;
            milton_update_and_render(m,&input);
        };
        history(MiltonInputFlags_UNDO);
        check(capture(whole) && pixels!=reference && alpha(32)>120,"undo second fill");
        history(MiltonInputFlags_REDO);
        check(capture(whole) && pixels==reference,"redo");
        // A chain at the exact reader limit must round-trip. Reject
        // one more intersection without altering the original stroke.
        Stroke* stroke=get(&m->canvas->working_layer->strokes,0);
        while (stroke->mask->depth<STROKE_MASK_MAX_DEPTH) {
            stroke->mask=stroke_mask_chain(outer,false,stroke->mask);
            push(&m->canvas->masks,stroke->mask);
        }
        check(!stroke_mask_chain(outer,false,stroke->mask),"depth guard");
        StrokeMask extra=*outer;
        extra.parent=stroke->mask;
        DArray<StrokeMask*> saved{};
        check(!stroke_masks_add_unique(&saved,&extra) && !saved.count,"reject oversized save");
        release(&saved);
        m->flags&=~MiltonStateFlags_AUTOSAVE_BLOCKED;
        milton_save(m);
        check(!(m->flags&MiltonStateFlags_LAST_SAVE_FAILED),"save");
        milton_reset_canvas_and_set_default(m);
        m->persist->mlt_file_path=path;
        milton_load(m,false);
        auto& strokes=m->canvas->working_layer->strokes;
        check(strokes.count==2 && get(&strokes,0)->mask &&
              get(&strokes,0)->mask->depth==STROKE_MASK_MAX_DEPTH &&
              capture(whole) && pixels==reference,"reopen");
        persist_remove_file(path);
    }
    // Both backends must replay a coarse eraser after paint authored
    // in a much finer frame. Undo in the fine frame and redo in the coarse one.
    milton_reset_canvas_and_set_default(m);
    m->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    m->canvas->infinite_requested = true;
    auto& view=*m->view;
    view.scale=1024;
    view.zoom_center={64,64};
    view.pan_center={};
    auto mark=[&](bool erase) {
        Stroke s{};
        s.num_points=1;
        s.id=m->canvas->stroke_id_count++;
        s.layer_id=m->canvas->working_layer->id;
        s.points=arena_alloc_array(&m->canvas->arena,1,v2l);
        s.points[0]={};
        s.pressures=arena_alloc_array(&m->canvas->arena,1,f32);
        s.pressures[0]=1;
        s.brush=default_brush();
        s.brush.color={1,0,0,1};
        s.brush.radius=16*view.scale;
        s.flags=erase ? StrokeFlag_ERASER : 0;
        s.bounding_rect=bounding_box_for_stroke(&s);
        layer::layer_push_stroke(m->canvas->working_layer,s);
        push(&m->canvas->history,HistoryElement{HistoryElement_STROKE_ADD,s.layer_id});
    };
    auto history=[&](int flag) {
        MiltonInput input{};
        input.mode_to_set=MiltonMode::MODE_COUNT;
        input.flags=flag|MiltonInputFlags_IMGUI_GRABBED_INPUT;
        milton_update_and_render(m,&input);
    };
    auto snapshot=[&]() {
        return gpu_read_export_view(m,pixels.data(),view,0);
    };
    auto opacity=[&]() { return pixels[4*(64*128+64)+3]; };
    check(milton_bookmark_add(m) && canvas_normalize_zoom(m,0.25)
        && milton_bookmark_add(m),"cross-frame bookmarks");
    mark(false);
    check(snapshot() && opacity()>250,"fine painted export");
    reference=pixels;
    check(milton_bookmark_go(m,0),"overview");
    mark(true);
    check(milton_bookmark_go(m,1) && snapshot() && opacity()==0,"coarse erase over fine paint");
    history(MiltonInputFlags_UNDO);
    check(snapshot() && pixels==reference,"undo restores identical fine export");
    check(milton_bookmark_go(m,0),"return to coarse frame");
    history(MiltonInputFlags_REDO);
    check(milton_bookmark_go(m,1) && snapshot() && !opacity(),"redo across frame change");
    history(MiltonInputFlags_UNDO);
    check(milton_bookmark_go(m,0),"overview for partial eraser");
    mark(true);
    auto* partial = get(&m->canvas->working_layer->strokes,1);
    partial->brush.alpha=0.5f;
    v2l right[]={{0,-8192},{8192,-8192},{8192,8192},{0,8192}};
    partial->mask=stroke_mask_create(right,4);
    push(&m->canvas->masks,partial->mask);
    auto alpha_at=[&](int x) { return int(pixels[4*(64*128+x)+3]); };
    check(milton_bookmark_go(m,1) && snapshot() && alpha_at(56)>250 && abs(alpha_at(72)-128)<=1,
          "coarse translucent eraser clipped to right half");
    history(MiltonInputFlags_UNDO);
    check(snapshot() && pixels==reference,"undo partial erase restores both halves");
    if (SDL_getenv("MILTON_TEST_LONG_FLIGHT")) {
        // One minute of offscreen MJPEG at 24 fps. Repeatedly cross a
        // boundary and verify camera restoration without a modal dialog.
        auto& job=*m->flight_video;
        job.saved_frame=canvas_frame(m->canvas);
        job.saved_view=view;
        job.fps_index=0;
        job.total_frames=60*flight_video_fps(&job);
        job.width=job.height=size;
        job.pixels=pixels.data();
        PATH_CHAR movie[]=TO_PATH_STR("TEST_frame_crossing.avi");
        job.file=platform_fopen(movie,TO_PATH_STR("wb"));
        bool ok=job.file && flight_video_write_avi_header(m);
        m->flight_path->duration=60;
        for (int i=0;i<=12;++i)
            push(&m->canvas->flight_path,FlightPathKeyframe{5.*i,{},1024,0,0,0,0,
                                                          i%2 ? 0u : job.saved_frame});
        gpu_begin_video_frames(m->renderer);
        for (int i=0;ok && i<job.total_frames;++i) {
            milton_flight_path_seek(m,i/24.);
            ok=snapshot() && flight_video_write_avi_frame(m);
            if (i%240==0) ok=ok && pixels==reference;
        }
        gpu_end_video_frames(m->renderer);
        ok=flight_video_close_avi(m,ok) && ok && job.indices.count==job.total_frames;
        job.pixels=nullptr;
        release(&job.indices);
        flight_video_restore_camera(m);
        check(ok && snapshot() && pixels==reference,"one minute cross-frame MJPEG");
        fprintf(stdout,"Cross-frame MJPEG %d frames, success %d\n",job.total_frames,int(ok));
        persist_remove_file(movie);
        reset(&m->canvas->flight_path);
    }
    // Group blur belongs to the grid where the effect was created.
    // Compare a mixed-scale merge and its replay after a round trip.
    milton_new_layer(m);
    mark(false);
    auto* blur=arena_alloc_elem(&m->canvas->arena,LayerEffect);
    *blur={};
    blur->type=LayerEffectType_BLUR;
    blur->enabled=true;
    blur->blur.original_scale=i32(view.scale);
    blur->blur.kernel_size=3;
    m->canvas->working_layer->effects=blur;
    check(snapshot(),"filtered layer before merge");
    reference=pixels;
    check(layer_merge_down(m) && snapshot() && pixels==reference,"filtered merge preserves ink");
    check(milton_bookmark_go(m,0) && milton_bookmark_go(m,1) && snapshot() && pixels==reference,
          "merged group blur survives camera change");
    milton_reset_canvas_and_set_default(m);
    m->flags|=MiltonStateFlags_AUTOSAVE_BLOCKED;
    m->canvas->infinite_requested=true;
    view.scale=1024;
    view.pan_center={};
    view.zoom_center={64,64};
    mark(false);
    auto* soft=get(&m->canvas->working_layer->strokes,0);
    soft->points[0].x=8192;
    soft->flags=StrokeFlag_DISTANCE_TO_OPACITY;
    soft->brush.hardness=1;
    soft->bounding_rect=bounding_box_for_stroke(soft);
    list_refresh_bounds(m->canvas->working_layer);
    check(canvas_normalize_zoom(m,0.25),"soft frame entry");
    auto* world=m->canvas->infinite;
    if (world) {
        view.scale=1024;
        check(canvas_enter_frame(m,world->intern({{},-1000})) && snapshot() &&
              abs(alpha_at(64)-91)<=1,"extreme soft center opacity");
    }
    if (world) {
        check(canvas_enter_frame(m,0),"return to author pressure path");
        soft->num_points=2;
        soft->points=arena_alloc_array(&m->canvas->arena,2,v2l);
        soft->points[0]={-32768,8192};
        soft->points[1]={32768,8192};
        soft->pressures=arena_alloc_array(&m->canvas->arena,2,f32);
        soft->pressures[0]=.5f;
        soft->pressures[1]=1;
        soft->flags|=StrokeFlag_PRESSURE_TO_OPACITY;
        soft->brush.pressure_size=0;
        list_refresh_bounds(m->canvas->working_layer);
        for (bool bristles:{false,true}) {
            if (bristles) {
                auto* tips=arena_alloc_elem(&m->canvas->arena,SpeckleMap);
                *tips={2,{{0,-500,500},{0,-500,500}}};
                soft->bristles=tips;
                soft->flags=StrokeFlag_PRESSURE_TO_OPACITY;
            }
            int center=0;
            for (int level:{-5,-6,-1000,-5}) {
                check(canvas_enter_frame(m,world->intern({{},level})) && snapshot(),"large brush replay");
                int alpha=alpha_at(64);
                check(abs(alpha-(bristles ? 239 : 79))<=1,"pressure and overlapping tip opacity");
                if (!center) center=alpha;
                check(alpha>0 && alpha<255 && abs(alpha-center)<=1 && abs(alpha_at(20)-center)<=1 &&
                      abs(alpha_at(108)-center)<=1,"stable extreme pressure path");
            }
            check(canvas_enter_frame(m,0),"pressure path return");
        }
        // Reconstruct one view from two independently panned exports.
        // Use varying tilt and a long segment across the frame origin.
        auto* tilted=arena_alloc_elem(&m->canvas->arena,SpeckleMap);
        *tilted={2,{{0,0,900,800,30},{0,0,900,800,-30}}};
        soft->bristles=tilted;
        soft->angles=arena_alloc_array(&m->canvas->arena,2,f32);
        soft->angles[0]=-.3f;
        soft->angles[1]=.3f;
        soft->points[0].x=-1048576;
        soft->points[1].x=1048576;
        list_refresh_bounds(m->canvas->working_layer);
        for (int level:{-4,-5,-6,-1000}) {
            check(canvas_enter_frame(m,world->intern({{},level})),"tilted path frame");
            for (i64 scale:{1024,65536,4194303}) {
                view.scale=scale;
                view.pan_center={};
                check(snapshot() && alpha_at(64)>0,"tilted bristle coverage");
                reference=pixels;
                int worst=0;
                for (int shift:{-32,32}) {
                    view.pan_center.x=shift*scale;
                    check(snapshot(),"adjacent bristle export");
                    for (int y=0;y<128;++y) for (int x=32;x<96;++x) {
                        auto k=4*(128*y+x)+3;
                        worst=max(worst,abs(int(pixels[k])-reference[k+4*shift]));
                    }
                }
                view.pan_center={};
                check(worst<=1,"tilted path seam across adjacent views");
            }
        }
    }
    // A wheel step crosses the precision boundary. The first presentation
    // should reuse the previous GPU image, then settle on new scene geometry.
    milton_reset_canvas_and_set_default(m);
    m->flags |= MiltonStateFlags_AUTOSAVE_BLOCKED | MiltonStateFlags_RUNNING;
    m->canvas->infinite_requested=true;
    view.scale=1111;
    view.pan_center={};
    view.zoom_center={64,64};
    mark(false);
    check(snapshot(),"pre-boundary export");
    reference=pixels;
    auto* renderer=m->renderer;
    bool worker=!renderer->portable_canvas && gpu_start_canvas_worker(renderer,window);
    auto tick=[&](int wheel) {
        MiltonInput in{};
        in.mode_to_set=MiltonMode::MODE_COUNT;
        in.flags=MiltonInputFlags_IMGUI_GRABBED_INPUT;
        in.scale=wheel;
        milton_update_and_render(m,&in);
    };
    auto settle=[&]() {
        auto start=SDL_GetTicks();
        do {
            SDL_Delay(2);
            tick(0);
            if (SDL_GetTicks()-start>5000) return false;
            // A worker can publish between tick() and the activity check.
            // Consume that result before relying on the capture texture.
        } while (gpu_canvas_rendering(renderer) || gpu_tile_cache_pending(renderer) ||
                 m->render_settings.navigation_preview || (worker && !renderer->tiles->capture_ready));
        return true;
    };
    tick(0);
    check(settle(),"warm camera");
    if (worker) {
        // Seed a settled texture to test demotion to preview-only when
        // the next grid invalidates its exact scene key.
        gpu_capture_navigation(renderer);
        auto& cache=*renderer->tiles;
        if (cache.navigation_valid) {
            canvas_raster_retain(renderer,&cache.navigation_texture,cache.navigation_view,false,
                                 renderer->canvas_worker->scene_revision);
            cache.navigation_valid=false;
        }
    }
    tick(1);
    check(milton_frame_level(m->canvas)==-1,"wheel enters finer grid");
    if (worker) {
        check(renderer->tiles && renderer->tiles->navigation_valid &&
              renderer->tiles->navigation_view.scale==1111*4096 &&
              !renderer->canvas_worker->requested,"reuse GL camera without preview job");
        auto* gl_worker=renderer->canvas_worker;
        check(gl_worker->history.count && gl_worker->history[0].preview &&
              gl_worker->history_bytes<=renderer->navigation_cache_budget,
              "retain only budgeted GL projections");
    } else if (renderer->portable_canvas) {
        check(!vulkan_presenter.projections.empty() && vulkan_presenter.projections.back().covers_screen &&
              !renderer->portable->replay,"reuse Vulkan camera without preview job");
    }
    check(settle() && snapshot() && opacity()>250 && alpha_at(82)>250,"settled magnified ink");
    tick(-1);
    check(settle() && milton_frame_level(m->canvas)==0 && snapshot() && pixels==reference,
          "reverse wheel restores original export");
    if (worker) {
        // Two cached views, with only the first in range of a group blur.
        CanvasWorker cache{};
        CanvasSnapshot before{},after{};
        CanvasSnapshotLayer old{},next{};
        CanvasSnapshotStroke paint{};
        paint.data.bounding_rect.left=paint.data.bounding_rect.right=74*view.scale;
        paint.key.bounds=paint.data.bounding_rect;
        ReplayCacheEffect blur{LayerEffectType_BLUR,1,i32(view.scale),4};
        push(&old.group_effects,blur);
        push(&next.group_effects,blur);
        push(&next.strokes,&paint);
        push(&before.layers,old);
        push(&after.layers,next);
        cache.scene=&before;
        CanvasRasterPreview image{};
        image.view=view;
        image.view.pan_center={};
        push(&cache.history,image);
        image.view.pan_center.x=1000*view.scale;
        push(&cache.history,image);
        auto bytes=canvas_raster_bytes(view,gl::color_texture_bytes_per_pixel(cache.color_format));
        cache.history_bytes=bytes*2;
        canvas_raster_edit(&cache,&after);
        check(cache.history.count==1 && cache.history_bytes==bytes &&
              cache.history[0].view.pan_center.x==image.view.pan_center.x,"GL filtered history invalidation");
        release(&cache.history);
        release(&next.strokes);
        release(&old.group_effects);
        release(&next.group_effects);
        release(&before.layers);
        release(&after.layers);
        gpu_stop_canvas_worker(renderer);
    }
    auto* previous=ImGui::GetCurrentContext();
    auto* input=ImGui::CreateContext();
    ImGui::SetCurrentContext(input);
    platform.window_id=SDL_GetWindowID(window);
    platform.pointer={64,64};
    SDL_Event pinch{};
    pinch.type=SDL_EVENT_PINCH_UPDATE;
    pinch.pinch.scale=2;
    check(SDL_PushEvent(&pinch),"queue pinch");
    sdl_event_loop(m,&platform);
    check(milton_frame_level(m->canvas)==-1,"pinch enters fine frame");
    pinch.pinch.scale=.5f;
    check(SDL_PushEvent(&pinch),"queue reverse pinch");
    sdl_event_loop(m,&platform);
    check(milton_frame_level(m->canvas)==0 && snapshot() && pixels==reference,"reverse pinch restores ink");
    ImGui::DestroyContext(input);
    ImGui::SetCurrentContext(previous);
    milton_reset_canvas(m);
    gpu_free_strokes(m->renderer,m->canvas);
    gpu_release_data(m->renderer);
    arena_free(&m->root_arena);
    return passed;
}
