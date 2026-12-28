test_merge_down(bool wide_format = false)
{
    const int size = 256;
    const size_t bytes = (size_t)size * size * 4;
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        fprintf(stderr, "Merge test video initialization failed: %s\n", SDL_GetError());
        return false;
    }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_Window* window = SDL_CreateWindow("Merge test", size, size, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Merge test OpenGL initialization failed: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    PATH_CHAR filename[MAX_PATH] = {};
#if defined(_WIN32)
    PATH_CHAR temporary[MAX_PATH] = {};
    if ( !GetTempPathW(MAX_PATH, temporary) || !GetTempFileNameW(temporary, L"mlt", 0, filename) ) {
        fprintf(stderr, "Cannot create merge test fixture\n");
        SDL_GL_DestroyContext(context); SDL_DestroyWindow(window); SDL_Quit();
        return false;
    }
#else
    strcpy(filename, "TEST_merge_loading.mlt");
#endif
    Milton milton = {};
    milton_init(&milton, size, size, 1, filename, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    milton.persist->mlt_file_path = filename;
    CanvasView* view = milton.view;
    view->screen_size = {size, size};
    view->zoom_center = {0, 0};
    view->pan_center = {0, 0};
    view->scale = 1024;
    view->angle = 0;
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, view, &milton.gui->picker,wide_format);
    auto check = [&](bool condition, const char* label) {
        if ( !condition ) { fprintf(stderr, "Merge FAILED: %s\n", label); passed = false; }
    };
    gpu_resize(r, view);
    gpu_update_brush_outline(r, -100, -100, -1);
    glViewport(0, 0, size, size);
    u8 before[bytes] = {}, after[bytes] = {};
    auto draw = [&](u8* pixels) {
        gpu_update_canvas(r, milton.canvas, view);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_JUST_CLIP);
        r->replay_valid = false;
        gpu_render_canvas(r, 0, 0, size, size, 1, false);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    };
    auto compare = [&](const char* label, int tolerance = 2) {
        draw(after);
        int worst = 0;
        for ( size_t i = 0; i < bytes; ++i ) { worst = max(worst, abs((int)before[i] - (int)after[i])); }
        fprintf(stdout, "Merge %s: %d LSB/channel\n", label, worst);
        check(worst <= tolerance, label);
    };
    auto add = [&](Layer* layer, u32 flags, v3f color, float alpha, int y, int shape = 0) {
        Stroke stroke = {};
        stroke.id = milton.canvas->stroke_id_count++;
        stroke.layer_id = layer->id;
        stroke.flags = flags;
        stroke.brush = default_brush();
        stroke.brush.radius = 18 * view->scale;
        stroke.brush.pressure_size = 0;
        stroke.brush.alpha = alpha;
        stroke.brush.color = to_premultiplied(color, alpha);
        stroke.brush.shape = shape;
        stroke.brush.hardness = 4;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&milton.canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&milton.canvas->arena, 2, f32);
        stroke.points[0] = raster_to_canvas(view, v2l{40, y});
        stroke.points[1] = raster_to_canvas(view, v2l{210, y});
        stroke.pressures[0] = 0.25f; stroke.pressures[1] = 0.85f;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        layer::layer_push_stroke(layer, stroke);
    };
    // Legacy records store parent IDs, while v20 stores postfix spans.
    // Exercise the reader directly so corruption tests cannot open a dialog.
    auto read_records = [&](int n, u32 version, int bad_span, int reference) {
        auto probe = std::make_unique<Layer>();
        probe->strokes.count = 1;
        FILE* file = tmpfile();
        if (!file) return false;
        fwrite(&n,sizeof(n),1,file);
        for (int i=1; i<=n; ++i) {
            int link = version<MLT_VERSION_MERGE_PROGRAM ? i-1 : (i==n ? bad_span : i-1);
            float opacity = 0.9f;
            i64 effects = 0;
            fwrite(&i,sizeof(i),1,file);
            fwrite(&link,sizeof(link),1,file);
            fwrite(&opacity,sizeof(opacity),1,file);
            fwrite(&effects,sizeof(effects),1,file);
        }
        if (reference>=0) fwrite(&reference,sizeof(reference),1,file);
        rewind(file);
        bool ok = read_layer_groups(probe.get(),&milton.canvas->arena,file,version);
        fclose(file);
        if (!ok) return false;
        if (reference<0 || reference>n) return true;
        merge_compact_groups(probe.get());
        return layer::group_count(probe->groups)==n && probe->groups->id==1
            && probe->strokes.root.data[0].group_id==1 && merge_schedule(probe->groups).size()==size_t(n+1);
    };
    check(read_records(64,MLT_VERSION_WIDE_BRUSH,0,64),"compile legacy depth 64 and remap stroke");
    check(!read_records(65,MLT_VERSION_WIDE_BRUSH,0,65),"reject invalid legacy depth");
    check(read_records(65,MLT_VERSION_MERGE_PROGRAM,64,1),"flat reader accepts depth 65");
    check(!read_records(3,MLT_VERSION_MERGE_PROGRAM,1,1),"reject crossing spans");
    check(!read_records(3,MLT_VERSION_MERGE_PROGRAM,3,1),"reject oversized span");
    check(!read_records(3,MLT_VERSION_MERGE_PROGRAM,2,4),"reject unknown stroke reference");
    check(!read_records(3,MLT_VERSION_MERGE_PROGRAM,2,-1),"reject truncated references");
    if (FILE* bad=tmpfile()) {
        LayerGroup invalid{1,1,nullptr,1,nullptr};
        check(!write_layer_groups(&invalid,bad),"do not save invalid merge programs");
        fclose(bad);
    } else check(false,"temporary program file");
    Layer* backdrop = milton.canvas->working_layer;
    for ( int y = 30; y < 240; y += 45 ) { add(backdrop, 0, {0.7f, 0.15f, 0.25f}, 1, y); }
    milton_new_layer(&milton);
    Layer* lower = milton.canvas->working_layer;
    for ( int y = 30; y < 240; y += 45 ) { add(lower, 0, {0.1f, 0.6f, 0.2f}, 0.65f, y); }
    lower->alpha = 0.75f;
    add(lower, StrokeFlag_ERASER, {}, 0.4f, 75);
    milton_new_layer(&milton);
    Layer* upper = milton.canvas->working_layer;
    for ( int y = 30; y < 240; y += 45 ) { add(upper, 0, {0.15f, 0.3f, 0.9f}, 0.8f, y); }
    add(upper, StrokeFlag_ERASER, {}, 1, 30);
    add(upper, StrokeFlag_ERASER, {}, 0.4f, 75);
    add(upper, StrokeFlag_ERASER | StrokeFlag_PRESSURE_TO_OPACITY, {}, 0.7f, 120);
    add(upper, StrokeFlag_ERASER | StrokeFlag_DISTANCE_TO_OPACITY, {}, 0.8f, 165, BrushShape_RECTANGLE);
    add(upper, StrokeFlag_BLUR, {}, 0.6f, 210);
    if (wide_format) {
        v2l box[] = {{64*1024,42*1024},{192*1024,42*1024},{192*1024,58*1024},{64*1024,58*1024}};
        auto* mask = stroke_mask_create(box,4);
        push(&milton.canvas->masks,mask);
        add(upper,StrokeFlag_FILL|StrokeFlag_PRESERVE_OPACITY,{0.8f,0.3f,0.4f},0.4f,50);
        peek(&upper->strokes)->mask = mask;
        add(upper,StrokeFlag_BLUR|StrokeFlag_SPECTRAL_BLUR,{},0.4f,120);
        add(upper,StrokeFlag_OPACITY_SMOOTH,{},0.5f,165);
    }
    upper->alpha = 0.65f;
    LayerEffect effect = {};
    effect.type = LayerEffectType_BLUR;
    effect.enabled = true;
    effect.blur.original_scale = (i32)view->scale;
    effect.blur.kernel_size = 2;
    upper->effects = &effect;
    u8* export_before = (u8*)calloc(bytes, 1);
    if ( !export_before ) { milton_die_gracefully("Cannot allocate merge export comparison."); }
    check(gpu_render_to_buffer(&milton, export_before, 2, 0, 0, size / 2, size / 2, 0), "export before merge");
    draw(before);
    i64 strokes = layer::count_strokes(milton.canvas->root_layer);
    if ( wide_format ) { milton.persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH; }
    check(layer_merge_down(&milton), "first merge");
    check(!wide_format || milton.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH,
          "merging must not downgrade the canvas format");
    check(milton.canvas->working_layer == lower && layer::number_of_layers(milton.canvas->root_layer) == 2
          && layer::count_strokes(milton.canvas->root_layer) == strokes, "one layer removed, no strokes lost");
    compare("hard, soft, pressure, rectangular erasers, blur and layer opacity/effect");
    check(gpu_render_to_buffer(&milton, after, 2, 0, 0, size / 2, size / 2, 0), "export after merge");
    int export_worst = 0;
    for ( size_t i = 0; i < bytes; ++i ) { export_worst = max(export_worst, abs((int)export_before[i] - (int)after[i])); }
    fprintf(stdout, "Merge transparent 2x cropped export: %d LSB/channel\n", export_worst);
    check(export_worst <= 2, "transparent high-resolution export keeps original appearance");
    free(export_before);
    add(lower, 0, {0.8f, 0.7f, 0.1f}, 0.7f, 95);
    draw(before);
    check(layer_merge_down(&milton), "repeated merge");
    compare("nested merge after new paint");
    milton_new_layer(&milton);
    Layer* second_lower = milton.canvas->working_layer;
    add(second_lower, 0, {0.9f, 0.2f, 0.4f}, 0.8f, 95);
    milton_new_layer(&milton);
    add(milton.canvas->working_layer, StrokeFlag_ERASER, {}, 0.35f, 95);
    check(layer_merge_down(&milton), "create another isolated merge");
    draw(before);
    check(layer_merge_down(&milton), "merge two previously merged layers");
    compare("two merged layers with overlapping group IDs");
    Layer* merged = milton.canvas->working_layer;
    int compact_count = layer::group_count(merged->groups);
    check(compact_count > 0 && compact_count < 8, "remove redundant merge scopes");
    draw(before);
    check(milton_save(&milton) > 0, "save merged canvas");
    gpu_free_strokes(r, milton.canvas);
    milton_load(&milton);
    check((milton.flags & MiltonStateFlags_JUST_SAVED) != 0
          && layer::group_count(milton.canvas->working_layer->groups) == compact_count
          && milton.persist->mlt_binary_version == MLT_VERSION_MERGE_PROGRAM,
          "reload group structure and format");
    merged = milton.canvas->working_layer;
    compare("save/load", 0);
    draw(before);
    Stroke working = {};
    add(merged, StrokeFlag_ERASER, {}, 1, 75);
    working = pop(&merged->strokes);
    working.brush.radius = 30 * view->scale;
    milton.working_stroke.brush = working.brush;
    milton.working_stroke.flags = working.flags;
    milton.working_stroke.layer_id = merged->id;
    milton.working_stroke.num_points = 2;
    memcpy(milton.working_stroke.points, working.points, 2 * sizeof(v2l));
    memcpy(milton.working_stroke.pressures, working.pressures, 2 * sizeof(f32));
    milton.working_stroke.bounding_rect = bounding_box_for_stroke(&milton.working_stroke);
    draw(after);
    size_t center = ((size - 1 - 75) * size + 100) * 4;
    check(abs(after[center] - (int)(255 * view->background_color.r)) <= 1
          && abs(after[center + 1] - (int)(255 * view->background_color.g)) <= 1,
          "new eraser cuts all original groups");
    memcpy(before, after, bytes);
    // Updating the view invalidates replay, so verify the checkpoint directly.
    gpu_render_canvas(r, 0, 0, size, size, 1, false);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
    glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
    check(r->replay_cache_hit && memcmp(before, after, bytes) == 0, "replay cache restores merged base for new eraser");
    reset_working_stroke(&milton);
    r->disable_display_transitions = true;
    check(gpu_start_canvas_worker(r, window), "start merge rendering worker");
    if ( r->canvas_worker ) {
        SDL_SetAtomicInt(&r->canvas_worker->disable_peripheral, 1);
        const u32 tools[] = {0, StrokeFlag_ERASER, StrokeFlag_BLUR};
        for ( u32 flags : tools ) {
            milton.working_stroke.num_points = 2;
            milton.working_stroke.flags = flags;
            draw(before);
            gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                        &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
            gpu_render(r, 0, 0, size, size);
            int generation = r->canvas_worker->requested_generation;
            u32 start = SDL_GetTicks();
            while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                    && SDL_GetAtomicInt(&r->canvas_worker->status) >= 0 && SDL_GetTicks() - start < 10000 ) {
                SDL_Delay(1);
            }
            bool done = SDL_GetAtomicInt(&r->canvas_worker->completed) == generation;
            check(done, "merged worker completes");
            if ( !done ) { break; }
            gpu_render(r, 0, 0, size, size);
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
            int peak=0, differences=0;
            for (int i=0;i<int(bytes);++i) if (after[i]!=before[i]) {
                ++differences;
                peak=max(peak,abs(int(after[i])-before[i]));
            }
            fprintf(stdout,"Worker %u: %d differences, %d LSB peak\n",flags,differences,peak);
            // Normalized 16-bit blur at different padded texture sizes can
            // straddle one byte-rounding threshold on Mesa.
            bool rounded = wide_format && flags==StrokeFlag_BLUR && differences==1 && peak==1;
            check(!differences || rounded, "worker pen/eraser/blur matches synchronous merged rendering");
        }
    }
    reset_working_stroke(&milton);
    if ( r->canvas_worker ) {
        draw(before);
        v3f original = view->background_color;
        v3f preview = {0.12f, 0.26f, 0.34f};
        int generation = r->canvas_worker->requested_generation;
        int builds = r->tile_builds, composites = r->tile_composites;
        glBindFramebufferEXT(GL_FRAMEBUFFER, 0);
        gpu_set_background_preview(r, true, original, preview);
        gpu_render(r, 0, 0, size, size);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->helper_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
        check(abs((int)after[0] - (int)(preview.r * 255)) <= 2
              && abs((int)after[1] - (int)(preview.g * 255)) <= 2
              && abs((int)after[2] - (int)(preview.b * 255)) <= 2,
              "live preview recolors a flat background");
        bool tested_artwork = false;
        for ( size_t i = 0; i < bytes; i += 4 ) {
            float dr = before[i] / 255.0f - original.r;
            float dg = before[i + 1] / 255.0f - original.g;
            float db = before[i + 2] / 255.0f - original.b;
            if ( dr * dr + dg * dg + db * db > 0.04f ) {
                tested_artwork = true;
                check(abs((int)before[i] - (int)after[i]) <= 1
                      && abs((int)before[i + 1] - (int)after[i + 1]) <= 1
                      && abs((int)before[i + 2] - (int)after[i + 2]) <= 1,
                      "live preview preserves distinctly colored artwork");
                break;
            }
        }
        check(tested_artwork, "live preview fixture contains distinct artwork");
        preview = {0.4f, 0.5f, 0.6f};
        gpu_set_background_preview(r, true, original, preview);
        gpu_render(r, 0, 0, size, size);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->helper_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
        check(abs((int)after[0] - (int)(preview.r * 255)) <= 2
              && abs((int)after[1] - (int)(preview.g * 255)) <= 2
              && abs((int)after[2] - (int)(preview.b * 255)) <= 2,
              "live preview follows further changes");
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, after);
        check(memcmp(before, after, bytes) == 0
              && r->canvas_worker->requested_generation == generation
              && r->tile_builds == builds && r->tile_composites == composites,
              "live preview must not modify the canvas or request reconstruction");
        gpu_set_background_preview(r, false, {}, {});
        milton_commit_background_color(&milton, preview);
        gpu_clip_strokes_and_update(&milton.root_arena, r, view, view->scale, milton.canvas->root_layer,
                                    &milton.working_stroke, 0, 0, size, size, ClipFlags_TILE_SCENE);
        gpu_render(r, 0, 0, size, size);
        generation = r->canvas_worker->requested_generation;
        u32 started = SDL_GetTicks();
        while ( SDL_GetAtomicInt(&r->canvas_worker->completed) != generation
                && SDL_GetAtomicInt(&r->canvas_worker->status) >= 0 && SDL_GetTicks() - started < 10000 ) {
            SDL_Delay(1);
        }
        bool done = SDL_GetAtomicInt(&r->canvas_worker->completed) == generation;
        check(done, "accurate rendering completes after release");
        if ( done ) {
            gpu_render(r, 0, 0, size, size);
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            glReadPixels(0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, before);
            compare("accurate background after release", 2);
        }
    }
    gpu_stop_canvas_worker(r);
    v3f old_background = view->background_color;
    v3f new_background = {0.15f, 0.25f, 0.35f};
    milton_commit_background_color(&milton, new_background);
    check(milton_save(&milton) > 0, "save background history with merged layers");
    gpu_free_strokes(r, milton.canvas);
    milton_load(&milton);
    milton_validate(&milton);
    check(milton.canvas->history.count == 2
          && milton.canvas->history[1].type == HistoryElement_BACKGROUND_COLOR
          && milton.canvas->background_changes.count == 2
          && milton.canvas->background_changes[1].before == old_background
          && milton.canvas->background_changes[1].after == new_background,
          "background history survives save/load even after a merge");
    PlatformState history_platform = {};
    milton.platform = &history_platform;
    milton.flags |= MiltonStateFlags_AUTOSAVE_BLOCKED;
    milton.mode_gui_visibility[Milton::GuiVisibleCategory_DRAWING] = false;
    MiltonInput history_input = {};
    history_input.mode_to_set = MiltonMode::MODE_COUNT;
    history_input.flags = MiltonInputFlags_UNDO | MiltonInputFlags_IMGUI_GRABBED_INPUT;
    milton_update_and_render(&milton, &history_input);
    check(view->background_color == old_background, "undo loaded background change");
    history_input.flags = MiltonInputFlags_REDO | MiltonInputFlags_IMGUI_GRABBED_INPUT;
    milton_update_and_render(&milton, &history_input);
    check(view->background_color == new_background, "redo loaded background change");
    gpu_free_strokes(r, milton.canvas);
    milton_reset_canvas_and_set_default(&milton);
    Layer* base = milton.canvas->working_layer;
    for (int i=0;i<1000;++i) {
        milton_new_layer(&milton);
        add(milton.canvas->working_layer,0,{0.2f,0.4f,0.6f},0.5f,20+i%200);
        if (!layer_merge_down(&milton) || base->groups) { check(false,"compact ordinary merge"); break; }
    }
    check(base->strokes.count==1000 && !base->groups,"1000 merges retain one plain stroke list");
    milton.persist->mlt_file_path = filename;
    const auto merged_bytes = milton_save(&milton);
    milton_reset_canvas_and_set_default(&milton);
    milton.persist->mlt_file_path = filename;
    base = milton.canvas->working_layer;
    for (int i=0;i<1000;++i) add(base,0,{0.2f,0.4f,0.6f},0.5f,20+i%200);
    check(merged_bytes && milton_save(&milton)==merged_bytes,"plain merges have no file overhead");
    if (!wide_format) {
        SDL_GPUDevice* device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV,false,"vulkan");
        check(device != nullptr,"Vulkan device for isolated replay");
        for (int kind=0;kind<3;++kind) {
            gpu_free_strokes(r,milton.canvas);
            milton_reset_canvas_and_set_default(&milton);
            milton.persist->mlt_file_path = filename;
            view->zoom_center = {128,128};
            view->pan_center = {1ll<<48,-(1ll<<48)};
            view->scale = 1024;
            view->angle = 0;
            view->background_color = {1,1,1};
            auto* doc = milton.canvas;
            bool balanced = kind==2;
            const int n = balanced ? 4096 : 1001;
            auto slots = [&]() {
                unsigned peak=0;
                for (auto step : merge_schedule(doc->working_layer->groups))
                    if (step.depth>peak) peak=step.depth;
                return peak;
            };
            auto start = SDL_GetTicks();
            for (int i=0;i<n;++i) {
                if (i) milton_new_layer(&milton);
                auto* leaf = doc->working_layer;
                leaf->alpha = 0.75f;
                int y=32+(i%7)*32;
                add(leaf,0,{float(i%3)/3,0.25f,float(i%5)/5},0.85f,y);
                if (i%7==0) add(leaf,StrokeFlag_ERASER,{},0.7f,y+12);
                if (kind==1 && i) {
                    // Insert the new layer below the accumulated result.
                    auto* top=leaf->prev;
                    leaf->prev=nullptr;
                    leaf->next=top;
                    top->prev=leaf;
                    top->next=nullptr;
                    doc->root_layer=leaf;
                    milton_set_working_layer(&milton,top);
                }
                for (int carry=i;balanced ? (carry&1) : carry!=0;carry=balanced ? carry/2 : 0) {
                    check(layer_merge_down(&milton),"merge beyond former group limits");
                    doc->working_layer->alpha=0.98f;
                    if (!balanced) add(doc->working_layer,0,{1,0.6f,0.1f},0.2f,128);
                }
                if (!balanced && (i==7 || i==8 || i==9 || i==64 || i==65 || i==1000))
                    check(slots()<=2,"historical depth cannot grow the live stack");
            }
            auto elapsed=SDL_GetTicks()-start;
            int ops=layer::group_count(doc->working_layer->groups);
            int peak=slots();
            check(doc->root_layer==doc->working_layer && !doc->root_layer->next
                  && ops==2*n-2 && peak<=(balanced ? 12 : 2),"one compacted layer");
            auto bytes_saved=milton_save(&milton);
            check(bytes_saved>0,"save stress drawing");
#if defined(_WIN32)
            if (SDL_getenv("MILTON_WRITE_MERGE_FIXTURES") && kind)
                check(CopyFileW(filename,balanced ? L"merge-balanced.mlt" : L"merge-chain.mlt",TRUE)!=0,
                      "copy fresh fixture");
#endif
            start=SDL_GetTicks();
            draw(before);
            auto gl_ms=SDL_GetTicks()-start;
            gpu_free_strokes(r,doc);
            milton_load(&milton);
            doc=milton.canvas;
            check(layer::group_count(doc->working_layer->groups)==ops && slots()==peak,
                  "reopen stress drawing");
            compare("stress drawing after reopening",0);
            fprintf(stdout,"Merge case %d: %d ops, %d live levels, %llu bytes, %llu ms merge, %llu ms GL replay\n",
                    kind,ops,peak,(unsigned long long)bytes_saved,(unsigned long long)elapsed,(unsigned long long)gl_ms);
            if (device) for (bool precise : {false,true}) {
                PortableCanvas state;
                auto scene=state.snapshot(&milton);
                auto viewport=canvas_viewport(*view,view->scale);
                viewport.anchor={16,16};
                mlt::Frame cpu;
                start=SDL_GetTicks();
                check(state.init_compute(precise,false,device)
                    && state.compute.export_pixels(after,scene,viewport,0xffffffff,32,32)
                    && !state.compute.recovered_tiles,"deep Vulkan GPU export");
                fprintf(stdout,"Merge Vulkan %d: %llu ms, %d recovered tiles\n",int(precise),
                        (unsigned long long)(SDL_GetTicks()-start),int(state.compute.recovered_tiles));
                check(mlt::render(scene,viewport,32,32,cpu,nullptr,32,precise),"deep CPU reference");
                portable_composite(cpu,before,{1,1,1},1,{0,0,32,32});
                int worst=0;
                for (int j=0;j<32*32*4;++j) worst=max(worst,abs(int(after[j])-before[j]));
                check(worst<=2 && before[0]<255,"deep Vulkan matches reference");
            }
            add(doc->working_layer,StrokeFlag_ERASER,{},1,128);
            draw(after);
            int pixel=4*(127*size+128);
            if (after[pixel]!=after[0]) fprintf(stderr,"Erased %d vs corner %d\n",after[pixel],after[0]);
            check(!memcmp(after+pixel,after,4),"post-load eraser reaches all ranges");
        }
        // Optional two-layer fixture produced by the pre-v20 editor,
        // with a lower layer at the old maximum nesting depth.
        if (device && SDL_getenv("MILTON_LEGACY_MERGE_FIXTURE")) {
            gpu_free_strokes(r,milton.canvas);
            PATH_CHAR* temporary_path = milton.persist->mlt_file_path;
            PATH_CHAR legacy[] = TO_PATH_STR("merge-legacy-64.mlt");
            milton.persist->mlt_file_path = legacy;
            milton_load(&milton);
            milton.persist->mlt_file_path = temporary_path;
            check(milton.persist->mlt_binary_version==MLT_VERSION_WIDE_BRUSH
                  && (milton.flags & MiltonStateFlags_AUTOSAVE_BLOCKED),"legacy migration pauses autosave");
            PortableCanvas state;
            auto snapshot = state.snapshot(&milton);
            auto viewport = canvas_viewport(*view,view->scale);
            check(state.init_compute(false,false,device)
                  && state.compute.export_pixels(after,snapshot,viewport,0xffffffff,size,size)
                  && !state.compute.recovered_tiles,"direct Vulkan legacy replay");
            view->angle=0.27f;
            draw(before);
            check(layer_merge_down(&milton),"merge at the legacy depth limit");
            compare("legacy depth 64 plus one, rotated");
            check(milton_save(&milton)>0,"save migrated copy");
            gpu_free_strokes(r,milton.canvas);
            milton_load(&milton);
            compare("migrated copy after reopening");
        }
        if (device) SDL_DestroyGPUDevice(device);
    }
    canvas_worker_release_renderer(r);
    arena_free(&milton.root_arena);
#if defined(_WIN32)
    check(DeleteFileW(filename) != 0, "remove temporary fixture");
#else
    check(remove(filename) == 0, "remove temporary fixture");
#endif
    SDL_GL_DestroyContext(context); SDL_DestroyWindow(window); SDL_Quit();
    return passed;
}

static bool
