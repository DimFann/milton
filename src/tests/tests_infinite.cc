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
    // Start with the same defaults as a new document in the editor.
    bool passed = true;
    auto check = [&](bool value,const char* message) {
        if (!value) fprintf(stderr,"Infinite canvas FAILED: %s\n",message);
        passed &= value;
    };
    if (!SDL_GetHint("MILTON_INFINITE_CANVAS")) {
        check(canvas_infinite_enabled(&m) && !m.canvas->infinite,"lazy default on new drawings");
        m.settings->infinite_zoom_policy=ZoomBounded;
        check(!canvas_normalize_zoom(&m,512) && !m.canvas->infinite,"bounded preference");
        m.settings->infinite_zoom_policy=ZoomNewOnly;
        check(canvas_infinite_enabled(&m),"new drawings only");
        m.settings->infinite_zoom_policy=ZoomAskExisting;
    }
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
        v2l route[]={{-100,0},{0,0},{0,100}}, ink[]={{-80,1},{1,1},{1,80},{1,150}};
        f32 levels[]={1,1,1,1};
        eraser.brush.alpha=1;
        eraser.points=route;
        eraser.pressures=levels;
        eraser.num_points=3;
        paint.points=ink;
        paint.pressures=levels;
        paint.num_points=3;
        check(sel_frame_covered(world,&paint,&eraser,2),"two eraser capsules cover bend");
        paint.num_points=4;
        std::vector<u8> covered;
        check(!sel_frame_covered(world,&paint,&eraser,2,&covered) &&
              covered.size()==3 && covered[0] && covered[1] && !covered[2],"keep exposed end");
    }
    {
        // Evaluate every chord midpoint against the circle equation
        // with the large constant term cancelled at the 3-4-5 tangent.
        double worst=0;
        for (int level : {-4,-5,-7,-1000}) {
            InfiniteCanvas world;
            v2l center{-3,-4};
            f32 pressure=0.5f;
            Stroke st{};
            st.brush=default_brush();
            st.brush.radius=10;
            st.points=&center;
            st.pressures=&pressure;
            st.num_points=1;
            world.stroke(st,0,world.intern({{},level}));
            if (!st.large_dab) { check(false,"prepared circular boundary"); continue; }
            auto& edge=st.large_dab->polygon;
            double inv=std::ldexp(0.2,12*level);
            check(edge.size()>=4,"circle boundary chords");
            for (size_t i=1;i+2<edge.size();++i) {
                double x=(edge[i-1].x+edge[i].x)*0.5,y=(edge[i-1].y+edge[i].y)*0.5;
                double distance=(x*x+y*y)*inv+1.2*x+1.6*y;
                worst=max(worst,fabs(distance)/(sqrt(1+distance*inv)+1)/1024);
            }
        }
        check(worst<1./256,"circle chord error under 1/256 pixel");
        fprintf(stdout,"Maximum circle midpoint error %.7f px at 1024 units/px\n",worst);
        for (int start : {-30,0}) {
            InfiniteCanvas world;
            v2l path[]={{start,5},{start+60,10}};
            f32 pressure[]={0.5f,1};
            Stroke st{};
            st.brush=default_brush();
            st.brush.radius=10;
            st.points=path;
            st.pressures=pressure;
            st.num_points=2;
            world.stroke(st,0,world.intern({{},-7}));
            mlt::Stroke shape;
            check(framework_stroke(shape,st) && !shape.masks.empty() &&
                  !shape.masks.front().contains({0,-1}) &&
                  shape.masks.front().contains({0,1})==(start<=0),"tapered cap transition");
        }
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
    {
        auto before=std::make_shared<mlt::Scene>();
        before->layers.front().blur=64;
        auto after=std::make_shared<mlt::Scene>(*before);
        auto paint=std::make_shared<mlt::Stroke>();
        after->strokes.push_back(paint);
        mlt::Frame frame{};
        frame.width=frame.height=128;
        frame.source={before,0,before};
        frame.view.units_per_pixel=1;
        frame.view.anchor={64,64};
        frame.view.rotation=.25;
        frame.view.mirrored=true;
        paint->bounds={{4000,0},{4010,10}};
        check(PortableHistory::unaffected(frame,{after,1,after}),"retain disjoint filtered view");
        paint->bounds={{90,0},{100,10}};
        check(!PortableHistory::unaffected(frame,{after,1,after}),"blur reaches rotated view");
        frame.source={after,1,after};
        check(!PortableHistory::unaffected(frame,{before,2,before}),"invalidate old footprint");
    }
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
        stroke.mask=nullptr;
        world.stroke(stroke,target,0);
        stroke.brush.shape_axis_x=1;
        stroke.brush.shape_axis_y=0;
        stroke.brush.shape_aspect=1;
        stroke.brush.radius=10;
        stroke.brush.corner_radius=0.5f;
        line[0]={-8,-9};
        world.stroke(stroke,0,target);
        mlt::Stroke rounded;
        check(framework_stroke(rounded,stroke) && !rounded.masks.empty() &&
              rounded.masks.front().contains({-30,-40}) && !rounded.masks.front().contains({30,40}),
              "rounded corner at 3-4-5 tangent");
        world.stroke(stroke,target,0);
        stroke.brush.shape=BrushShape_ROUND;
        stroke.brush.color={1,0,0,1};
        stroke.brush.hardness=1;
        stroke.flags=StrokeFlag_DISTANCE_TO_OPACITY;
        line[0]={5,0};
        world.stroke(stroke,0,target);
        auto& feather=local_dab_geometry(stroke,local);
        check(fabs(feather.brush.color.a-0.35608574)<0.00001 &&
              feather.brush.color.r==feather.brush.color.a,"soft midpoint retains opacity");
        world.stroke(stroke,target,0);
        mlt::SpeckleMap tips{2,{{0,0,500,250,0},{400,0,100}}};
        stroke.bristles=&tips;
        stroke.flags=StrokeFlag_BRISTLE_ISOLATED;
        world.stroke(stroke,0,target);
        auto& strand=local_dab_geometry(stroke,local);
        check(!strand.bristles && strand.mask && strand.mask->inverted,
              "elliptical isolated bristle tangent");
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
    {
        InfiniteCanvas world;
        u32 target=world.intern({{},-1000});
        v2l vertices[]={{-10,-20},{10,20},{-10,20}};
        auto* mask=stroke_mask_create(vertices,3);
        world.mask(*mask,0,target);
        mlt::Mask projected;
        if (auto* clip=mask->render_clip)
            for (int i=0;i<clip->count;++i) projected.points.push_back({clip->points[i].x,clip->points[i].y});
        check(mask->render_clip && projected.contains({100,250}) && !projected.contains({100,150}),
              "distant diagonal retains its slope");
        world.mask(*mask,target,0);
        check(!mask->render_clip && !memcmp(mask->points,vertices,sizeof(vertices)),
              "mask source vertices survive clipping");
        stroke_mask_free(mask);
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
    {
        InfiniteCanvas world;
        FrameIndex index;
        auto list=std::make_unique<StrokeList>();
        list->arena=&m.canvas->arena;
        const int count=4096,samples=128;
        std::vector<v2l> dense(count*samples);
        std::vector<f32> pressures(samples,1);
        for (int i=0;i<count;++i) {
            Stroke st{};
            st.brush=default_brush();
            st.brush.radius=1;
            st.num_points=samples;
            st.pressures=pressures.data();
            st.points=dense.data()+i*samples;
            for (int j=0;j<samples;++j) st.points[j]={i64(i)*123+j,-i64(i)*457+j};
            push(list.get(),st);
        }
        auto a=world.intern({{},6}), b=world.intern({{},7});
        auto project=[&](u32 from,u32 to) {
            ++world.pass;
            auto start=SDL_GetTicksNS();
            index.project(world,*list,from,to);
            return (SDL_GetTicksNS()-start)*1e-6;
        };
        double cold=project(0,a),warm=project(a,b);
        check(index.skipped==count,"collapsed blocks skip projection");
        auto region=[](i64 i) {
            Rect box{};
            box.left=box.right=i*123;
            box.top=box.bottom=-i*457;
            return box;
        };
        auto hits=index.query(world,0,{region(4012),region(8),region(8)});
        check(hits==std::vector<i64>{8,4012},"disjoint world query ordered without duplicates");
        auto query_start=SDL_GetTicksNS();
        for (int i=0;i<1000;++i) hits=index.query(world,0,{region(i),region(count-1-i)});
        double query_ms=(SDL_GetTicksNS()-query_start)*1e-6;
        size_t spatial=index.always.capacity()*sizeof(i64);
        for (auto& pair:index.trees)
            spatial+=pair.second.nodes.capacity()*sizeof(FrameIndex::Node)+
                     pair.second.entries.capacity()*sizeof(FrameIndex::Entry);
        fprintf(stdout,"1000 two-region queries %.2f ms, spatial buffers %zu bytes\n",query_ms,spatial);
        auto bytes=index.blocks.capacity()*sizeof(FrameIndex::Block)+index.buffers.capacity()*sizeof(void*);
        fprintf(stdout,"Dense %d strokes x %d samples cold %.2f ms warm %.2f ms, index %zu bytes, frame %zu bytes, source %zu bytes plus samples and ranges\n",
                count,samples,cold,warm,bytes,sizeof(InfiniteCanvas::Frame),sizeof(InfiniteCanvas::Source));
        // Repeat the same transition without the index for a warm baseline.
        ++world.pass;
        auto start=SDL_GetTicksNS();
        StrokeIterator it{};
        for (auto* st=stroke_iter_init(list.get(),&it);st;st=stroke_iter_next(&it))
            world.stroke(*st,b,a);
        double direct=(SDL_GetTicksNS()-start)*1e-6;
        fprintf(stdout,"Dense direct return %.2f ms\n",direct);
        pop(list.get());
        project(a,0);
        check(!index.skipped && get(list.get(),count-2)->points[57].x==(count-2)*123+57,
              "edit rebuilds world index and restores hidden samples");
        // Place each block on its own grid. The origins differ by
        // hundreds of orders of magnitude but share one overview pixel.
        for (int i=0;i<count-1;++i) {
            auto* stroke=get(list.get(),i);
            auto& src=world.sources.at(stroke->points);
            int power=-8*(i/64+1);
            InfiniteCanvas::Frame grid{};
            grid.origin.x.add(power,1);
            grid.origin.y.add(power,-1);
            grid.level=power-2;
            src.frame=world.intern(grid);
        }
        index.pass=0;
        cold=project(0,a);
        warm=project(a,b);
        check(index.skipped==count-1 && get(list.get(),3000)->points[0]==v2l{},
              "separated frame blocks collapse to the overview");
        fprintf(stdout,"Separated %zu grids cold %.2f ms warm %.2f ms\n",
                world.frames.size()-3,cold,warm);
    }
    m.view->angle = 0.73f;
    m.view->flipped = true;
    m.view->pan_center = {55,-67};
    add(-36);
    milton_save(&m);
    milton_load(&m,false,false);
    check(m.canvas->loaded_drawing && !m.canvas->infinite,"opening keeps the original format");
    if (!SDL_GetHint("MILTON_INFINITE_CANVAS")) {
        m.settings->infinite_zoom_policy=ZoomNewOnly;
        check(!canvas_infinite_enabled(&m),"existing file stays bounded with new-only policy");
        m.settings->infinite_zoom_policy=ZoomAskExisting;
    }
    // Headless execution takes the safe default at the upgrade prompt.
    auto start=*m.view;
    check(canvas_normalize_zoom(&m,2048) && !m.canvas->infinite_disabled && !m.canvas->infinite,
          "ordinary zoom needs no upgrade");
    check(!canvas_normalize_zoom(&m,512) && m.canvas->infinite_disabled && !m.canvas->infinite,
          "declining a zoom upgrade keeps the canvas bounded");
    m.canvas->infinite_disabled=false;
    m.view->pan_center={i64(1)<<36,0};
    milton_resize_and_pan(&m,{0,0},m.view->screen_size);
    check(!m.canvas->infinite_disabled,"resizing alone never prompts");
    milton_resize_and_pan(&m,{1,0},m.view->screen_size);
    check(m.canvas->infinite_disabled && !m.canvas->infinite,"long pans respect refusal");
    milton_save(&m);
    check(!persist_path_exists(backup) && ExistingDrawing(path).version<MLT_VERSION_FRAMES,
          "declining keeps the original layout on save");
    m.canvas->infinite_disabled=false;
    m.settings->infinite_zoom_policy=ZoomAlways;
    *m.view=start;
    check(milton_bookmark_add(&m),"first bookmark");
    check(canvas_normalize_zoom(&m,512) && m.view->scale==2097152,"zoom in");
    check(milton_bookmark_add(&m),"detail bookmark");
    add(14);
    m.canvas->perspective.initialized=true;
    m.canvas->perspective.points[0]={21,39};
    m.canvas->perspective.five_point_radius={151,73};
    PerspectiveGuide guide{};
    guide.state=m.canvas->perspective;
    push(&m.canvas->perspective_guides,guide);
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
        const int id = m.canvas->working_layer->id;
        m.canvas->animation = new AnimationTimeline;
        m.canvas->animation->keys[id] = {{4,9,true}};
        milton_save(&m);
        milton_load(&m,false);
        check(m.canvas->infinite && m.canvas->animation && m.canvas->animation->keys[id].size()==1 &&
              m.canvas->animation->keys[id][0].end==9,"animation and infinite canvas origins coexist");
        persist_remove_file(TO_PATH_STR("TEST_infinite_frames.pre-animation.mlt"));
    }
    m.settings->infinite_zoom_policy=ZoomBounded;
    check(canvas_infinite_enabled(&m),"existing frames survive bounded preference");
    m.settings->infinite_zoom_policy=ZoomAskExisting;
    if (passed) {
        check(m.canvas->infinite->frames.size()==3,"unreferenced frame pruning");
        FlightPathKeyframe sample{};
        check(milton_flight_path_sample(&m,1,&sample) && sample.transient
            && sample.scale==65536 && sample.center==v2l{} && sample.angle==0.25f,"flight midpoint");
        milton_flight_path_apply(&m,sample);
        check(milton_bookmark_go(&m,1),"restore detail");
        check(m.canvas->perspective.points[0]==v2l{21,39} &&
              m.canvas->perspective.five_point_radius==v2l{151,73} &&
              m.canvas->perspective_guides.count==1 &&
              m.canvas->perspective_guides[0].state.points[0]==v2l{21,39},"exact perspective guide restore");
        m.flight_video->saved_view=*m.view;
        m.flight_video->saved_frame=canvas_frame(m.canvas);
        m.flight_video->active=true;
        check(milton_bookmark_go(&m,0),"leave video origin");
        milton_flight_video_cancel(&m);
        check(canvas_frame(m.canvas)==m.flight_video->saved_frame &&
              m.view->pan_center==m.flight_video->saved_view.pan_center,"cancel restores frame and camera");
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
        InfiniteCanvas::Transform transform(world->frames[world->current],before[0],0,0,2,3,0,-1,1,0,1);
        world->commit_transform(st->points,before,after,2,1,1,transform);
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
        // Only the first segment is covered. The surviving end must still
        // contain the fine unit that disappears in the overview.
        check(canvas_enter_frame(&m,world.intern({{},999})),"trim source");
        add(0);
        auto* path=get(&layer->strokes,1);
        path->mask=nullptr;
        path->num_points=3;
        path->points=arena_alloc_array(&m.canvas->arena,3,v2l);
        path->pressures=arena_alloc_array(&m.canvas->arena,3,f32);
        path->points[0]={0,0};
        path->points[1]={11,17};
        path->points[2]={(i64(1)<<57)+19,0};
        for (int i=0;i<3;++i) path->pressures[i]=1;
        list_refresh_bounds(layer);
        check(canvas_enter_frame(&m,world.intern({{},1000})),"trim overview");
        add(0);
        auto* cutter=get(&layer->strokes,2);
        cutter->mask=nullptr;
        cutter->flags=StrokeFlag_ERASER;
        cutter->brush.radius=i64(1)<<44;
        cutter->brush.alpha=1;
        cutter->bounding_rect=bounding_box_for_stroke(cutter);
        list_refresh_bounds(layer);
        g_opt.scope=OptScope_CANVAS;
        g_opt.phase=2;
        for (int i=0;i<100 && g_opt.phase==2;++i) opt_step(&m);
        check(g_opt.phase==3 && g_opt.cut_strokes==1 && layer->strokes.count==3,
              "projected optimizer trims a covered prefix");
        opt_free(&g_opt);
        check(canvas_enter_frame(&m,world.intern({{},999})),"return to trim source");
        auto* kept=get(&layer->strokes,1);
        check(kept->num_points==2 && kept->points[0]==v2l{11,17} &&
              kept->points[1].x==(i64(1)<<57)+19,"trim preserves exact original samples");
    }
    if (passed) {
        milton_reset_canvas_and_set_default(&m);
        m.canvas->infinite_requested=true;
        add(90);
        auto* layer=m.canvas->working_layer;
        get(&layer->strokes,0)->mask=nullptr;
        m.view->pan_center={};
        check(canvas_normalize_zoom(&m,4194304),"coarse liquefy view");
        LiquefyIndex edits;
        std::vector<LiquefySample> samples;
        m.selection->liquefy_layer_id=layer->id;
        check(liquefy_batch(&m,layer,{{{0,0},10,0}},120,edits,samples) && liquefy_finish(&m),
              "coarse liquefy drag");
        check(canvas_enter_frame(&m,0),"return after coarse drag");
        auto* ink=get(&layer->strokes,0);
        check(ink->points[0]==v2l{41050,23} && ink->points[1]==v2l{41051,-18},
              "liquefy keeps subpixel offsets");
        check(selection_undo_op(&m) && ink->points[0]==v2l{90,23},"undo liquefy in source frame");
    }
    if (passed) {
        milton_reset_canvas_and_set_default(&m);
        m.canvas->infinite_requested=true;
        m.view->pan_center={};
        add(-200*4096+11);
        auto* layer=m.canvas->working_layer;
        auto* ink=get(&layer->strokes,0);
        ink->mask=nullptr;
        ink->points[1]={200*4096+11,23};
        list_refresh_bounds(layer);
        check(canvas_normalize_zoom(&m,4194304),"overview before inserting samples");
        LiquefyIndex edits;
        std::vector<LiquefySample> samples;
        m.selection->liquefy_layer_id=layer->id;
        check(liquefy_batch(&m,layer,{{{0,0},0,10},{{0,0},0,4}},120,edits,samples) && liquefy_finish(&m),
              "multi-dab coarse drag");
        std::vector<v2l> display(ink->points,ink->points+ink->num_points);
        check(display.size()>2 && canvas_enter_frame(&m,0),"insert samples in coarse view");
        for (int i=0;i<ink->num_points;++i)
            check(ink->points[i]==v2l{display[i].x*4096+11,display[i].y*4096+23},"interpolate hidden offsets");
        check(selection_undo_op(&m) && ink->num_points==2 && ink->points[1].x==200*4096+11,
              "undo inserted samples");
        check(selection_redo_op(&m) && ink->num_points==int(display.size()),"redo inserted samples");
    }
    for (bool loop : {false,true}) {
        milton_reset_canvas_and_set_default(&m);
        m.canvas->infinite_requested=true;
        m.view->pan_center={};
        add(0);
        auto* layer=m.canvas->working_layer;
        auto* line=get(&layer->strokes,0);
        line->mask=nullptr;
        line->brush.alpha=.5f;
        line->num_points=4;
        line->points=arena_alloc_array(&m.canvas->arena,4,v2l);
        line->pressures=arena_alloc_array(&m.canvas->arena,4,f32);
        i64 outer=(i64(1)<<57)+19, inner=(i64(1)<<54)+11;
        int j=0;
        for (auto x : {-outer,-inner,inner,loop ? -outer : outer}) {
            line->points[j]={x,17};
            line->pressures[j++]=1;
        }
        list_refresh_bounds(layer);
        check(canvas_normalize_zoom(&m,4194304),"overview before interior cut");
        add(0);
        auto* cutter=get(&layer->strokes,1);
        cutter->mask=nullptr;
        cutter->flags=StrokeFlag_ERASER;
        cutter->brush.radius=i64(1)<<44;
        cutter->brush.alpha=1;
        list_refresh_bounds(layer);
        g_opt.scope=OptScope_CANVAS;
        g_opt.phase=2;
        for (int i=0;i<100 && g_opt.phase==2;++i) opt_step(&m);
        check(g_opt.phase==3 && layer->strokes.count==(loop ? 2 : 3),"only split disjoint paint");
        opt_free(&g_opt);
        check(canvas_enter_frame(&m,0),"return from interior cut");
        if (!loop && layer->strokes.count==3)
            check(get(&layer->strokes,0)->points[1].x==-inner &&
                  get(&layer->strokes,1)->points[0].x==inner,"cut keeps native endpoints");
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
