static bool
test_liquefy()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Liquefy FAILED: %s\n", message); passed = false; }
    };

    CanvasState canvas = {};
    canvas.arena = arena_init(1024 * 1024);
    Layer* active = arena_alloc_elem(&canvas.arena, Layer);
    Layer* other = arena_alloc_elem(&canvas.arena, Layer);
    Layer* hidden = arena_alloc_elem(&canvas.arena, Layer);
    memset(hidden, 0, sizeof(*hidden));
    memset(active, 0, sizeof(*active));
    memset(other, 0, sizeof(*other));
    active->id = 1;
    other->id = 2;
    active->next = other;
    other->prev = active;
    other->next = hidden;
    hidden->prev = other;
    hidden->id = 3;
    hidden->strokes.arena = &canvas.arena;
    strokelist_init_bucket(&hidden->strokes.root);
    active->flags = other->flags = LayerFlags_VISIBLE;
    active->strokes.arena = other->strokes.arena = &canvas.arena;
    strokelist_init_bucket(&active->strokes.root);
    strokelist_init_bucket(&other->strokes.root);
    canvas.root_layer = canvas.working_layer = active;

    CanvasView view = {};
    view.scale = 16;
    const i64 origin = INT64_MAX - 10000;
    view.pan_center = {origin, origin};
    Selection selection = {};
    Milton milton = {};
    milton.canvas = &canvas;
    milton.view = &view;
    milton.selection = &selection;
    milton.current_mode = MiltonMode::LIQUEFY;
    milton.liquefy_radius = 10;
    milton.liquefy_strength = 100;

    v2l points[] = {{origin - 1000, origin}, {origin + 1000, origin}};
    v2l distant[] = {{origin - 1000, origin + 500}, {origin + 1000, origin + 500}};
    f32 pressure[] = {0.25f, 0.75f};
    f32 angles[] = {3.0f, -3.0f};
    Stroke line = {};
    // A co-located paint line and blur must follow the same bend even
    // when one has only two samples and the other has one per pixel.
    {
        auto warp=[&](int spacing) {
            std::vector<v2l> path;
            for (int x=-240;x<=240;x+=spacing) path.push_back({x*1024,0});
            Stroke s{};
            s.flags=spacing==1 ? 0 : StrokeFlag_BLUR;
            std::vector<LiquefySample> samples;
            for (int y=0;y<96;++y) {
                s.points=path.data();
                s.num_points=i32(path.size());
                if (!liquefy_deform(s,{0,y*1024},120*1024,0,1024,samples)) break;
                path.clear();
                for (auto& v:samples) path.push_back(v.point);
            }
            return path;
        };
        auto sparse=warp(480),dense=warp(1);
        double worst=0;
        size_t j=1;
        for (auto p:dense) {
            while (j+1<sparse.size() && sparse[j].x<p.x) ++j;
            auto a=sparse[j-1],b=sparse[j];
            double t=double(p.x-a.x)/(b.x-a.x);
            worst=max(worst,fabs(a.y+t*(b.y-a.y)-p.y)/1024.);
        }
        fprintf(stderr,"Liquefy sparse vs dense: %.3f px, %zu sparse samples\n",worst,sparse.size());
        check(worst<.5 && sparse.size()<160 && sparse.front().y==0 && sparse.back().y==0,
              "small dabs bend sparse strokes locally like dense strokes");
    }
    {
        std::vector<v2l> saturated(16384,points[0]);
        saturated.back()=points[1];
        Stroke full{};
        full.num_points=(i32)saturated.size();
        full.points=saturated.data();
        std::vector<LiquefySample> refined;
        check(liquefy_deform(full,{origin,origin},160,0,40,refined)
              && refined.size()>saturated.size() && refined.size()<=STROKE_EDIT_POINTS,
              "a saturated input stroke still bends between its last two samples");
    }
    {
        // Replay a rightward push against a wide gray rectangle beside
        // a narrow outline. The rectangle centerline starts outside the tool.
        Stroke wide{};
        wide.brush=default_brush();
        wide.brush.radius=150;
        wide.brush.shape=BrushShape_RECTANGLE;
        wide.brush.shape_aspect=.2f;
        wide.brush.shape_axis_x=1;
        wide.brush.shape_axis_y=0;
        wide.brush.pressure_size_min=0;
        v2l path[]={{origin+160,origin-500},{origin+160,origin+500}};
        float sizes[]={1,1};
        wide.points=path;
        wide.pressures=sizes;
        wide.num_points=2;
        wide.bounding_rect=bounding_box_for_stroke(&wide);
        std::vector<LiquefySample> samples;
        push(&active->strokes,wide);
        LiquefyIndex lookup;
        selection.liquefy_layer_id=active->id;
        check(liquefy_batch(&milton,active,{{{origin,origin},20,0}},120,lookup,samples),
              "the edge of a wide rectangle follows the drag");
        auto* result=get(&active->strokes,0);
        i64 peak=0;
        for (int i=0;i<result->num_points;++i) peak=max(peak,result->points[i].x-path[0].x);
        check(peak>=19 && liquefy_finish(&milton) && selection_undo_op(&milton)
              && result->points==path,"wide edge keeps up with the line and undoes cleanly");
        selection_reset(&milton);
        reset(&canvas.history);
        pop(&active->strokes);
        wide.brush.shape_axis_x=0;
        wide.brush.shape_axis_y=1;
        check(!liquefy_deform(wide,{origin,origin},120,20,0,samples),
              "rotated short side misses the drag");
        wide.brush.shape=BrushShape_ROUND;
        wide.flags=StrokeFlag_BLUR;
        check(liquefy_deform(wide,{origin,origin},120,20,0,samples),
              "round blur tip reaches the drag");
        sizes[0]=sizes[1]=.1f;
        check(!liquefy_deform(wide,{origin,origin},120,20,0,samples),
              "pressure-reduced tip misses the drag");
    }
    {
        LiquefyPreviewCost cost;
        Stroke filter{};
        filter.flags=StrokeFlag_BLUR;
        for (int i=0;i<3;++i) cost.include(filter);
        check(!cost.dense(),"light blur still refreshes during a pause");
        cost.include(filter);
        check(cost.dense(),"stacked blur waits for release");
        cost={};
        filter.flags|=StrokeFlag_SPECTRAL_BLUR;
        cost.include(filter);
        check(cost.dense(),"spectral blur waits for release");
        cost={};
        for (int i=0;i<128;++i) cost.include(line);
        check(cost.dense(),"dense strokes wait for release");
        LayerGroup group{};
        LayerEffect fx{};
        fx.type=LayerEffectType_BLUR;
        group.effects=&fx;
        active->groups=&group;
        check(!LiquefyPreviewCost::blurred(active),"ignore disabled blur");
        fx.enabled=true;
        check(LiquefyPreviewCost::blurred(active),"detect merged layer blur");
        active->groups=nullptr;
    }
    // A sparse 50k pixel jump used to hit the 16384-step guard.
    // Compare the same line delivered as 200 pen packets.
    auto drag=[&](int packets) {
        v2l start{0,0};
        float p=1;
        Stroke dot{};
        dot.brush=default_brush();
        dot.brush.radius=16;
        dot.num_points=1;
        dot.points=&start;
        dot.pressures=&p;
        dot.bounding_rect=bounding_box_for_stroke(&dot);
        dot.layer_id=active->id;
        push(&active->strokes,dot);
        view.pan_center={};
        MiltonInput packet{};
        packet.input_count=packets+1;
        for (int j=0;j<=packets;++j) packet.points[j]={50000*j/packets,0};
        liquefy_input(&milton,&packet);
        auto* result=get(&active->strokes,0);
        v2l end=result->points[0];
        check(liquefy_finish(&milton) && selection_undo_op(&milton)
              && result->points[0]==start && selection_redo_op(&milton)
              && result->points[0]==end,"sparse drag is one reversible edit");
        selection_reset(&milton);
        reset(&canvas.history);
        pop(&active->strokes);
        view.pan_center={origin,origin};
        return end;
    };
    v2l sparse=drag(1),dense=drag(200);
    check(sparse==dense && sparse.x==800000,"sparse and dense motion preserve spacing");
    line.id = 1;
    line.layer_id = active->id;
    line.brush = default_brush();
    line.brush.radius = 16;
    line.points = points;
    line.pressures = pressure;
    line.angles = angles;
    line.num_points = 2;
    line.bounding_rect = bounding_box_for_stroke(&line);
    {
        v2l path[]={{origin-3000,origin},points[0],points[1],{origin+3000,origin}};
        float sizes[]={.1f,.25f,.75f,.9f},tilts[]={1,3,-3,-1};
        auto long_line=line;
        long_line.num_points=4;
        long_line.points=path;
        long_line.pressures=sizes;
        long_line.angles=tilts;
        long_line.bounding_rect=bounding_box_for_stroke(&long_line);
        push(&active->strokes,long_line);
        LiquefyIndex lookup;
        std::vector<LiquefySample> samples;
        std::vector<LiquefyDab> dabs;
        for (int j=0;j<8;++j) dabs.push_back({{origin,origin+16*j},0,16});
        selection.liquefy_layer_id=active->id;
        check(liquefy_batch(&milton,active,dabs,160,lookup,samples),"bend the middle of a longer path");
        auto* result=get(&active->strokes,0);
        int last=result->num_points-1;
        check(last>3 && result->points[0]==path[0] && result->points[last]==path[3]
              && result->pressures[0]==sizes[0] && result->pressures[last]==sizes[3]
              && result->angles[0]==tilts[0] && result->angles[last]==tilts[3]
              && samples.size()==size_t(last-1),"local subdivision preserves both untouched tails");
        check(liquefy_finish(&milton) && selection_undo_op(&milton) && result->points==path
              && result->num_points==4,"undo restores the unsplit path");
        selection_reset(&milton);
        reset(&canvas.history);
        pop(&active->strokes);
    }
    push(&active->strokes, line);
    line.id = 2;
    line.layer_id = other->id;
    push(&other->strokes, line);
    line.id = 4;
    line.layer_id = hidden->id;
    push(&hidden->strokes, line);
    line.id = 3;
    line.layer_id = active->id;
    line.points = distant;
    line.bounding_rect = bounding_box_for_stroke(&line);
    push(&active->strokes, line);

    MiltonInput input = {};
    input.input_count = 2;
    input.points[0] = {0, 0};
    input.points[1] = {0, 6};
    liquefy_input(&milton, &input);
    Stroke* edited = get(&active->strokes, 0);
    check(edited->num_points > 2 && edited->points[0] == points[0]
          && edited->points[edited->num_points - 1] == points[1],
          "a long segment bends locally and keeps both endpoints");
    bool bent = false;
    for ( i32 i = 1; i < edited->num_points - 1; ++i ) {
        if ( edited->points[i].y > origin && edited->pressures[i] > pressure[0]
             && edited->pressures[i] < pressure[1] && fabsf(edited->angles[i]) >= 3.0f ) { bent = true; }
    }
    check(bent && milton.render_settings.do_full_redraw, "drag moves interpolated pressure and tilt samples");
    check(get(&active->strokes, 1)->points == distant && get(&other->strokes, 0)->points == points,
          "distant strokes and the other layer are unaffected");
    check(canvas.history.count == 0 && liquefy_finish(&milton) && canvas.history.count == 1,
          "multiple brush steps are one undo entry");
    v2l* pushed = edited->points;
    const i32 pushed_count = edited->num_points;
    check(selection_undo_op(&milton) && edited->points == points && edited->num_points == 2
          && edited->pressures == pressure && edited->angles == angles, "undo restores the original geometry");
    check(selection_redo_op(&milton) && edited->points == pushed && edited->num_points == pushed_count,
          "redo restores the bent geometry");

    {
        v2l square[]={{origin-300,origin-300},{origin+300,origin-300},
                      {origin+300,origin+300},{origin-300,origin+300}};
        auto* hole=stroke_mask_create(square,4);
        hole->inverted=true;
        edited->mask=hole;
        liquefy_input(&milton,&input);
        check(!liquefy_finish(&milton) && edited->points==pushed && edited->mask==hole
              && canvas.history.count==1,"motion inside a mask hole leaves hidden strokes and history unchanged");
        edited->mask=nullptr;
        stroke_mask_free(hole);
    }

    milton.liquefy_strength = 0;
    liquefy_input(&milton, &input);
    check(!liquefy_finish(&milton) && canvas.history.count == 1, "zero strength creates no edit");
    milton.liquefy_strength = 100;
    active->flags &= ~LayerFlags_VISIBLE;
    liquefy_input(&milton, &input);
    check(!liquefy_active(&milton), "hidden layer rejects the gesture");

    active->flags |= LayerFlags_VISIBLE;
    canvas.working_layer = hidden;
    milton.liquefy_all_layers = true;
    const u64 previous_revision = edited->content_revision;
    input.input_count = 1;
    liquefy_input(&milton, &input);
    check(liquefy_active(&milton), "all-layer drag can start with a hidden active layer");
    input.points[0] = input.points[1];
    liquefy_input(&milton, &input);

    Stroke* other_stroke = get(&other->strokes, 0);
    Stroke* hidden_stroke = get(&hidden->strokes, 0);
    check(other_stroke->num_points > 2 && other_stroke->points != points
          && edited->content_revision > previous_revision && hidden_stroke->points == points,
          "the same drag moves both visible layers and skips hidden artwork");
    check(liquefy_finish(&milton) && canvas.history.count == 2, "all layers share one history entry");
    v2l* all_active_points = edited->points;
    v2l* all_other_points = other_stroke->points;
    other->flags &= ~LayerFlags_VISIBLE;
    milton.liquefy_all_layers = false;
    check(selection_undo_op(&milton) && edited->points == pushed && other_stroke->points == points,
          "one undo restores both layers after a scope and visibility change");
    check(selection_redo_op(&milton) && edited->points == all_active_points
          && other_stroke->points == all_other_points && hidden_stroke->points == points,
          "one redo reapplies both layers");

    canvas.working_layer = active;
    v2l outline[] = {{origin, origin + 1000}, {origin + 1000, origin + 1000},
                     {origin + 1000, origin - 1000}, {origin, origin - 1000}};
    StrokeMask* boundary = stroke_mask_create(outline, 4);
    v2l hole[] = {{origin + 40, origin - 70}, {origin + 100, origin - 70},
                 {origin + 100, origin + 70}, {origin + 40, origin + 70}};
    StrokeMask* hole_shape = stroke_mask_create(hole, 4);
    StrokeMask* clip = stroke_mask_chain(hole_shape, true, boundary);
    StrokeMask* inside = stroke_mask_chain(hole_shape, false, boundary);
    push(&canvas.masks, boundary);
    push(&canvas.masks, hole_shape);
    push(&canvas.masks, clip);
    push(&canvas.masks, inside);

    Stroke fill = line;
    fill.id = 5;
    fill.flags = StrokeFlag_FILL;
    fill.mask = clip;
    fill.angles = nullptr;
    v2l fill_points[2];
    f32 fill_pressure[] = {1.0f, 1.0f};
    check(sel_fill_geometry(&milton, boundary->bounds, fill_points, &fill.brush.radius),
          "build backing capsule for a clipped fill");
    const i64 original_fill_radius = fill.brush.radius;
    fill.points = fill_points;
    fill.pressures = fill_pressure;
    fill.bounding_rect = bounding_box_for_stroke(&fill);
    push(&active->strokes, fill);
    get(&active->strokes, 0)->mask = clip;
    get(&active->strokes, 1)->mask = inside;
    get(&other->strokes, 0)->mask = clip;
    selection.region = selection.region_orig = boundary;
    Stroke* edited_fill = get(&active->strokes, 2);
    input.input_count = 2;
    input.points[0] = {0, 0};
    input.points[1] = {-4, 0};
    liquefy_input(&milton, &input);
    input.input_count = 1;
    input.points[0] = {-8, 0};
    liquefy_input(&milton, &input);

    StrokeMask* deformed = edited_fill->mask;
    check(deformed != clip && deformed->inverted && deformed->depth == clip->depth
          && deformed->parent != boundary && deformed->parent->count > 4
          && deformed->parent->bounds.left < origin,
          "Liquefy bends the closing edge and preserves chained inversion");
    check(edited_fill->points != fill_points && edited_fill->brush.radius > original_fill_radius,
          "fill capsule expands to cover the pushed mask boundary");
    check(edited->mask == deformed && get(&active->strokes, 1)->mask->shape == deformed->shape,
          "shared masks and complementary clips stay aligned");
    check(other_stroke->mask == clip && selection.region == boundary
          && boundary->count == 4 && boundary->bounds.left == origin,
          "shared masks on out-of-scope strokes and the selection do not change");
    check(selection.liquefy_masks.count == 3 && liquefy_finish(&milton) && canvas.history.count == 3,
          "only live mask versions are kept and committed together");
    check(selection_undo_op(&milton) && edited_fill->mask == clip && edited->mask == clip
          && edited_fill->points == fill_points && edited_fill->brush.radius == original_fill_radius,
          "undo restores the mask chain and the backing capsule");
    check(selection_redo_op(&milton) && edited_fill->mask == deformed && edited->mask == deformed,
          "redo restores the shared deformed mask");

    FILE* mask_file = tmpfile();
    bool round_trip = mask_file && write_stroke_masks_footer(&canvas, mask_file);
    if ( mask_file ) {
        rewind(mask_file);
        u32 magic = 0;
        round_trip = round_trip && fread(&magic, sizeof(magic), 1, mask_file) == 1
                     && magic == STROKE_MASK_CHAINS_FOOTER_MAGIC
                     && read_stroke_masks_footer(&canvas, mask_file, true);
        fclose(mask_file);
    }
    check(round_trip && edited_fill->mask->inverted && edited_fill->mask == edited->mask
          && edited_fill->mask->parent->count == deformed->parent->count
          && memcmp(edited_fill->mask->parent->points, deformed->parent->points,
                    (size_t)deformed->parent->count * sizeof(v2l)) == 0,
          "the existing mask file format round-trips the deformed chain");

    MiltonBindings bindings = {};
    set_default_bindings(&bindings);
    check(bindings.bindings[Action_MODE_LIQUEFY].bound_key == 'q', "Q is bound by default");
    selection_reset(&milton);
    release(&selection.undo);
    release(&selection.redo);
    release(&canvas.history);
    for ( i64 i = 0; i < canvas.masks.count; ++i ) { stroke_mask_free(canvas.masks.data[i]); }
    release(&canvas.masks);
    arena_free(&canvas.arena);
    fprintf(passed ? stdout : stderr, "Liquefy geometry, scope, history and shortcut: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_liquefy_preview()
{
    if ( !SDL_Init(SDL_INIT_VIDEO) ) { return false; }
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const i32 size = 64;
    SDL_Window* window = SDL_CreateWindow("Liquefy preview test", size, size,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    if ( !context || !gl::load() ) {
        if ( context ) { SDL_GL_DestroyContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }

    Milton milton = {};
    milton_init(&milton, size, size, 1, nullptr, MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&milton);
    RenderBackend* r = milton.renderer;
    bool passed = gpu_init(r, milton.view, &milton.gui->picker);
    if ( passed ) {
        gpu_resize(r, milton.view);
        gpu_update_canvas(r, milton.canvas, milton.view);
        r->tile_cache_unlimited = true;
        gpu_clip_strokes_and_update(&milton.root_arena, r, milton.view, milton.view->scale,
                                    milton.canvas->root_layer, &milton.working_stroke,
                                    0, 0, size, size, ClipFlags_TILE_SCENE);
        gpu_render(r, 0, 0, size, size);

        // Put a crisp color boundary in the last complete display image.
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                  r->tiles->display_history, 0);
        glScissor(0, 0, size, size);
        glClearColor(0, 0, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glScissor(0, 0, size / 2, size);
        glClearColor(1, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glScissor(0, 0, size, size);

        gpu_reset_render_flags(r, RenderBackendFlags_LIQUEFY_DRAG);
        gpu_queue_liquefy_preview(r, {32, 32}, {5, 0}, 24);
        gpu_render(r, 0, 0, size, size);
        passed = r->liquefy_preview_valid && r->liquefy_preview_dabs.count == 0;
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                  r->liquefy_preview_texture, 0);
        u8 pushed[4] = {}, outside[4] = {};
        glReadPixels(34, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pushed);
        glReadPixels(34, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, outside);
        passed = passed && pushed[0] > 240 && pushed[2] < 15 && outside[0] < 15 && outside[2] > 240;

        gpu_render(r, 0, 0, size, size);
        passed = passed && r->liquefy_preview_valid;
        // Cross one and two Vulkan dispatch boundaries with the same
        // overlapping motion on the scissored reference path.
        for (int n:{31,32,33,65}) {
            gpu_clear_liquefy_preview(r);
            for (int i=0;i<n;++i)
                gpu_queue_liquefy_preview(r,{32+i*0.25f,32},{0.25f,0},14);
            gpu_render(r,0,0,size,size);
            glBindFramebufferEXT(GL_FRAMEBUFFER,r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,
                                      r->liquefy_preview_texture,0);
            u8 pixels[size*size*4]{};
            glReadPixels(0,0,size,size,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
            // OpenGL resamples after every dab. Successive fractional
            // moves soften the step, so compare its midpoint rather than
            // assuming a hard edge survives 65 linear resamples.
            int edge=0;
            while (edge<size && pixels[(32*size+edge)*4]>=128) ++edge;
            printf("GL warp %d dabs, edge %d, expected %.2f\n",n,edge,32+n*0.25);
            passed=passed && fabs(edge-(32+n*0.25))<=2;
            for (int y=0;y<size;++y) for (int x=0;x<size;++x) {
                if (abs(y-32)<17 && x>=16) continue;
                auto* c=pixels+4*(y*size+x);
                passed=passed && c[0]==(x<32 ? 255 : 0) && c[2]==(x<32 ? 0 : 255);
            }
        }
        gpu_queue_liquefy_preview(r, {32, 32}, {5, 0}, 24);
        gpu_clear_liquefy_preview(r);
        passed = passed && !r->liquefy_preview_valid && r->liquefy_preview_dabs.count == 0;
        gpu_reset_render_flags(r, RenderBackendFlags_NONE);
        gpu_render(r, 0, 0, size, size);
        passed = passed && !r->liquefy_preview_valid && glGetError() == GL_NO_ERROR;

        if ( gpu_start_canvas_worker(r, window) ) {
            CanvasWorker* worker = r->canvas_worker;
            auto wait_for_exact = [&]() {
                const u32 start = SDL_GetTicks();
                do {
                    gpu_render(r, 0, 0, size, size);
                    if ( r->tiles->display_ready ) { return true; }
                    SDL_Delay(1);
                } while ( SDL_GetTicks() - start < 5000 );
                return false;
            };
            passed = wait_for_exact() && passed;
            const int before_drag = worker->requested_generation;
            SDL_SetAtomicInt(&worker->hold, 1);
            gpu_reset_render_flags(r, RenderBackendFlags_LIQUEFY_DRAG);
            gpu_queue_liquefy_preview(r, {32, 32}, {5, 0}, 24);
            milton.canvas->working_layer->alpha = 0.5f;
            gpu_render(r, 0, 0, size, size);
            passed = passed && r->liquefy_preview_valid && worker->requested_generation == before_drag;

            gpu_reset_render_flags(r, RenderBackendFlags_LIQUEFY_SETTLE | RenderBackendFlags_LOCAL_STROKE_HISTORY);
            gpu_render(r, 0, 0, size, size);
            passed = passed && r->liquefy_preview_valid && worker->requested_generation > before_drag
                     && !r->tiles->display_ready;
            SDL_SetAtomicInt(&worker->hold, 0);
            passed = wait_for_exact() && passed && !r->liquefy_preview_valid;

            // Queue two exact edits while the worker is blocked. A distant
            // bristle mark forces the native path that used to clear the view.
            auto* layer=milton.canvas->working_layer;
            layer->alpha=1;
            milton.current_mode=MiltonMode::LIQUEFY;
            milton.settings->liquefy_fast_preview=false;
            milton.liquefy_radius=12;
            milton.liquefy_strength=100;
            auto dot=[&](int x,bool bristle) {
                Stroke s{};
                s.brush=default_brush();
                s.brush.radius=(bristle ? 10 : 4)*milton.view->scale;
                s.brush.color={0,0,0,1};
                if (bristle) {
                    s.brush.shape=BrushShape_BRISTLE;
                    s.bristles=&DEFAULT_BRISTLES;
                }
                s.id=milton.canvas->stroke_id_count++;
                s.layer_id=layer->id;
                s.num_points=1;
                s.points=arena_alloc_array(&milton.canvas->arena,1,v2l);
                s.pressures=arena_alloc_array(&milton.canvas->arena,1,float);
                s.points[0]=raster_to_canvas(milton.view,{x,32});
                s.pressures[0]=1;
                s.bounding_rect=bounding_box_for_stroke(&s);
                push(&layer->strokes,s);
            };
            dot(12,true);
            dot(36,false);
            auto read=[&]() {
                std::vector<u8> pixels(size*size*4);
                glBindFramebufferEXT(GL_FRAMEBUFFER,r->fbo);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,r->helper_texture,0);
                glReadPixels(0,0,size,size,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
                return pixels;
            };
            auto wait=[&](SDL_AtomicInt* value,int goal) {
                auto deadline=SDL_GetTicks()+5000;
                while (SDL_GetAtomicInt(value)!=goal && SDL_GetTicks()<deadline) SDL_Delay(1);
                return SDL_GetAtomicInt(value)==goal;
            };
            passed=wait_for_exact() && passed;
            auto before=read();
            SDL_SetAtomicInt(&worker->hold,1);
            gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_EDIT | RenderBackendFlags_LOCAL_STROKE_HISTORY);
            MiltonInput input{};
            input.input_count=2;
            input.points[0]={36,32};
            input.points[1]={42,32};
            liquefy_input(&milton,&input);
            gpu_render(r,0,0,size,size);
            int first=worker->requested_generation;
            passed=wait(&worker->entered,first) && passed && read()==before && !r->tiles->display_ready;
            input.input_count=1;
            input.points[0]={48,32};
            liquefy_input(&milton,&input);
            gpu_render(r,0,0,size,size);
            int last=worker->requested_generation;
            passed=passed && last>first && read()==before && !r->liquefy_preview_valid;
            SDL_SetAtomicInt(&worker->hold_after_completion,1);
            SDL_SetAtomicInt(&worker->hold,0);
            passed=wait(&worker->entered,last) && passed && SDL_GetAtomicInt(&worker->completed)==first;
            gpu_render(r,0,0,size,size);
            auto during=read();
            const u8* preview=nullptr;
            passed=passed && !(during==before) && !gpu_preview_source(&milton,&preview);
            SDL_SetAtomicInt(&worker->hold,0);
            gpu_reset_render_flags(r,RenderBackendFlags_NONE);
            passed=liquefy_finish(&milton) && wait_for_exact() && passed;
            auto after=read();
            passed=passed && !(after==during) && worker->front_generation==last;
            for (int y=0;y<size;++y) {
                int row=y*size*4;
                passed=passed && !memcmp(before.data()+row,during.data()+row,24*4)
                    && !memcmp(before.data()+row,after.data()+row,24*4);
            }
            gpu_reset_render_flags(r,RenderBackendFlags_LOCAL_STROKE_HISTORY);
            passed=selection_undo_op(&milton) && wait_for_exact() && read()==before && passed;
            gpu_stop_canvas_worker(r);
        } else {
            passed = false;
        }
        // Only the final segment crosses the center. Verify that rebasing
        // page two keeps its endpoints and does not composite a second time.
        milton_reset_canvas_and_set_default(&milton);
        gpu_update_background(r,milton.view->background_color);
        auto* base=milton.canvas->working_layer;
        Stroke long_line{};
        long_line.id=milton.canvas->stroke_id_count++;
        long_line.layer_id=base->id;
        long_line.brush=default_brush();
        long_line.brush.radius=milton.view->scale*3;
        long_line.brush.alpha=.5f;
        long_line.brush.color={0,0,0,.5f};
        long_line.num_points=stroke_page_segments+2;
        std::vector<v2l> line_points(long_line.num_points,raster_to_canvas(milton.view,{8,32}));
        std::vector<float> line_pressures(long_line.num_points,1);
        line_points.back()=raster_to_canvas(milton.view,{56,32});
        long_line.points=line_points.data();
        long_line.pressures=line_pressures.data();
        long_line.bounding_rect=bounding_box_for_stroke(&long_line);
        layer::layer_push_stroke(base,long_line);
        std::vector<u8> pixels(size*size*4);
        if (!gpu_render_to_buffer(&milton,pixels.data(),1,0,0,size,size,1)
            || pixels[4*(32*size+32)]>=pixels[0] || glGetError()!=GL_NO_ERROR) {
            fprintf(stderr,"Extended GL stroke failed to cover second page\n");
            passed=false;
        }
        gpu_free_strokes(peek(&base->strokes),1,r);
        pop(&base->strokes);
        gpu_release_data(r);
    }
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    fprintf(passed ? stdout : stderr, "Liquefy raster preview, falloff and exact-frame handoff: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}
