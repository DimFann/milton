// Exercise the same window handoff as Settings, without changing preferences.
static bool test_backend_switch()
{
    using Backend=mlt::GraphicsBackend;
    constexpr int w=320,h=256;
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    EditorPresentation display;
    if (display.try_open(Backend::OpenGL,w,h,SDL_WINDOW_HIDDEN)!=TXT_Count) return false;
    PlatformState platform{};
    platform.width=w;
    platform.height=h;
    platform.ui_scale=1;
    platform.window=display.window;
    platform.window_id=SDL_GetWindowID(display.window);
    platform_init(&platform,display.window);
    setup_editor_ui(platform);
    Milton m{};
    milton_init(&m,w,h,1,nullptr,MiltonInit_FOR_TEST);
    m.platform=&platform;
    milton_reset_canvas_and_set_default(&m);
    auto& graphics=m.gui->backend;
    graphics=BackendSettings::startup(Backend::OpenGL,nullptr);
    auto* r=m.renderer;
    if (!gpu_init(r,m.view,&m.gui->picker) || !gpu_start_canvas_worker(r,display.window)) return false;
    auto* layer=m.canvas->working_layer;
    Stroke dot{};
    dot.brush=default_brush();
    dot.brush.radius=16*m.view->scale;
    dot.brush.color={0,0,0,1};
    dot.layer_id=layer->id;
    dot.id=m.canvas->stroke_id_count++;
    dot.num_points=1;
    dot.points=arena_alloc_elem(&m.canvas->arena,v2l);
    dot.pressures=arena_alloc_elem(&m.canvas->arena,float);
    dot.points[0]=raster_to_canvas(m.view,{160,128});
    dot.pressures[0]=1;
    layer::layer_push_stroke(layer,dot);
    m.current_mode=MiltonMode::LIQUEFY;
    m.liquefy_radius=42;
    m.liquefy_strength=100;
    MiltonInput drag{};
    drag.input_count=2;
    drag.points[0]={160,128};
    drag.points[1]={180,128};
    liquefy_input(&m,&drag);
    if (!liquefy_finish(&m)) return false;
    animation_convert_layer(&m,layer);
    auto& timeline=*m.canvas->animation;
    timeline.seek(3);
    timeline.split_frame(true);
    auto camera=*m.view;
    auto* edited=get(&layer->strokes,0)->points;
    std::vector<u8> pixels(w*h*4);
    auto verify=[&]() {
        if (m.canvas->working_layer!=layer || get(&layer->strokes,0)->points!=edited ||
            !m.canvas->history.count || memcmp(&camera,m.view,sizeof(camera)) ||
            platform.window_id!=SDL_GetWindowID(display.window) ||
            display.vulkan!=(graphics.active==Backend::Vulkan) || display.vulkan!=r->portable_canvas ||
            (!display.vulkan && !r->canvas_worker)) return false;
        timeline.seek(3);
        animation_sync_artwork(m.canvas);
        m.gui->show_animation=true;
        timeline.onions.enabled=true;
        auto& holds=timeline.keys[layer->id];
        // Render a blank hold next to the same drawing on either side.
        for (int side=0;side<2;++side) {
            if (side) {
                std::swap(holds[0].cel,holds[1].cel);
                timeline.seek(1);
            }
            animation_sync_artwork(m.canvas);
            if (!gpu_begin_onions(&m) || !r->onions || r->onions->slots.size()!=1) return false;
            if (!gpu_read_export_view(&m,pixels.data(),camera,1)) return false;
            auto* px=&pixels[4*(128*w+180)];
            printf("%s onion %d: %d %d %d\n",mlt::backend_name(graphics.active),side,px[0],px[1],px[2]);
            if (side ? px[0]<=px[2] : px[2]<=px[0]) return false;
            gpu_end_onions(r);
            if (gpu_begin_onions(&m)) return false;
            gpu_end_onions(r);
            if (!gpu_render_to_buffer(&m,pixels.data(),1,0,0,w,h,1) || pixels[4*(128*w+180)]!=pixels[0])
                return false;
        }
        std::swap(holds[0].cel,holds[1].cel);
        timeline.seek(3);
        timeline.playing=true;
        if (!gpu_begin_onions(&m) || r->onions) return false;
        timeline.onions.enabled=false;
        timeline.playing=false;
        animation_sync_artwork(m.canvas);
        if (!gpu_render_to_buffer(&m,pixels.data(),1,0,0,w,h,1) ||
            pixels[4*(128*w+180)]!=pixels[0]) return false;
        timeline.seek(1);
        animation_sync_artwork(m.canvas);
        if (!gpu_render_to_buffer(&m,pixels.data(),1,0,0,w,h,1) ||
            pixels[4*(128*w+180)]>=pixels[0]) return false;
        if (display.vulkan) {
            auto deadline=SDL_GetTicks()+10000;
            do {
                if (!render_portable_canvas(&m,m.view->scale) || SDL_GetTicks()>deadline) return false;
                SDL_Delay(1);
            } while (r->portable_pending || r->portable->replay);
            if (!r->portable->gpu) return false;
        } else {
            gpu_clip_strokes_and_update(&m.root_arena,r,m.view,m.view->scale,m.canvas->root_layer,
                                        &m.working_stroke,0,0,w,h,ClipFlags_TILE_SCENE);
            gpu_render(r,0,0,w,h);
        }
        display.new_frame();
        ImGui::NewFrame();
        ImGui::TextUnformatted("Milton");
        display.compose(r,true);
        display.present(0);
        return true;
    };
    auto zoom_test = [&]() {
        m.flags |= MiltonStateFlags_RUNNING | MiltonStateFlags_AUTOSAVE_BLOCKED;
        auto update = [&]() {
            MiltonInput input{};
            input.mode_to_set=MiltonMode::MODE_COUNT;
            input.flags=MiltonInputFlags_IMGUI_GRABBED_INPUT;
            milton_update_and_render(&m,&input);
        };
        auto settle = [&]() {
            auto deadline=SDL_GetTicks()+3000;
            do {
                SDL_Delay(2);
                update();
                if (SDL_GetTicks()>deadline) return false;
            } while (m.render_settings.navigation_preview ||
                     (display.vulkan ? r->portable_pending || r->portable->replay : !r->tiles->display_ready));
            return true;
        };
        // Look at the displayed stroke, including any foreground preview
        // that might be drawn while the normal canvas replay is pending.
        auto bounds = [&]() {
            const u8* data=nullptr;
            u8* buffer=nullptr;
            if (!display.vulkan) {
                glBindFramebufferEXT(GL_FRAMEBUFFER,r->fbo);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,r->canvas_texture,0);
                data=buffer=gpu_read_sampling_pixels(r);
                glBindFramebufferEXT(GL_FRAMEBUFFER,0);
            } else if (portable_sample(r)) data=r->sampling_pixels;
            int first=w,last=-1;
            if (data) for (int x=0;x<w;++x) {
                if (data[4*(128*w+x)]<data[0]/2) { first=min(first,x); last=max(last,x); }
            }
            free(buffer);
            return std::make_pair(first,last);
        };
        const bool requested=m.canvas->infinite_requested;
        m.canvas->infinite_requested=true;
        platform.tablet.proximity=platform.tablet.down=true;
        platform.pen_pressed=true;
        platform.pen_start={70,128};
        platform.pen_point={10,128};
        MiltonInput drag_input{};
        drag_zoom_tick(&m,&drag_input);
        update();
        platform.pen_pressed=false;
        platform.pen_point={91,128};
        drag_zoom_tick(&m,&drag_input);
        if (!display.vulkan && r->scale!=m.view->scale) return false;
        platform.tablet.proximity=platform.tablet.down=false;
        *m.drag_zoom={};
        update();
        if (!settle()) return false;
        auto baseline=bounds();
        if (baseline.first>=baseline.second) return false;
        for (bool onion : {false,true}) {
            timeline.onions.enabled=onion;
            timeline.seek(3);
            update();
            if (!settle()) return false;
            timeline.seek(1);
            auto start=SDL_GetTicks();
            update();
            // The previous blank or tinted frame may stay up until the
            // replacement is ready. No transient black stroke may move.
            if (m.render_settings.navigation_preview) return false;
            for (;;) {
                auto span=bounds();
                const bool aligned=span.first==baseline.first && span.second==baseline.second;
                if (span.second>=0 && !aligned) return false;
                if (display.vulkan ? !r->portable_pending && !r->portable->replay : r->tiles->display_ready) {
                    if (!aligned) return false;
                    break;
                }
                if (SDL_GetTicks()-start>3000) return false;
                SDL_Delay(1);
                update();
            }
            printf("%s drag zoom, onions %d: stable stroke %d-%d in %llu ms\n",
                   mlt::backend_name(graphics.active),onion,baseline.first,baseline.second,
                   (unsigned long long)(SDL_GetTicks()-start));
        }
        timeline.onions.enabled=false;
        m.canvas->infinite_requested=requested;
        *m.view=camera;
        gpu_update_canvas(r,m.canvas,m.view);
        return settle();
    };
    auto export_test=[&]() {
        const char* ffmpeg=getenv("MILTON_TEST_FFMPEG");
        if (!ffmpeg) return true;
        snprintf(m.settings->ffmpeg_path,sizeof(m.settings->ffmpeg_path),"%s",ffmpeg);
        PATH_CHAR directory[MAX_PATH]={};
        if (!platform_create_temp_directory(TO_PATH_STR("milton-test-export"),directory,MAX_PATH)) return false;
        int original=layer->active_cel, frame=timeline.frame;
        timeline.playback_start=1;
        timeline.playback_end=5;
        bool keep=getenv("MILTON_TEST_KEEP_EXPORTS")!=nullptr;
        for (auto kind : {FileKind_VIDEO_WEBM,FileKind_VIDEO_MP4,FileKind_GIF}) {
            PATH_CHAR path[MAX_PATH]={};
            PATH_SNPRINTF(path,MAX_PATH,kind==FileKind_GIF ? TO_PATH_STR("%s/test.gif") :
                          kind==FileKind_VIDEO_MP4 ? TO_PATH_STR("%s/test.mp4") :
                          TO_PATH_STR("%s/test.webm"),directory);
            PendingExport req{path,rect_from_xywh(100,68,160,120),{320,240},1.f,nullptr,kind,2};
            if (kind==FileKind_VIDEO_MP4) req.size={321,241};
            auto stop=[](Texts,int,int done,int) { return done<3; };
            if (export_animation(&m,req,stop)!=TXT_Count || persist_path_exists(path)
                || layer->active_cel!=original) return false;
            auto go=[&](Texts stage,int index,int done,int total) {
                if (!compose_export_progress(&m,display,stage,index,done,total,true)) return false;
                // The corner of the window must stay opaque and unchanged across
                // rendered cels, holds, and the transition to encoding.
                u8 color[4]={};
                if (display.vulkan) {
                    SDL_Rect corner{2,2,1,1};
                    auto* pixel=SDL_RenderReadPixels(vulkan_presenter.renderer,&corner);
                    if (!pixel) return false;
                    SDL_ReadSurfacePixel(pixel,0,0,color,color+1,color+2,color+3);
                    SDL_DestroySurface(pixel);
                } else {
                    GLint target=-1;
                    glGetIntegerv(GL_FRAMEBUFFER_BINDING,&target);
                    if (target!=0) return false;
                    glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,color);
                }
                display.present(0);
                return color[0]==28 && color[1]==28 && color[2]==28;
            };
            if (export_animation(&m,req,go)!=TXT_export_animation_done || !persist_path_exists(path)
                || layer->active_cel!=original || timeline.frame!=frame || memcmp(&camera,m.view,sizeof(camera)))
                return false;
            if (!keep) persist_remove_file(path);
            else {
                char utf8[MAX_PATH*2]={};
                flight_video_path_to_utf8(path,utf8,sizeof(utf8));
                printf("Animation export %s %s\n",mlt::backend_name(graphics.active),utf8);
            }
        }
        if (!keep) platform_remove_temp_directory(directory);
        timeline.playback_start=0;
        timeline.playback_end=24;
        return true;
    };
    if (!verify() || !zoom_test() || !export_test()) return false;
    for (int i=0;i<4;++i) {
        graphics.pending=display.vulkan ? Backend::OpenGL : Backend::Vulkan;
        auto previous=platform.window_id;
        if (switch_editor_backend(&m,display,platform,[](Backend){return false;})!=TXT_backend_save_error ||
            platform.window_id!=previous || gpu_open_preview_active(r) || !verify()) return false;
        graphics.pending=display.vulkan ? Backend::OpenGL : Backend::Vulkan;
        if (switch_editor_backend(&m,display,platform,[](Backend){return true;})!=TXT_Count ||
            platform.window_id==previous || !gpu_open_preview_active(r) || !r->opening.presented) return false;
        auto deadline=SDL_GetTicks()+10000;
        do {
            MiltonInput input{};
            input.mode_to_set=MiltonMode::MODE_COUNT;
            input.flags=MiltonInputFlags_IMGUI_GRABBED_INPUT;
            m.flags|=MiltonStateFlags_RUNNING|MiltonStateFlags_AUTOSAVE_BLOCKED;
            milton_update_and_render(&m,&input);
            if (display.vulkan && !vulkan_presenter.draw_canvas()) return false;
            display.present(0);
            gpu_open_preview_presented(r);
            if (SDL_GetTicks()>deadline) return false;
            SDL_Delay(3);
        } while (gpu_open_preview_active(r));
        if (!r->opening.started_fade || !verify() || (i==0 && (!zoom_test() || !export_test()))) return false;
        if (!selection_undo_op(&m) || get(&layer->strokes,0)->points!=dot.points ||
            !selection_redo_op(&m) || get(&layer->strokes,0)->points!=edited) return false;
        printf("Switched to %s with unsaved stroke and history intact\n",mlt::backend_name(graphics.active));
    }
    // Exercise the real joined undo/redo path for a copied cel and for
    // the first mark in a gap, including the GPU update after each edit.
    auto history_step = [&](int flag) {
        MiltonInput input{};
        input.mode_to_set=MiltonMode::MODE_COUNT;
        input.flags=flag | MiltonInputFlags_IMGUI_GRABBED_INPUT;
        milton_update_and_render(&m,&input);
    };
    auto& row=timeline.keys[layer->id];
    animation_clear_selection(row);
    timeline.seek(0);
    AnimationRow prior=row;
    int source=timeline.insert_frame(true);
    if (source<0 || row.size()!=3) return false;
    milton_commit_animation_row(&m,prior);
    animation_copy_artwork(&m,layer,source,row[1].cel);
    if (layer->strokes.count!=2) return false;
    history_step(MiltonInputFlags_UNDO);
    if (row.size()!=2 || layer->strokes.count!=1) return false;
    history_step(MiltonInputFlags_REDO);
    if (row.size()!=3 || layer->strokes.count!=2 || !layer->shows(*layer->strokes[1])) return false;

    row[1].start+=2;
    animation_sync_artwork(m.canvas);
    Stroke mark{};
    copy_stroke(&m.canvas->arena,m.view,&dot,&mark);
    mark.id=m.canvas->stroke_id_count++;
    if (!animation_assign_stroke(&m,layer,mark) || row[1].end!=row[2].start) return false;
    layer::layer_push_stroke(layer,mark);
    push(&m.canvas->history,HistoryElement{HistoryElement_STROKE_ADD_JOINED,layer->id});
    history_step(MiltonInputFlags_UNDO);
    if (row.size()!=3 || layer->strokes.count!=2 || layer->active_cel!=-1) return false;
    history_step(MiltonInputFlags_REDO);
    if (row.size()!=4 || layer->strokes.count!=3 || !layer->shows(mark)) return false;
    // Time preparation separately from GPU replay. The existing hold is
    // excluded even when the playhead is inside its duration.
    timeline.onions.enabled=true;
    timeline.seek(4);
    animation_sync_artwork(m.canvas);
    for (int i=0;i<8192;++i) {
        Stroke sample=dot;
        sample.id=m.canvas->stroke_id_count++;
        sample.cel=row[(i%2)*2].cel;
        layer::layer_push_stroke(layer,sample);
    }
    auto start=SDL_GetTicksNS();
    if (!gpu_begin_onions(&m) || !r->onions || r->onions->slots.size()!=2) return false;
    auto& guides=r->onions->slots;
    if (guides[0]->layer.strokes.count!=4097 || guides[1]->layer.strokes.count!=4097) return false;
    gpu_end_onions(r);
    auto cached=SDL_GetTicksNS();
    for (int i=0;i<1000;++i) {
        if (gpu_begin_onions(&m)) return false;
        gpu_end_onions(r);
    }
    printf("8194 onion strokes, initial %.3f ms, cached %.3f us per update\n",
           (cached-start)*1e-6,(SDL_GetTicksNS()-cached)*1e-6);
    timeline.onions.previous=0;
    timeline.onions.next_color={1,0,0};
    if (!gpu_begin_onions(&m) || guides.size()!=1 || guides[0]->layer.strokes[0]->brush.color.g!=0)
        return false;
    gpu_end_onions(r);
    gpu_free_strokes(r,m.canvas,false);
    gpu_release_data(r);
    platform_deinit(&platform);
    display.close();
    SDL_Quit();
    return true;
}
