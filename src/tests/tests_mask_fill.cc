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
        } while (gpu_canvas_rendering(renderer) || m->render_settings.navigation_preview);
        return true;
    };
    tick(0);
    check(settle(),"warm camera");
    tick(1);
    check(milton_frame_level(m->canvas)==-1,"wheel enters finer grid");
    if (worker) {
        check(renderer->tiles && renderer->tiles->navigation_valid &&
              renderer->tiles->navigation_view.scale==1111*4096 &&
              !renderer->canvas_worker->requested,"reuse GL camera without preview job");
    } else if (renderer->portable_canvas) {
        check(!vulkan_presenter.projections.empty() && vulkan_presenter.projections.back().covers_screen &&
              !renderer->portable->replay,"reuse Vulkan camera without preview job");
    }
    check(settle() && snapshot() && opacity()>250 && alpha_at(82)>250,"settled magnified ink");
    tick(-1);
    check(settle() && milton_frame_level(m->canvas)==0 && snapshot() && pixels==reference,
          "reverse wheel restores original export");
    if (worker) gpu_stop_canvas_worker(renderer);
    milton_reset_canvas(m);
    gpu_free_strokes(m->renderer,m->canvas);
    gpu_release_data(m->renderer);
    arena_free(&m->root_arena);
    return passed;
}
