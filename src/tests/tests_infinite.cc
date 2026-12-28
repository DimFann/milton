// SPDX-License-Identifier: GPL-3.0-or-later
struct InfiniteDabFixture {
    InfiniteCanvas world;
    v2l point{-3,-4};
    float pressure = 1;
    Stroke stroke{};

    InfiniteDabFixture() {
        stroke.points = &point;
        stroke.pressures = &pressure;
        stroke.num_points = 1;
        stroke.brush = default_brush();
        stroke.brush.radius = 5;
        stroke.brush.color = {1,0,0,1};
        world.stroke(stroke,0,world.intern({{},-1000}));
    }

    static bool valid(const u8* pixels, bool inverted) {
        int wrong = 0;
        for (int y=0; y<128; ++y) for (int x=0; x<128; ++x) {
            int distance = 3*(x-64)+4*(y-64);
            if (abs(distance)<10) continue;
            int row = inverted ? 127-y : y;
            if ((pixels[4*(row*128+x)]>127)!=(distance<0)) ++wrong;
        }
        if (wrong) fprintf(stderr,"Large dab mismatch at %d samples\n",wrong);
        return wrong==0;
    }
};

static bool test_infinite_document()
{
    init_localization();
    Milton m{};
    milton_init(&m,320,320,1,nullptr,MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&m);
    PATH_CHAR path[] = TO_PATH_STR("TEST_infinite_frames.mlt");
    m.persist->mlt_file_path = path;
    PATH_CHAR backup[] = TO_PATH_STR("TEST_infinite_frames.pre-frames.mlt");
    persist_remove_file(backup);
    m.canvas->infinite_requested = true;
    bool passed = true;
    auto check = [&](bool value,const char* message) {
        if (!value) fprintf(stderr,"Infinite canvas FAILED: %s\n",message);
        passed &= value;
    };
    {
        InfiniteCanvas world;
        u32 fine = world.intern({{},-1000});
        v2l tiny{1,0}, center{};
        f32 pressure = 1;
        Stroke paint{}, eraser{};
        paint.points = &tiny;
        paint.num_points = 1;
        paint.pressures = &pressure;
        paint.brush = default_brush();
        paint.brush.radius = 1;
        eraser = paint;
        eraser.points = &center;
        eraser.flags = StrokeFlag_ERASER;
        eraser.brush.radius = 10;
        eraser.brush.alpha = 1;
        world.stroke(paint,fine,0);
        check(sel_frame_covered(world,&paint,&eraser,2),"coarse eraser covers fine paint");
        center.x = -10;
        check(!sel_frame_covered(world,&paint,&eraser,0),"subpixel protrusion survives cleanup");
        center.x = 0;
        eraser.brush.alpha = 0.9999f;
        check(!sel_frame_covered(world,&paint,&eraser,2),"translucent eraser keeps source");
    }
    auto add = [&](i64 offset) {
        Stroke st{};
        st.id = m.canvas->stroke_id_count++;
        st.layer_id = m.canvas->working_layer->id;
        st.brush = default_brush();
        st.brush.radius = 71;
        st.num_points = 2;
        st.points = arena_alloc_array(&m.canvas->arena,2,v2l);
        st.points[0] = {offset,23};
        st.points[1] = {offset+1,-18};
        st.pressures = arena_alloc_array(&m.canvas->arena,2,f32);
        st.pressures[0] = 0.5f;
        st.pressures[1] = 1;
        v2l triangle[] = {{0,0},{3,8},{10,1}};
        st.mask = stroke_mask_create(triangle,3);
        push(&m.canvas->masks,st.mask);
        st.bounding_rect = bounding_box_for_stroke(&st);
        layer::layer_push_stroke(m.canvas->working_layer,st);
        push(&m.canvas->history, HistoryElement{HistoryElement_STROKE_ADD,st.layer_id});
    };
    // A long capsule grazes the origin. Its two endpoints are thousands
    // of scale levels outside the view, yet the middle crosses this tile.
    {
        InfiniteCanvas world;
        v2l line[]={{-30,-5},{30,-5}};
        f32 pressure[]={1,1};
        Stroke stroke{};
        stroke.brush=default_brush();
        stroke.brush.radius=5;
        stroke.points=line;
        stroke.pressures=pressure;
        stroke.num_points=2;
        auto target = world.intern({{},-1000});
        world.stroke(stroke,0,target);
        Stroke local{};
        auto& prepared=local_dab_geometry(stroke,local);
        mlt::Stroke shape;
        check(prepared.mask && framework_stroke(shape,prepared) &&
              shape.masks.front().contains({0,-100}) && !shape.masks.front().contains({0,100}),
              "interior of distant capsule");
        world.stroke(stroke,target,0);
        line[0]={0,-5};
        stroke.num_points=1;
        stroke.brush.shape=BrushShape_RECTANGLE;
        stroke.brush.shape_axis_x=0;
        stroke.brush.shape_axis_y=1;
        stroke.brush.shape_aspect=0.5f;
        world.stroke(stroke,0,target);
        mlt::Stroke box;
        check(framework_stroke(box,stroke) && !box.masks.empty() && box.masks.front().contains({0,-100})
            && !box.masks.front().contains({0,100}),"rotated rectangle");
        world.stroke(stroke,target,0);
        v2l clip[] = {{0,-400},{400,-400},{400,400},{0,400}};
        stroke.mask = stroke_mask_create(clip,4);
        world.stroke(stroke,0,target);
        mlt::Stroke clipped;
        check(framework_stroke(clipped,stroke) && clipped.masks.size()==2 &&
              clipped.masks[1].contains({100,-100}) && !clipped.masks[1].contains({-100,-100}) &&
              !stroke.mask->parent,"local tip intersects original mask");
        stroke_mask_free(stroke.mask);
    }
    {
        InfiniteCanvas world;
        auto coarse=world.intern({{},4});
        std::vector<v2l> points(32768);
        for (int i=0; i<int(points.size()); ++i) points[i]={i-15709,128-i};
        auto original=points;
        i64 radius=4;
        world.project(points.data(),int(points.size()),radius,0,coarse);
        auto start=SDL_GetTicksNS();
        for (int pass=0; pass<16; ++pass) {
            world.project(points.data(),int(points.size()),radius,coarse,0);
            check(!memcmp(points.data(),original.data(),sizeof(v2l)*points.size()),"range recovery");
            world.project(points.data(),int(points.size()),radius,0,coarse);
        }
        double indexed=(SDL_GetTicksNS()-start)*1e-6/16;
        start=SDL_GetTicksNS();
        std::vector<v2l> reference;
        for (auto p : original) reference.push_back(InfiniteCanvas::convert(p,world.frames[0],world.frames[coarse]));
        check(!memcmp(points.data(),reference.data(),sizeof(v2l)*points.size()),"indexed projection");
        fprintf(stdout,"32768 collapsed samples, direct %.2f ms, indexed round trip %.2f ms\n",
                (SDL_GetTicksNS()-start)*1e-6,indexed);
    }
    // A fractional origin remains after reversing a wheel step around a
    // different cursor position. Compare the fast projection with sparse
    // subtraction, including small differences beyond double precision.
    for (int gap : {-4,-3,-2,-1,0,1,2,3,4,5,6,1000}) {
        InfiniteCanvas::Frame a{}, b{};
        a.level=gap;
        i64 center=(i64(1)<<57)+37;
        b.origin=a.at({center,-center});
        b.origin.x.add(-1,127);
        b.origin.y.add(-1,-2048);
        InfiniteCanvas::Projection projection(a,b);
        check(projection.ready,"adjacent grid projection available");
        for (i64 d : {i64(-12345),i64(-1),i64(0),i64(1),i64(2903),INT64_MAX/2}) {
            v2l point{center+d,-center-d};
            check(projection.apply(point)==InfiniteCanvas::convert(point,a,b),
                  "fast projection matches exact origin subtraction");
        }
    }
    m.view->angle = 0.73f;
    m.view->flipped = true;
    m.view->pan_center = {55,-67};
    add(-36);
    milton_save(&m);
    check(milton_bookmark_add(&m),"first bookmark");
    check(canvas_normalize_zoom(&m,512) && m.view->scale==2097152,"zoom in");
    check(milton_bookmark_add(&m),"detail bookmark");
    add(14);
    push(&m.canvas->flight_path, FlightPathKeyframe{0,{55,-67},1024,0,0,0,0,0});
    push(&m.canvas->flight_path, FlightPathKeyframe{2,{},1024,0.5f,1,0,0,canvas_frame(m.canvas)});
    check(canvas_normalize_zoom(&m,4194304),"zoom out");
    auto* reduced = get(&m.canvas->working_layer->strokes,1);
    check(reduced->points[0]==reduced->points[1],"subpixel collapse");
    u64 baseline = milton_save(&m);
    check(persist_path_exists(backup),"original drawing backed up");
    u32 previous = canvas_frame(m.canvas);
    for (i32 i=1; i<=128; ++i)
        check(canvas_enter_frame(&m,m.canvas->infinite->intern({{},-i})),"visit empty level");
    check(canvas_enter_frame(&m,previous),"restore current frame");
    u64 bytes = milton_save(&m);
    check(bytes==baseline,"visiting empty levels does not increase file size");
    fprintf(stdout,"Two strokes with masks, two bookmarks and flight path: %llu bytes\n",(unsigned long long)bytes);
    check(!(m.flags & MiltonStateFlags_LAST_SAVE_FAILED),"save");
    milton_load(&m,false);
    check(m.canvas->infinite && m.canvas->working_layer->strokes.count==2,"reopen");
    if (passed) {
        check(m.canvas->infinite->frames.size()==3,"unreferenced frame pruning");
        FlightPathKeyframe sample{};
        check(milton_flight_path_sample(&m,1,&sample) && sample.transient
            && sample.scale==65536 && sample.center==v2l{} && sample.angle==0.25f,"flight midpoint");
        milton_flight_path_apply(&m,sample);
        check(milton_bookmark_go(&m,1),"restore detail");
        auto* detail = get(&m.canvas->working_layer->strokes,1);
        check(detail->points[1]==v2l{15,-18} && detail->brush.radius==71
            && detail->pressures[0]==0.5f && detail->mask && detail->mask->points[1]==v2l{3,8},
            "exact points, brush and mask");
        detail->points[1].x += 9;
        check(milton_bookmark_go(&m,0) && get(&m.canvas->working_layer->strokes,0)->points[0].x==-36,
            "original frame");
        check(milton_bookmark_go(&m,1) && detail->points[1].x==24,"edited detail survives");
    }
    if (passed) {
        auto* layer = m.canvas->working_layer;
        auto stroke = pop(&layer->strokes);
        push(&m.canvas->stroke_graveyard,stroke);
        check(milton_bookmark_go(&m,0),"zoom while undone");
        auto redo = pop(&m.canvas->stroke_graveyard);
        push(&layer->strokes,redo);
        check(milton_bookmark_go(&m,1) && get(&layer->strokes,1)->points[1].x==24,"redo geometry");
        auto* file = tmpfile();
        if (file) {
            u32 bad[] = {1,0,0,1,0,2048};
            fwrite(bad,sizeof(bad),1,file);
            rewind(file);
            CanvasState rejected{};
            check(!read_frames(file,&rejected) && !rejected.infinite,"invalid digit");
            fclose(file);
        } else check(false,"temporary file");
    }
    if (passed) {
        const u64 start = SDL_GetTicksNS();
        auto id = canvas_frame(m.canvas);
        auto* st = get(&m.canvas->working_layer->strokes,1);
        for (int i=0; i<100; ++i) {
            check(milton_bookmark_go(&m,0) && milton_bookmark_go(&m,1),"round trip");
        }
        check(canvas_frame(m.canvas)==id && st->points[1]==v2l{24,-18},"zero drift");
        fprintf(stdout,"200 frame changes in %.2f ms, %zu origins\n",
                (SDL_GetTicksNS()-start)*1e-6,m.canvas->infinite->frames.size());
    }
    if (passed) {
        check(milton_bookmark_go(&m,0),"coarse edit");
        auto* st = get(&m.canvas->working_layer->strokes,1);
        SelOp op{};
        op.kind = SelOp_TRANSFORM;
        op.layer_id = st->layer_id;
        op.n = 1;
        op.items = (SelOpItem*)calloc(1,sizeof(SelOpItem));
        auto& item = op.items[0];
        item.index = 1;
        item.num_points = 2;
        item.old_radius = item.new_radius = st->brush.radius;
        item.old_mask = item.new_mask = st->mask;
        auto* before = item.old_pts = (v2l*)calloc(2,sizeof(v2l));
        auto* after = item.new_pts = (v2l*)calloc(2,sizeof(v2l));
        for (int i=0; i<2; ++i) {
            before[i]=st->points[i];
            after[i]=st->points[i]=before[i]+v2l{2,3};
        }
        auto* world = m.canvas->infinite;
        world->commit_transform(st->points,before,after,2,1,1,0,-1,1,0,1);
        sel_push_op(&m,op);
        check(milton_bookmark_go(&m,1) && st->points[0]==v2l{8192-23,12288+14}
              && st->points[1]==v2l{8192+18,12288+24} && st->brush.radius==71,
              "coarse rotation and translation preserve fine points");
        check(milton_bookmark_go(&m,0),"coarse undo");
        check(selection_undo_op(&m),"undo coarse transform");
        check(milton_bookmark_go(&m,1) && st->points[1]==v2l{24,-18},"recover fine geometry on undo");
    }
    if (passed) {
        milton_go_home(&m);
        m.view->scale = 1<<21;
        const u64 start = SDL_GetTicksNS();
        for (int i=0; i<512; ++i) milton_resize_and_pan(&m,{1024,0},m.view->screen_size);
        for (int i=0; i<512; ++i) milton_resize_and_pan(&m,{-1024,0},m.view->screen_size);
        auto& world = *m.canvas->infinite;
        auto pos = world.frames[world.current].at({m.view->pan_center.x,m.view->pan_center.y});
        check(pos==mlt::experimental::Position{},"long pan zero drift");
        fprintf(stdout,"1024 pans in %.2f ms, %zu frames, %zu sample buffers\n",
                (SDL_GetTicksNS()-start)*1e-6,world.frames.size(),world.sources.size());
    }
    if (passed) {
        auto& world = *m.canvas->infinite;
        check(canvas_enter_frame(&m,world.intern({{},1000})),"optimizer overview");
        add(0);
        Layer* layer = m.canvas->working_layer;
        auto* e = get(&layer->strokes,2);
        e->mask = nullptr;
        e->flags = StrokeFlag_ERASER;
        e->brush.radius = i64(1)<<50;
        e->brush.alpha = 1;
        e->bounding_rect = bounding_box_for_stroke(e);
        list_refresh_bounds(layer);
        g_opt.scope = OptScope_CANVAS;
        g_opt.phase = 2;
        for (int i=0; i<100 && g_opt.phase==2; ++i) opt_step(&m);
        check(g_opt.phase==3 && g_opt.removed_strokes==2 && layer->strokes.count==1,
              "optimize covered paint across frames");
        opt_free(&g_opt);
    }
    milton_reset_canvas(&m);
#if MILTON_SAVE_ASYNC
    milton_kill_save_thread(&m);
#endif
    persist_remove_file(backup);
    persist_remove_file(path);
    arena_free(&m.root_arena);
    return passed;
}
