// SPDX-License-Identifier: GPL-3.0-or-later

// Exercise the actual upgrade path on an isolated copy. Never replace an
// existing destination. Capture exports separately with --capture-parity.
static bool test_compact_copy(const char* source,const char* dest,bool clean)
{
    auto convert=[](const char* text,PATH_CHAR* path) {
#if defined(_WIN32)
        return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,path,MAX_PATH)>0;
#else
        if (strlen(text)>=MAX_PATH) return false;
        strcpy(path,text);
        return true;
#endif
    };
    PATH_CHAR input[MAX_PATH]{},output[MAX_PATH]{};
    if (!convert(source,input) || !convert(dest,output) || persist_path_exists(output)
        || !persist_copy_file(input,output) || !persist_files_equal(input,output)) return false;

    init_localization();
    Milton m{};
    FILE* file=platform_fopen(output,TO_PATH_STR("rb"));
    if (!file) return false;
    u32 magic=0,version=0,resolution=0;
    CanvasView camera{};
    bool ok=fread(&magic,4,1,file)==1 && magic==MILTON_MAGIC_NUMBER && fread(&version,4,1,file)==1
        && (version!=MLT_VERSION_ANIMATION || fread(&version,4,1,file)==1)
        && (version!=MLT_VERSION_COMPACT || fread(&version,4,1,file)==1)
        && version>=MLT_MIN_BASE_VERSION && version<=MLT_VERSION_FRAMES
        && (version<MLT_VERSION_WIDE_BRUSH || fread(&resolution,4,1,file)==1)
        && fread(&camera,sizeof(camera),1,file)==1 && camera.size==sizeof(camera);
    fclose(file);
    if (!ok) return false;
    milton_init(&m,camera.screen_size.w,camera.screen_size.h,1,nullptr,MiltonInit_FOR_TEST);
    m.persist->mlt_file_path=output;
    milton_load(&m,false,false);
    if (!(m.flags&MiltonStateFlags_JUST_SAVED)) return false;
    if (m.view->zoom_center!=camera.zoom_center) return false;
    if (clean) {
        optimize_request(&m);
        g_opt.scope=OptScope_CANVAS;
        g_opt.masks_only=true;
        g_opt.review=true;
        g_opt.phase=2;
        while (g_opt.phase==2) opt_step(&m);
        if (g_opt.phase!=4) return false;
        printf("Strokes and masks %llu -> %llu bytes, removing %lld strokes and %lld erasers\n",
               (unsigned long long)g_opt.before_bytes,(unsigned long long)g_opt.after_bytes,
               (long long)g_opt.removed_strokes,(long long)g_opt.removed_erasers);
        opt_apply(&m);
        opt_free(&g_opt);
    }
    auto count=layer::count_strokes(m.canvas->root_layer);
    auto estimate=estimated_geometry_bytes(&m,nullptr);
    milton_prepare_save(&m);
    u64 bytes=milton_write_canvas(&m);
    if (!bytes || (m.flags&MiltonStateFlags_LAST_SAVE_FAILED)) return false;
    m.flags&=~MiltonStateFlags_JUST_SAVED;
    milton_load(&m,false,false);
    printf("Saved %llu bytes, %lld strokes\n",(unsigned long long)bytes,(long long)count);
    return (m.flags&MiltonStateFlags_JUST_SAVED) && layer::count_strokes(m.canvas->root_layer)==count
        && estimated_geometry_bytes(&m,nullptr)==estimate;
}

static bool test_compact()
{
    constexpr int n=8193;
    std::vector<v2l> points(n),out(n);
    std::vector<f32> pressure(n),samples(n);
    for (int i=0;i<n;++i) {
        points[i]={i,-i};
        u32 bits=u32(i)*2654435761u;
        memcpy(&pressure[i],&bits,4);
    }
    points[1]={INT64_MIN,INT64_MAX};
    pressure[1]=-0.0f;
    FILE* file=tmpfile();
    if (!file) return false;
    GeometryCodec w,r;
    w.compact=r.compact=true;
    auto write=[&] { return w.write(file,points.data(),n) && w.write(file,pressure.data(),n); };
    auto read=[&] {
        return r.read(file,out.data(),n) && r.read(file,samples.data(),n)
            && !memcmp(out.data(),points.data(),n*sizeof(v2l)) && !memcmp(samples.data(),pressure.data(),n*4);
    };
    if (!write()) return false;
    auto bytes=w.bytes;
    if (!write() || w.bytes!=bytes+48) return false;
    rewind(file);
    if (!read()) return false;
    out[1]={};
    samples[1]=1;
    if (!read()) return false;
    for (u32 length:{GeometryCodec::reference,1u,5u}) {
        rewind(file);
        u32 bad[]={length,0,0};
        fwrite(bad,sizeof(bad),1,file);
        rewind(file);
        GeometryCodec invalid;
        invalid.compact=true;
        if (invalid.read(file,samples.data(),1)) return false;
    }
    fclose(file);

    init_localization();
    Milton m{};
    milton_init(&m,320,320,1,nullptr,MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&m);
    PATH_CHAR path[MAX_PATH]{},backup[MAX_PATH]{};
    PATH_SNPRINTF(path,MAX_PATH,TO_PATH_STR("TEST_compact_%d.mlt"),(int)getpid());
    PATH_SNPRINTF(backup,MAX_PATH,TO_PATH_STR("TEST_compact_%d.pre-compact.mlt"),(int)getpid());
    if (persist_path_exists(path) || persist_path_exists(backup)) return false;
    m.persist->mlt_file_path=path;
    if (!milton_save(&m) || ExistingDrawing(path).compact) return false;
    points[1]={1,-1};
    for (int i=0;i<n;++i) pressure[i]=0.5f;
    auto* layer=m.canvas->working_layer;
    v2l square[]={{0,0},{10000,0},{10000,-10000},{0,-10000}};
    for (int i=0;i<2;++i) {
        Stroke s{};
        s.id=m.canvas->stroke_id_count++;
        s.layer_id=layer->id;
        s.brush=default_brush();
        s.brush.radius=32;
        s.num_points=n;
        s.points=points.data();
        s.pressures=pressure.data();
        s.angles=pressure.data();
        s.mask=stroke_mask_create(square,4);
        push(&m.canvas->masks,s.mask);
        s.bounding_rect=bounding_box_for_stroke(&s);
        push(&layer->strokes,s);
    }
    u64 size=milton_save(&m);
    if (!size || !ExistingDrawing(path).compact || !ExistingDrawing(backup).version) return false;
    m.flags&=~MiltonStateFlags_JUST_SAVED;
    milton_load(&m,false,false);
    layer=m.canvas->working_layer;
    if (!(m.flags&MiltonStateFlags_JUST_SAVED) || layer->strokes.count!=2) return false;
    auto* a=get(&layer->strokes,0);
    auto* b=get(&layer->strokes,1);
    bool ok=a->points!=b->points && a->pressures!=b->pressures && a->angles && b->angles
        && a->angles!=b->angles && a->mask && b->mask && a->mask!=b->mask
        && !memcmp(b->mask->points,square,sizeof(square)) && !memcmp(a->angles,pressure.data(),n*4)
        && !memcmp(b->points,points.data(),n*sizeof(v2l)) && milton_save(&m)==size;
    persist_remove_file(path);
    persist_remove_file(backup);
    return ok;
}
