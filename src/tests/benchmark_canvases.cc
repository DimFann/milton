// Standalone replay fixtures, generated with the editor's actual merge and save paths.
static bool generate_benchmark_canvases(bool extra_only=false)
{
    constexpr int w=1600,h=900;
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    EditorPresentation display;
    if (display.try_open(mlt::GraphicsBackend::OpenGL,w,h,SDL_WINDOW_HIDDEN)!=TXT_Count) return false;
    Milton m{};
    milton_init(&m,w,h,1,nullptr,MiltonInit_FOR_TEST);
    auto* view=m.view;
    if (!gpu_init(m.renderer,view,&m.gui->picker,true)) return false;
    auto reset_scene=[&](){
        milton_reset_canvas_and_set_default(&m);
        view->screen_size={w,h};
        view->zoom_center={800,450};
        view->pan_center={-120000000,235000000};
        view->angle=0;
        view->scale=16384;
        view->background_color={.044f,.065f,.13f};
    };
    PATH_CHAR path[MAX_PATH]{};
    auto save=[&](const PATH_CHAR* name){
        PATH_STRCPY(path,name);
        m.persist->mlt_file_path=path;
        auto bytes=milton_save(&m);
        fprintf(stdout,"Benchmark with %lld strokes, %llu bytes\n",
                (long long)layer::count_strokes(m.canvas->root_layer),(unsigned long long)bytes);
        return bytes && !(m.flags & MiltonStateFlags_LAST_SAVE_FAILED);
    };
    auto point=[&](double x,double y) {
        return raster_to_canvas(view,v2l{(i64)std::round(x),(i64)std::round(y)});
    };
    const v3f palette[]={{.08f,.31f,.52f},{.08f,.78f,.84f},{1,.66f,.32f},
                         {.97f,.26f,.39f},{.46f,.31f,.85f},{.98f,.94f,.74f}};
    auto mask=[&](int k,int x,int y,int rx,int ry){
        v2l polygon[96];
        for (int i=0;i<96;++i) {
            double a=i*6.283185307/96;
            double scale=1+.11*std::cos(5*a+k);
            polygon[i]=point(x+rx*scale*std::cos(a),y+ry*scale*std::sin(a));
        }
        auto* shape=stroke_mask_create(polygon,96);
        push(&m.canvas->masks,shape);
        return shape;
    };
    // Swept curves cross both tile boundaries and the stored viewport.
    auto ribbon=[&](int k,int x,int y,int span,int amplitude,int radius,float alpha,
                    u32 flags=0,StrokeMask* clip=nullptr,const mlt::SpeckleMap* tips=nullptr,bool rect=false){
        auto* layer=m.canvas->working_layer;
        Stroke s{};
        s.id=m.canvas->stroke_id_count++;
        s.layer_id=layer->id;
        s.mask=clip;
        s.bristles=tips;
        s.flags=flags;
        s.brush=default_brush();
        s.brush.radius=radius*view->scale;
        s.brush.alpha=alpha;
        s.brush.color=to_premultiplied(palette[k%6],alpha);
        s.brush.pressure_size=tips!=nullptr;
        if (tips) {
            s.brush.shape=BrushShape_BRISTLE;
            s.brush.shape_aspect=1;
        }
        s.brush.pressure_size_min=.14f;
        s.brush.hardness=3;
        if (rect) {
            s.brush.shape=BrushShape_RECTANGLE;
            s.brush.shape_aspect=.46f;
            s.brush.shape_angle=27.f;
            s.brush.shape_axis_x=std::cos(.4712389f);
            s.brush.shape_axis_y=std::sin(.4712389f);
        }
        int n=s.num_points=tips ? 56 : 24;
        s.points=arena_alloc_array(&m.canvas->arena,n,v2l);
        s.pressures=arena_alloc_array(&m.canvas->arena,n,f32);
        for (int j=0;j<n;++j) {
            double t=double(j)/(n-1);
            s.points[j]=point(x+span*(t-.5),y+amplitude*std::sin(5.4*t+.17*k)+.25*amplitude*std::sin(13*t));
            s.pressures[j]=float(.14+.85*std::sin(3.14159265*t));
        }
        s.bounding_rect=bounding_box_for_stroke(&s);
        layer::layer_push_stroke(layer,s);
    };
    auto bristles=[&](int count) {
        mlt::SpeckleMap layout{};
        layout.count=64;
        for (int i=0;i<64;++i) {
            double a=i*2.39996323, r=845*std::sqrt((i+.5)/64);
            layout.tips[i]={int(r*std::cos(a)),int(r*std::sin(a)),55+i%5*9,30,i*17%180};
        }
        auto* tips=canvas_speckle_map(m.canvas,layout);
        if (!tips) return false;
        for (int i=0;i<count;++i) {
            int x=120+i*173%1360,y=100+i*61%700;
            ribbon(i,x,y,245+i%9*31,30+i%6*13,24+i%8*4,.63f,
                   i%2 ? StrokeFlag_BRISTLE_ISOLATED : 0,nullptr,tips);
        }
        for (int i=0;i<12;++i) ribbon(i,800,60+i*70,1520,65,3,1,StrokeFlag_ERASER);
        return true;
    };
    auto masks=[&](){
        auto* outer=mask(0,800,450,1100,510);
        for (int i=0;i<48;++i) {
            int x=70+i*233%1460,y=70+i*109%760;
            auto* shape=mask(i,x,y,128,89);
            auto* clip=stroke_mask_chain(shape,false,outer);
            push(&m.canvas->masks,clip);
            ribbon(i,x,y,350,0,145,.62f,StrokeFlag_FILL,clip);
            ribbon(i+3,x,y,410,75,45,.85f,StrokeFlag_DISTANCE_TO_OPACITY,clip,nullptr,true);
            ribbon(i,x,y,340,60,6,1,StrokeFlag_ERASER,clip);
        }
    };
    auto effects=[&](int count){
        for (int i=0;i<count;++i) {
            if (i) milton_new_layer(&m);
            auto* layer=m.canvas->working_layer;
            layer->alpha=.62f+.06f*(i%6);
            int x=240+367*i%1120,y=110+173*i%680;
            auto* clip=mask(i,x,y,310,185);
            for (int j=0;j<6;++j)
                ribbon(i+j,x,y-85+34*j,760,55,38,.85f,StrokeFlag_DISTANCE_TO_OPACITY,clip,nullptr,j%2);
            ribbon(i,x,y,590,90,14,.97f,StrokeFlag_ERASER);
            for (int j=0;j<10;++j)
                ribbon(i+j,x,y,410,48,156+12*(i%5),.56f,StrokeFlag_BLUR |
                       (j==4 && i%3==0 ? StrokeFlag_SPECTRAL_BLUR : 0),j<7 ? clip : nullptr);
            ribbon(i,x,y,340,84,87,.45f,StrokeFlag_OPACITY_SMOOTH);
            if (i%4==0) {
                auto* fx=arena_alloc_elem(&m.canvas->arena,LayerEffect);
                *fx={};
                fx->type=LayerEffectType_BLUR;
                fx->enabled=true;
                fx->blur.original_scale=(i32)view->scale;
                fx->blur.kernel_size=3;
                layer->effects=fx;
            }
        }
    };
    auto merge_all=[&](){
        while (m.canvas->working_layer->prev)
            if (!layer_merge_down(&m)) return false;
        return true;
    };
    auto generate=[&](){
        reset_scene();
        for (int i=0;i<6;++i) {
            ribbon(i,800,110+i*132,1510,72,96,.75f,StrokeFlag_DISTANCE_TO_OPACITY,nullptr,nullptr,true);
            auto* s=peek(&m.canvas->working_layer->strokes);
            s->brush.pressure_size=true;
            s->brush.pressure_size_min=.025f;
            s->brush.hardness=2;
            for (int j=0;j<s->num_points;++j) s->pressures[j]=float(j)/(s->num_points-1);
        }
        if (!save(TO_PATH_STR("tests/benchmark/TEST_rect_pressure.mlt"))) return false;
        reset_scene();
        for (int i=0;i<64;++i) {
            if (i) milton_new_layer(&m);
            m.canvas->working_layer->alpha=.061f;
            ribbon(i%2,800,450,1360,0,145,.8f);
        }
        if (!save(TO_PATH_STR("tests/benchmark/TEST_opacity_layers.mlt")) || !merge_all()
            || !save(TO_PATH_STR("tests/benchmark/TEST_opacity_merged.mlt"))) return false;
        if (extra_only) return true;
        reset_scene();
        if (!bristles(480) || !save(TO_PATH_STR("tests/benchmark/TEST_bristles.mlt"))) return false;
        reset_scene();
        masks();
        if (!save(TO_PATH_STR("tests/benchmark/TEST_masks.mlt"))) return false;
        reset_scene();
        for (int i=0;i<256;++i) {
            milton_new_layer(&m);
            ribbon(i,170+i*197%1260,100+i*83%700,360,66,12,.54f);
            if (!layer_merge_down(&m) || m.canvas->working_layer->groups) return false;
        }
        if (!save(TO_PATH_STR("tests/benchmark/TEST_plain_merges.mlt"))) return false;
        reset_scene();
        effects(12);
        if (!save(TO_PATH_STR("tests/benchmark/TEST_effects_layers.mlt")) || !merge_all()
            || !save(TO_PATH_STR("tests/benchmark/TEST_effects_merged.mlt"))) return false;
        reset_scene();
        for (int i=0;i<30;++i) ribbon(i,800,30*i,1850,105,24,.9f);
        for (int i=0;i<144;++i)
            ribbon(i,800,450+i%5*20,1200,165,i<96 ? 108 : 260,.36f,StrokeFlag_BLUR);
        if (!save(TO_PATH_STR("tests/benchmark/TEST_blur.mlt"))) return false;
        reset_scene();
        effects(16);
        if (!merge_all()) return false;
        for (int i=0;i<16;++i) ribbon(i,800,450,1250,270,224,.6f,StrokeFlag_BLUR);
        milton_new_layer(&m);
        masks();
        m.canvas->working_layer->alpha=.57f;
        if (!merge_all()) return false;
        milton_new_layer(&m);
        if (!bristles(360)) return false;
        m.canvas->working_layer->alpha=.73f;
        if (!merge_all()) return false;
        for (int i=0;i<9;++i) ribbon(i,800,450,1650,360,48,.55f,StrokeFlag_BLUR);
        return save(TO_PATH_STR("tests/benchmark/TEST_nightmare.mlt"));
    };
    bool ok=generate();
    canvas_worker_release_renderer(m.renderer);
    arena_free(&m.root_arena);
    display.close();
    SDL_Quit();
    return ok;
}
