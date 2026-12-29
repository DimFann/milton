// Cross two dispatch boundaries and edit only the far tile. Compare every
// pixel (including the filter halo) to an independent CPU render.
static bool test_vulkan_tiles()
{
    if (!test_vulkan_stroke_pages()) return false;
    constexpr int w=2101, h=53;
    mlt::Viewport view{};
    view.center.x = 1ll<<55;
    view.units_per_pixel = 1;
    auto scene = std::make_shared<mlt::Scene>();
    scene->layers.front().blur = 4;
    scene->layers.front().extra_blurs.push_back(3);
    PortableCanvas offscreen;
    if (!offscreen.init_compute(false)) return false;
    {
        InfiniteDabFixture fixture;
        auto disk = std::make_shared<mlt::Stroke>();
        if (!framework_stroke(*disk,fixture.stroke)) return false;
        auto source = std::make_shared<mlt::Scene>();
        source->strokes.push_back(disk);
        mlt::Viewport camera{};
        camera.anchor = {64,64};
        std::vector<u8> pixels(128*128*4);
        if (!offscreen.compute.export_pixels(pixels.data(),{source,0,source},camera,0x000000ff,128,128)
            || !InfiniteDabFixture::valid(pixels.data(),false)) return false;
    }
    std::vector<u8> actual(w*h*4), expected(actual.size());
    for (int x : {1008,2060}) {
        scene = std::make_shared<mlt::Scene>(*scene);
        auto stroke = std::make_shared<mlt::Stroke>();
        stroke->samples.push_back({{view.center.x+x,25}});
        stroke->brush.radius = 12;
        stroke->brush.rgba = 0x00ff00ff;
        if (!stroke->prepare()) return false;
        scene->strokes.push_back(stroke);
        mlt::Snapshot snapshot{scene,0,scene};
        mlt::Frame reference;
        if (!offscreen.compute.export_pixels(actual.data(),snapshot,view,0xff0000ff,w,h)
            || !mlt::render(snapshot,view,w,h,reference)) return false;
        portable_composite(reference,expected.data(),{1,0,0},1,{0,0,w,h});
        for (size_t i=0;i<actual.size();++i) if (abs(int(actual[i])-int(expected[i]))>2) {
            fprintf(stderr,"Tile mismatch at %zu: %u vs %u\n",i,actual[i],expected[i]);
            return false;
        }
    }
    // Cross a tile seam with both master and individual strand bins,
    // including a rotating ellipse, overlapping tips and an inverted cutout.
    for (int pass=0;pass<7;++pass) {
        auto source=std::make_shared<mlt::Scene>();
        auto stroke=std::make_shared<mlt::Stroke>();
        auto& b=stroke->brush;
        b.radius=pass==0 ? 24 : 9;
        b.tip=mlt::Tip::bristle;
        b.continuous=true;
        b.minimum_opacity=0.1f;
        b.hardness=0.45f;
        b.isolated=pass==1;
        b.preserve_opacity=pass==2;
        b.rgba=0x33ff55ae;
        mlt::SpeckleMap map={4,{{-110,0,310,155,35},{100,0,310},{100,0,310},{0,500,42}}};
        b.bristles=std::make_shared<const mlt::SpeckleMap>(map);
        auto x=view.center.x+1024;
        stroke->samples={{{x-41,12},1,0},{{x,26},0.6f,0.5f},
                         {{x+4,27},0.65f,0.65f},{{x+9,28},0.7f,0.7f},
                         {{x+15,29},0.75f,0.75f},{{x+26,31},0.8f,0.9f},{{x+44,34},0.9f,1}};
        mlt::Mask hole;
        hole.inverted=true;
        hole.points={{x-7,14},{x-7,32},{x-4,32},{x-4,14}};
        stroke->masks.push_back(hole);
        if (!stroke->prepare()) return false;
        source->strokes.push_back(stroke);
        if (pass>=3) {
            auto effect=std::make_shared<mlt::Stroke>(*stroke);
            auto& brush=effect->brush;
            brush.bristles.reset();
            brush.tip=mlt::Tip::round;
            brush.mode=pass==3 ? mlt::PaintMode::erase :
                       pass==4 ? mlt::PaintMode::blur : pass==5 ? mlt::PaintMode::smooth_opacity :
                       mlt::PaintMode::spectral_blur;
            if (!effect->prepare()) return false;
            source->strokes.push_back(effect);
        }
        mlt::Snapshot snap{source,0,source};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),snap,view,255,w,h)
            || offscreen.compute.recovered_tiles || !mlt::render(snap,view,w,h,cpu)) return false;
        portable_composite(cpu,expected.data(),{0,0,0},1,{0,0,w,h});
        if (!actual[4*(26*w+1024)+1] || actual[4*(25*w+1019)+1]) return false;
        for (size_t i=0;i<actual.size();++i) if (abs(int(actual[i])-int(expected[i]))>2) {
            fprintf(stderr,"Segment pass %d at %zu got %u expected %u\n",pass,i,actual[i],expected[i]);
            return false;
        }
    }
    // Compare the ordered inline reference with full, partial and
    // unavailable strand scratch. Cross a tile edge with an inverted
    // mask, rotating tips, preserve opacity and a preceding blur pass.
    {
        auto scene=std::make_shared<mlt::Scene>();
        auto x=view.center.x+1024;
        for (int i=0;i<5;++i) {
            auto stroke=std::make_shared<mlt::Stroke>();
            auto& b=stroke->brush;
            b.radius=8;
            b.continuous=true;
            b.rgba=i ? 0x33aa55ae : 0xff2277ff;
            if (i==1) b.mode=mlt::PaintMode::blur;
            if (i>1) {
                b.tip=mlt::Tip::bristle;
                b.isolated=i==2;
                b.preserve_opacity=i==3;
                if (i==4) b.mode=mlt::PaintMode::erase;
                mlt::SpeckleMap map={4,{{-110,0,310,155,35},{100,0,310},{100,0,310},{0,500,42}}};
                b.bristles=std::make_shared<const mlt::SpeckleMap>(map);
                stroke->masks={{{{x-8,0},{x-8,52},{x+8,52},{x+8,0}}},
                               {{{x,24},{x,28},{x+4,28},{x+4,24}},true}};
            }
            for (int j=0;j<70;++j)
                stroke->samples.push_back({{x+j%7-3,17+i*2+j%4},0.4f+0.05f*(j%9),j*0.1f});
            if (!stroke->prepare()) return false;
            scene->strokes.push_back(stroke);
        }
        for (unsigned limit:{0u,1u,3072u}) {
            PortableCanvas state;
            if (!state.init_compute(false)) return false;
            auto& gpu=state.compute;
            gpu.force_overview=true;
            gpu.strand_limit=limit;
            if (!gpu.export_pixels(actual.data(),{scene,0,scene},view,255,w,h)
                || gpu.recovered_tiles || gpu.mask_batches || (limit && !gpu.strand_jobs)
                || (!limit && gpu.strand_jobs)) return false;
            if (!limit) expected=actual;
            else if (actual!=expected) {
                fprintf(stderr,"Strand replay changed at limit %u\n",limit);
                return false;
            }
        }
    }
    // A contour starting a quarter pixel past the sample origin includes
    // the center of that pixel. The far edge excludes the next center.
    {
        auto local=view;
        local.units_per_pixel=4;
        auto source=std::make_shared<mlt::Scene>();
        auto fill=std::make_shared<mlt::Stroke>();
        fill->brush.mode=mlt::PaintMode::fill;
        fill->brush.rgba=0xffffffff;
        fill->centered_mask=true;
        fill->samples.push_back({local.center});
        auto x=local.center.x;
        fill->masks.push_back({{{x+5,5},{x+13,5},{x+13,13},{x+5,13}}});
        if (!fill->prepare()) return false;
        source->strokes.push_back(fill);
        mlt::Snapshot snap{source,0,source};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),snap,local,255,64,64)
            || offscreen.compute.recovered_tiles || !mlt::render(snap,local,64,64,cpu)) return false;
        portable_composite(cpu,expected.data(),{0,0,0},1,{0,0,64,64});
        if (actual[4*65]!=255 || actual[4*67]!=0
            || std::memcmp(actual.data(),expected.data(),64*64*4)) return false;
    }
    // Halfway along either axis the editor uses the same Gaussian
    // feather, even on a narrow rectangular tip.
    {
        auto source=std::make_shared<mlt::Scene>();
        auto tip=std::make_shared<mlt::Stroke>();
        tip->brush.tip=mlt::Tip::rectangle;
        tip->brush.radius=21;
        tip->brush.aspect=11.f/21.f;
        tip->brush.hardness=0.5f;
        tip->brush.rgba=0xffffffff;
        tip->samples.push_back({{view.center.x+32,32}});
        if (!tip->prepare()) return false;
        source->strokes={tip};
        mlt::Snapshot snap{source,0,source};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),snap,view,255,64,64)
            || offscreen.compute.recovered_tiles || !mlt::render(snap,view,64,64,cpu)) return false;
        portable_composite(cpu,expected.data(),{0,0,0},1,{0,0,64,64});
        for (int i=0;i<64*64*4;++i)
            if (abs(int(actual[i])-int(expected[i]))>1) return false;
        for (int index : {32*64+42,37*64+32})
            if (abs(int(actual[4*index])-162)>1) return false;
    }
    // Follow a line of equal coverage along a diagonal rectangle stroke.
    // It crosses a tile boundary and several span boundaries. Individual
    // stamps leave a repeating sawtooth along this line.
    for (int variant : {0,1,2}) {
        auto source=std::make_shared<mlt::Scene>();
        auto line=std::make_shared<mlt::Stroke>();
        line->brush.tip=mlt::Tip::rectangle;
        line->brush.radius=40;
        line->brush.aspect=0.5f;
        line->brush.hardness=0.5f;
        line->brush.rgba=0xffffffff;
        line->brush.corner=variant==1 ? 0.45f : 0.f;
        line->brush.minimum_opacity=0.25f;
        line->samples={{{view.center.x+768,-64},1.f,0.f},
                       {{view.center.x+1280,64},variant==2 ? 0.45f : 1.f,variant==2 ? 0.15f : 0.f}};
        if (!line->prepare()) return false;
        source->strokes={line};
        mlt::Snapshot snap{source,0,source};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),snap,view,255,w,h)
            || offscreen.compute.recovered_tiles || !mlt::render(snap,view,w,h,cpu)) return false;
        portable_composite(cpu,expected.data(),{0,0,0},1,{0,0,w,h});
        for (int i=0;i<w*h*4;++i)
            if (abs(int(actual[i])-int(expected[i]))>2) return false;
        if (variant!=2) {
            int value=actual[4*(21*w+1024)];
            if (value<10 || value>200) return false;
            for (int dy=-20;dy<=30;++dy)
                if (abs(int(actual[4*((21+dy)*w+1024+4*dy)])-value)>1) return false;
        }
    }
    // A pressure ramp under a broad tip must remain smooth between
    // samples, including when the direction reverses across a tile seam.
    for (float hardness : {0.9f,1.f}) for (int dir : {-1,1}) {
        auto source=std::make_shared<mlt::Scene>();
        auto line=std::make_shared<mlt::Stroke>();
        line->brush.tip=mlt::Tip::rectangle;
        line->brush.radius=40;
        line->brush.pressure_size=false;
        line->brush.minimum_opacity=0;
        line->brush.hardness=hardness;
        line->brush.rgba=0xffffffff;
        line->samples={{{view.center.x+768,26},dir>0 ? 0.2f : 1.f},
                       {{view.center.x+1280,26},dir>0 ? 1.f : 0.2f}};
        if (!line->prepare()) return false;
        source->strokes={line};
        mlt::Snapshot snap{source,0,source};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),snap,view,255,w,h)
            || offscreen.compute.recovered_tiles || !mlt::render(snap,view,w,h,cpu)) return false;
        portable_composite(cpu,expected.data(),{0,0,0},1,{0,0,w,h});
        for (int x=820;x<1228;++x) {
            int i=4*(26*w+x);
            float reach=std::fmin(39.5f,40*hardness*hardness);
            float center=x-1024+(hardness<1 ? 0.5f : 0.f);
            float opacity=0.6f+0.8f*(dir*center+reach)/512;
            if (std::abs(actual[i]-255*opacity)>2 || abs(int(actual[i])-int(expected[i]))>1
                || abs(int(actual[i])-int(actual[i-4]))>1) return false;
        }
    }
    // At deep zoom the same pressure-sensitive tip covers many bins.
    // The budget fits the geometry but cannot hold a reference to every
    // span in every bin. Keep the strongest interior sample across turns.
    {
        auto source=std::make_shared<mlt::Scene>();
        auto sky=std::make_shared<mlt::Stroke>();
        sky->brush.tip=mlt::Tip::rectangle;
        sky->brush.radius=900;
        sky->brush.pressure_size=false;
        sky->brush.minimum_opacity=0;
        sky->brush.hardness=0.875f;
        sky->brush.rgba=0xffffffff;
        for (int i=0;i<1025;++i)
            sky->samples.push_back({{view.center.x+128+i%2,5},i==512 ? 0.9f : 0.4f,0.3f});
        if (!sky->prepare()) return false;
        source->strokes={sky};
        auto& gpu=offscreen.compute;
        auto budget=gpu.command_words;
        gpu.command_words=14000;
        bool ok=gpu.export_pixels(actual.data(),{source,0,source},view,255,256,11);
        gpu.command_words=budget;
        if (!ok || gpu.recovered_tiles || gpu.command_pages || gpu.split_tiles) return false;
        for (int i=0;i<256*11;++i)
            if (std::abs(actual[4*i]-229.5f)>1) return false;
    }
    // A single failed tile must leave the other GPU submissions intact.
    offscreen.compute.force_first_recovery=true;
    auto shifted=view;
    shifted.center.x+=4;
    mlt::Frame mixed;
    mlt::Snapshot fallback{scene,0,scene};
    if (!offscreen.compute.export_pixels(actual.data(),fallback,shifted,0xff0000ff,w,h)
        || offscreen.compute.recovered_tiles!=1
        || !mlt::render(fallback,shifted,w,h,mixed)) return false;
    portable_composite(mixed,expected.data(),{1,0,0},1,{0,0,w,h});
    for (size_t i=0;i<actual.size();++i)
        if (abs(int(actual[i])-int(expected[i]))>2) return false;
    offscreen.compute.force_first_recovery=false;
    // A transient upload allocation failure must retry the affected
    // tile, leave its neighbours intact and retain a usable edit surface.
    {
        auto& gpu=offscreen.compute;
        auto next=std::make_shared<mlt::Scene>(*scene);
        auto mark=std::make_shared<mlt::Stroke>();
        mark->samples.push_back({{view.center.x+24,25}});
        mark->brush.radius=8;
        mark->brush.rgba=0xffffffff;
        mark->masks.push_back({{{view.center.x,0},{view.center.x+48,0},{view.center.x+24,50}}});
        if (!mark->prepare()) return false;
        next->strokes.push_back(mark);
        auto verify=[&](int revision,unsigned splits=0) {
            mlt::Snapshot snap{next,u64(revision),next};
            mlt::Frame cpu;
            if (!gpu.export_pixels(actual.data(),snap,view,0xff0000ff,w,h)
                || gpu.recovered_tiles || gpu.split_tiles!=splits || !mlt::render(snap,view,w,h,cpu)) return false;
            portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,w,h});
            for (size_t i=0;i<actual.size();++i)
                if (abs(int(actual[i])-int(expected[i]))>2) return false;
            return true;
        };
        gpu.fail_allocations=1;
        if (!verify(17) || gpu.gpu_retries!=1) return false;
        auto failure=gpu.last_failure;
        if (failure.reason!=mlt::TileFailure::allocation || failure.revision!=17
            || failure.x || failure.y || failure.width>=w || failure.height!=h
            || !failure.command_bytes || !failure.peak_dabs || failure.mask_points!=3
            || failure.filters!=2 || failure.margin<7 || failure.world.low.x>view.center.x
            || failure.camera.center.x!=view.center.x) return false;
        next=std::make_shared<mlt::Scene>(*next);
        next->strokes.pop_back();
        if (!verify(18) || gpu.gpu_retries) return false;
        // Exhaust the same-size retry, then complete both halves on GPU.
        next=std::make_shared<mlt::Scene>(*next);
        next->strokes.push_back(mark);
        gpu.fail_allocations=2;
        if (!verify(19,1) || gpu.gpu_retries!=1) return false;
        std::atomic_bool cancel{true};
        if (gpu.prepare({next,19,next},view,0xff0000ff,w,h,&cancel)
            || gpu.last_failure.reason!=mlt::TileFailure::cancelled
            || gpu.recovered_tiles || gpu.gpu_retries || !verify(20)) return false;
    }
    // Put a blur before the live edit and a second one after it. Adding,
    // replacing and removing ink must update the later filter's footprint,
    // even when it crosses the workgroup boundary and the ink does not.
    auto soft = std::make_shared<mlt::Stroke>();
    soft->brush.mode=mlt::PaintMode::blur;
    soft->brush.radius=48;
    soft->samples.push_back({{view.center.x+1024,25}});
    if (!soft->prepare()) return false;
    auto ink = std::make_shared<mlt::Stroke>();
    ink->brush.radius=5;
    ink->brush.rgba=0xffffffff;
    ink->samples.push_back({{view.center.x+1017,25}});
    if (!ink->prepare()) return false;
    for (int step=0;step<5;++step) {
        auto edited = std::make_shared<mlt::Scene>();
        edited->layers.front().blur=2;
        edited->strokes.push_back(soft);
        if (step==1 || step==2) edited->strokes.push_back(ink);
        if (step>=2) edited->strokes.push_back(soft);
        if (step==4) {
            auto moved = std::make_shared<mlt::Stroke>(*ink);
            moved->samples[0].point.x+=13;
            if (!moved->prepare()) return false;
            edited->strokes.insert(edited->strokes.begin()+1,moved);
        }
        mlt::Snapshot edit{edited,0,edited};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),edit,view,0xff0000ff,w,h)
            || !mlt::render(edit,view,w,h,cpu)) return false;
        portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,w,h});
        for (size_t i=0;i<actual.size();++i) if (abs(int(actual[i])-int(expected[i]))>2) {
            fprintf(stderr,"Filtered edit %d mismatch at %zu: %u vs %u\n",step,i,actual[i],expected[i]);
            return false;
        }
    }
    // Two disjoint pigment regions can suspend at the same time. Reuse
    // the workspace only after both passes, and verify the editable paint
    // checkpoint across pen, eraser, undo and an earlier stroke change.
    {
        PortableCanvas cached;
        if (!cached.init_compute(false)) return false;
        auto base=std::make_shared<mlt::Scene>();
        base->layers[0].opacity=0.72f;
        for (int x:{40,192,210}) {
            auto mark=std::make_shared<mlt::Stroke>(*ink);
            mark->samples[0].point.x=view.center.x+x;
            mark->brush.rgba=0x40bd99ef;
            mark->brush.radius=12;
            auto pigment=std::make_shared<mlt::Stroke>(*soft);
            pigment->brush.mode=mlt::PaintMode::spectral_blur;
            pigment->samples[0].point.x=view.center.x+x+6;
            if (!mark->prepare() || !pigment->prepare()) return false;
            base->strokes.push_back(mark);
            base->strokes.push_back(pigment);
        }
        constexpr int width=257;
        for (int i=0;i<5;++i) {
            auto edit=std::make_shared<mlt::Scene>(*base);
            if (i==1 || i==2) {
                auto pen=std::make_shared<mlt::Stroke>(*ink);
                pen->samples[0].point.x=view.center.x+40;
                pen->brush.mode=i==1 ? mlt::PaintMode::paint : mlt::PaintMode::erase;
                if (!pen->prepare()) return false;
                edit->strokes.push_back(pen);
            } else if (i==4) edit->strokes.erase(edit->strokes.begin());
            mlt::Snapshot snap{edit,0,edit};
            mlt::Frame cpu;
            auto& gpu=cached.compute;
            if (!gpu.prepare(snap,view,0xff0000ff,width,h,nullptr,i==1 || i==2)
                || gpu.reused_paint()!=(i>0 && i<4) || gpu.recovered_tiles || !gpu.read(actual.data())
                || !mlt::render(snap,view,width,h,cpu)) return false;
            portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,width,h});
            for (int j=0;j<width*h*4;++j) if (abs(int(actual[j])-int(expected[j]))>2) {
                fprintf(stderr,"Pigment replay %d pixel %d: %d vs %d\n",i,j,actual[j],expected[j]);
                return false;
            }
        }
    }
    // Dense, unfiltered paint should survive live filters across a tile
    // seam. An edge filter must replay offscreen ink without losing the base.
    {
        PortableCanvas cached, reference;
        if (!cached.init_compute(false) || !reference.init_compute(false)) return false;
        auto base=std::make_shared<mlt::Scene>();
        auto outside=std::make_shared<mlt::Stroke>(*ink);
        outside->samples[0].point.x=view.center.x-3;
        if (!outside->prepare()) return false;
        base->strokes.assign(255,outside);
        base->strokes.push_back(ink);
        auto& gpu=cached.compute;
        if (!gpu.prepare({base,0,base},view,0xff0000ff,w,h,nullptr)) return false;
        mlt::Snapshot last_edit{};
        for (auto mode:{mlt::PaintMode::blur,mlt::PaintMode::spectral_blur,mlt::PaintMode::smooth_opacity}) {
            // Radius 8 gives four pixels of support plus one guard pixel.
            constexpr int seam=1024-2*(4+1);
            for (int x:{seam,1,1024}) {
                auto edit=std::make_shared<mlt::Scene>(*base);
                auto filter=std::make_shared<mlt::Stroke>(*soft);
                filter->brush.mode=mode;
                filter->brush.radius=8;
                filter->samples[0].point.x=view.center.x+x;
                if (!filter->prepare()) return false;
                edit->strokes.push_back(filter);
                mlt::Snapshot snap{edit,0,edit};
                last_edit=snap;
                if (!gpu.prepare(snap,view,0xff0000ff,w,h,nullptr,true)
                    || gpu.reused_paint()!=(x!=1) || gpu.recovered_tiles || !gpu.read(actual.data())
                    || !reference.compute.export_pixels(expected.data(),snap,view,0xff0000ff,w,h)
                    || reference.compute.recovered_tiles || actual!=expected) {
                    fprintf(stderr,"Paint checkpoint mismatch at x=%d mode=%d\n",x,int(mode));
                    return false;
                }
            }
        }
        // Cancel after writing a different working stroke. Reverting to
        // the previous scene has no new dirty bounds but must repair it.
        auto last=actual;
        auto interrupted=std::make_shared<mlt::Scene>(*base);
        auto pen=std::make_shared<mlt::Stroke>(*ink);
        pen->samples[0].point.x=view.center.x+1750;
        if (!pen->prepare()) return false;
        interrupted->strokes.push_back(pen);
        gpu.cancel_after_draw=true;
        if (gpu.prepare({interrupted,0,interrupted},view,0xff0000ff,w,h,nullptr,true)
            || gpu.last_failure.reason!=mlt::TileFailure::cancelled) return false;
        gpu.cancel_after_draw=false;
        if (!gpu.prepare(last_edit,view,0xff0000ff,w,h,nullptr,true)
            || !gpu.reused_paint() || !gpu.read(actual.data()) || actual!=last) return false;
    }
    // Cross the old 256-filter limit and keep live ink across a submission
    // boundary. The first 383 filters see empty pixels, so the CPU reference
    // only needs the final two filters on either side of that boundary.
    {
        auto local=view;
        local.center.x+=992;
        auto short_chain=std::make_shared<mlt::Scene>();
        short_chain->strokes={ink,soft,soft};
        auto long_chain=std::make_shared<mlt::Scene>(*short_chain);
        long_chain->strokes.insert(long_chain->strokes.begin(),383,soft);
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),{long_chain,0,long_chain},local,0xff0000ff,64,64)
            || !mlt::render({short_chain,0,short_chain},local,64,64,cpu)) return false;
        portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,64,64});
        for (size_t i=0;i<64*64*4;++i) if (abs(int(actual[i])-int(expected[i]))>2) {
            fprintf(stderr,"Long filter chain mismatch at %zu: %u vs %u\n",i,actual[i],expected[i]);
            return false;
        }
    }
    // Force real uploads across a filter and a layer boundary without
    // needing a 64 MiB fixture. Transparent ink must blend exactly once.
    {
        auto paged=std::make_shared<mlt::Scene>();
        paged->layers.front().opacity=0.6f;
        paged->layers.push_back({1});
        auto local=view;
        local.center.x+=992;
        auto paint=std::make_shared<mlt::Stroke>(*ink);
        paint->brush.rgba=0xffffff10;
        paged->strokes.assign(48,paint);
        paged->strokes.insert(paged->strokes.begin()+13,soft);
        auto upper=std::make_shared<mlt::Stroke>(*paint);
        upper->layer=1;
        paged->strokes.push_back(upper);
        mlt::Snapshot snap{paged,0,paged};
        mlt::Frame cpu;
        offscreen.compute.command_words=512;
        bool ok=offscreen.compute.export_pixels(actual.data(),snap,local,0xff0000ff,64,64);
        offscreen.compute.command_words=16*1024*1024;
        if (!ok || offscreen.compute.command_pages<2 || offscreen.compute.recovered_tiles
            || !mlt::render(snap,local,64,64,cpu)) return false;
        portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,64,64});
        for (int i=0;i<64*64*4;++i)
            if (abs(int(actual[i])-int(expected[i]))>2) return false;
    }
    // A 300-pixel layer blur must see ink beyond the old 256-pixel halo.
    {
        auto wide=std::make_shared<mlt::Scene>();
        wide->layers[0].blur=300;
        auto stripe=std::make_shared<mlt::Stroke>();
        stripe->brush.mode=mlt::PaintMode::fill;
        stripe->brush.rgba=0xffffffff;
        stripe->samples={{{0,0}}};
        stripe->masks.push_back({{{260,-512},{310,-512},{310,512},{260,512}}});
        if (!stripe->prepare()) return false;
        wide->strokes={stripe};
        mlt::Viewport local{};
        local.units_per_pixel=1;
        if (!offscreen.compute.export_pixels(actual.data(),{wide,0,wide},local,0xff0000ff,32,16)
            || offscreen.compute.recovered_tiles || abs(actual[1]-17)>1) return false;
    }
    // A nested eraser/opacity scope used to reject the whole scene
    // before culling. Exercise both local and spilled filter state.
    for (int depth : {1,2,3,4,7,8,9,64}) {
        offscreen.compute.force_expanded=depth<=4;
        auto nested=std::make_shared<mlt::Scene>();
        nested->layers.clear();
        for (int d=depth;d>=0;--d) {
            mlt::Layer layer{};
            layer.id=unsigned(depth-d);
            layer.depth=d;
            layer.opacity=d==8 ? 0.5f : 1.f;
            nested->layers.push_back(layer);
        }
        nested->strokes={ink,soft};
        auto local=view;
        local.center.x+=992;
        mlt::Snapshot test{nested,0,nested};
        mlt::Frame cpu;
        if (!offscreen.compute.export_pixels(actual.data(),test,local,0xff0000ff,64,64)
            || offscreen.compute.recovered_tiles
            || !mlt::render(test,local,64,64,cpu)) return false;
        portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,64,64});
        for (int i=0;i<64*64*4;++i)
            if (abs(int(actual[i])-int(expected[i]))>2) return false;
    }
    // Enclosing masks have no visible edges. Keep the hole through a
    // long chain and check two different views of the same fill.
    {
        auto fill=std::make_shared<mlt::Stroke>();
        fill->brush.mode=mlt::PaintMode::fill;
        fill->brush.rgba=0x00ff00ff;
        fill->samples.push_back({{0,0}});
        mlt::Mask box{{{-100000000,-100000000},{100000000,-100000000},
                       {100000000,100000000},{-100000000,100000000}}};
        fill->masks.assign(10,box);
        fill->masks[0].points.insert(fill->masks[0].points.begin(),17000,box.points.front());
        fill->masks.push_back({{{4,4},{16,4},{16,16},{4,16}},true});
        if (!fill->prepare()) return false;
        auto masks=std::make_shared<mlt::Scene>();
        auto under=std::make_shared<mlt::Stroke>(*fill);
        under->brush.rgba=0x0000ffff;
        masks->strokes={under,fill};
        for (int x : {0,50000000}) {
            mlt::Viewport local{};
            local.units_per_pixel=1;
            local.center.x=x;
            if (!offscreen.compute.export_pixels(actual.data(),{masks,0,masks},local,0xff0000ff,64,64)
                || offscreen.compute.recovered_tiles || actual[1]!=255 || actual[4*(64*8+8)+1]!=(x ? 255 : 0)) return false;
        }
    }
    // A self-intersecting contour crosses multiple uploads, followed
    // by an inverted hole. Shared coverage must outlive paint pages.
    {
        auto scene=std::make_shared<mlt::Scene>();
        auto fill=std::make_shared<mlt::Stroke>();
        fill->brush.mode=mlt::PaintMode::fill;
        fill->brush.rgba=0x00ff0040;
        fill->samples.push_back({{0,0}});
        fill->centered_mask=true;
        mlt::Mask bow;
        for (auto p : {mlt::Point{2,3},{61,59},{4,59},{58,2}})
            bow.points.insert(bow.points.end(),319,p);
        fill->masks={bow,{{{20,8},{40,8},{40,17},{20,17}},true}};
        if (!fill->prepare()) return false;
        scene->strokes.assign(24,fill);
        mlt::Viewport local{};
        local.units_per_pixel=1;
        mlt::Snapshot snapshot{scene,0,scene};
        mlt::Frame reference;
        if (!mlt::render(snapshot,local,64,64,reference)) return false;
        portable_composite(reference,expected.data(),{1,0,0},1,{0,0,64,64});
        auto& gpu=offscreen.compute;
        auto budget=gpu.command_words;
        gpu.command_words=256;
        bool ok=gpu.export_pixels(actual.data(),snapshot,local,0xff0000ff,64,64);
        gpu.command_words=budget;
        if (!ok || gpu.recovered_tiles || gpu.mask_chains!=1 || gpu.mask_batches<3
            || gpu.command_pages<2) {
            fprintf(stderr,"Masked pages %u chains %u batches %u\n",gpu.command_pages.load(),
                    gpu.mask_chains.load(),gpu.mask_batches.load());
            return false;
        }
        for (int i=0;i<64*64*4;++i) if (abs(int(actual[i])-int(expected[i]))>2) {
            fprintf(stderr,"Mask parity at %d: %d vs %d\n",i,actual[i],expected[i]);
            return false;
        }
    }
    // Layered small contours should stay inline. A single large polygon
    // still streams and forces slot reuse after the 31st intersection.
    for (bool stream : {false,true}) {
        auto scene=std::make_shared<mlt::Scene>();
        for (int i=0;i<36;++i) {
            auto fill=std::make_shared<mlt::Stroke>();
            fill->brush.mode=mlt::PaintMode::fill;
            fill->brush.rgba=(i&1) ? 0x00ff00ff : 0x0000ffff;
            fill->samples.push_back({{0,0}});
            fill->centered_mask=true;
            fill->masks={{{{i,0},{i+1,0},{i+1,64},{i,64}}},
                         {{{0,10},{64,10},{64,20},{0,20}},true}};
            if (stream) {
                fill->masks[0].points.insert(fill->masks[0].points.begin(),2050,mlt::Point{i,0});
            } else {
                while (fill->masks.size()<16)
                    fill->masks.push_back({{{0,0},{64,0},{64,64},{0,64}}});
                for (auto& mask:fill->masks) {
                    auto first=mask.points.front();
                    mask.points.insert(mask.points.begin(),236,first);
                }
            }
            if (!fill->prepare()) return false;
            scene->strokes.push_back(fill);
        }
        mlt::Viewport local{};
        local.units_per_pixel=1;
        auto& gpu=offscreen.compute;
        auto check=[&](bool paged) {
            // Change the background to force a fresh replay of identical strokes.
            auto background=paged ? 0xff0010ffu : 0xff0000ffu;
            if (!gpu.export_pixels(actual.data(),{scene,0,scene},local,background,64,64)
                || gpu.recovered_tiles || gpu.mask_chains!=(stream ? 36u : 0u)
                || (paged ? gpu.command_pages<2 : gpu.command_pages!=0)) {
                fprintf(stderr,"Mask replay stream=%d paged=%d chains=%u pages=%u\n",
                        stream,paged,gpu.mask_chains.load(),gpu.command_pages.load());
                return false;
            }
            for (int i=0;i<36;++i)
                if (actual[4*i+((i&1) ? 1 : 2)]!=255 || actual[4*(64*12+i)]!=255) return false;
            return true;
        };
        if (!check(stream)) return false;
        if (!stream) {
            // Several inline chains fit on a page, but not all 36. Splitting
            // commands must not trigger a separate mask pass per fill.
            auto budget=gpu.command_words;
            gpu.command_words=40000;
            bool ok=check(true);
            gpu.command_words=budget;
            if (!ok) return false;
        }
    }
    // More than 16K commands in one 32-pixel cell used to force the
    // entire view to CPU replay. Keep the repeated samples nonidentical.
    auto dense = std::make_shared<mlt::Scene>();
    auto mark = std::make_shared<mlt::Stroke>();
    mark->brush.radius = 1;
    mark->brush.rgba = 0x0000ffff;
    for (int i=0;i<40000;++i)
        mark->samples.push_back({{view.center.x+5+i%20,5+i/20%20}});
    if (!mark->prepare()) return false;
    dense->strokes.push_back(mark);
    mlt::Snapshot snapshot{dense,0,dense};
    if (!offscreen.compute.export_pixels(actual.data(),snapshot,view,0xff0000ff,64,64)
        || actual[4*(64*12+12)+2]!=255 || actual[0]!=255) return false;

    // More than 60K dabs share one pixel at overview scale. Exercise the
    // three possible coverage maxima of a rotated, pressure-sensitive tip.
    auto overview = std::make_shared<mlt::Scene>();
    for (int j=0;j<32;++j) {
        auto tip = std::make_shared<mlt::Stroke>();
        tip->brush.tip = mlt::Tip::rectangle;
        tip->brush.aspect = 0.8f;
        tip->brush.rgba = 0x00ff0020;
        tip->brush.minimum_opacity = 0;
        for (int i=0;i<2100;++i)
            tip->samples.push_back({{view.center.x+i,j},float(i%97)/96.f,float(i%31)*0.1f});
        if (!tip->prepare()) return false;
        overview->strokes.push_back(tip);
    }
    view.units_per_pixel = i64(VIEW_SCALE_LIMIT)*MLT_RESOLUTION_DEEP;
    view.anchor = {32,32};
    snapshot = {overview,0,overview};
    mlt::Frame cpu;
    if (!offscreen.compute.export_pixels(actual.data(),snapshot,view,0xff0000ff,64,64)
        || !mlt::render(snapshot,view,64,64,cpu)) return false;
    portable_composite(cpu,expected.data(),{1,0,0},1,{0,0,64,64});
    for (int i=0;i<64*64*4;++i)
        if (abs(int(actual[i])-int(expected[i]))>2) return false;
    return true;
}

// A white half-plane blurred across its edge should have about 16%
// coverage one standard deviation outside, independent of zoom.
static bool test_vulkan_blur_scale()
{
    auto scene = std::make_shared<mlt::Scene>();
    auto fill = std::make_shared<mlt::Stroke>();
    fill->brush.mode=mlt::PaintMode::fill;
    fill->brush.rgba=0xffffffff;
    fill->samples.push_back({{0,0}});
    // Cross multiple lasso blocks, including a partial last block and
    // the closing edge. The center row lies at an edge endpoint.
    mlt::Mask half;
    half.points.push_back({-4096,-4096});
    for (int y=-4096;y<=4096;y+=128) half.points.push_back({0,y});
    half.points.push_back({-4096,4096});
    fill->masks.push_back(std::move(half));
    auto blur = std::make_shared<mlt::Stroke>();
    blur->brush.mode=mlt::PaintMode::blur;
    blur->brush.radius=384;
    blur->samples.push_back({{0,0}});
    if (!fill->prepare() || !blur->prepare()) return false;
    scene->strokes = {fill,blur};
    PortableCanvas offscreen;
    if (!offscreen.init_compute(false)) return false;
    constexpr int w=256,h=32;
    std::vector<u8> data(w*h*4);
    mlt::Viewport view{};
    view.anchor={w/2,h/2};
    for (int scale : {1,2,4,8,16}) {
        view.units_per_pixel=scale;
        if (!offscreen.compute.export_pixels(data.data(),{scene,0,scene},view,255,w,h)) return false;
        int i=4*(w*h/2+w/2+64/scale);
        int response=(data[i]+data[i-4])/2;
        if (abs(response-40)>3) {
            fprintf(stderr,"Blur response %d at scale %d\n",response,scale);
            return false;
        }
    }
    // A clipped final workgroup and a tile boundary near column 256. Compare the
    // reconstructed wide filter against the full half-plane convolution.
    {
        auto large=std::make_shared<mlt::Stroke>(*blur);
        large->brush.radius=1024;
        if (!large->prepare()) return false;
        auto source=std::make_shared<mlt::Scene>();
        source->strokes={fill,large};
        constexpr int cols=509,rows=13;
        std::vector<u8> pixels(cols*rows*4);
        view.anchor={256,6};
        view.units_per_pixel=1;
        if (!offscreen.compute.export_pixels(pixels.data(),{source,0,source},view,255,cols,rows)
            || offscreen.compute.recovered_tiles) return false;
        auto taps=mlt::composite::weights(1024,view,true);
        for (int x=0;x<cols;++x) {
            float expected=0;
            for (int j=-512;j<=512;++j) if (x+j<256) expected+=taps[abs(j)];
            if (std::abs(pixels[4*(6*cols+x)]-255*expected)>2) return false;
        }
    }
    // Two box filters have triangular support. Check every column
    // against the analytic convolution on both sides of 512 pixels.
    for (int radius:{240,320}) {
        auto boxes=std::make_shared<mlt::Scene>();
        boxes->layers.front().blur=radius;
        boxes->layers.front().extra_blurs={radius};
        boxes->strokes={fill};
        constexpr int cols=517,rows=7;
        view.anchor={256,3};
        std::vector<u8> pixels(cols*rows*4);
        if (!offscreen.compute.export_pixels(pixels.data(),{boxes,0,boxes},view,255,cols,rows)
            || offscreen.compute.recovered_tiles) return false;
        int taps=2*radius+1;
        for (int x=0;x<cols;++x) {
            int mass=0;
            for (int j=1-taps;j<taps;++j) if (x+j<256) mass+=taps-abs(j);
            if (std::abs(pixels[4*(3*cols+x)]-255.*mass/(taps*taps))>1) {
                fprintf(stderr,"Box chain radius %d at column %d\n",radius,x);
                return false;
            }
        }
    }
    // A long Gaussian chain reaches past the native tile margin. Check
    // the slope across tile edges, a shifted crop, and an edit under it.
    constexpr int width=1280,height=32;
    auto chain=std::make_shared<mlt::Scene>();
    chain->strokes.push_back(fill);
    for (int i=0;i<24;++i) chain->strokes.push_back(blur);
    view.anchor={640,16};
    view.units_per_pixel=1;
    std::vector<u8> base(width*height*4), shifted(base.size());
    auto draw=[&](auto& source,auto& pixels) {
        return offscreen.compute.export_pixels(pixels.data(),{source,0,source},view,255,width,height)
            && offscreen.compute.blur_runs==1 && !offscreen.compute.recovered_tiles;
    };
    // Deep bookmarks can place entire filter groups beyond the local
    // camera range. Neither those nor a zero-opacity merged group may
    // expand the input halo of the visible half-plane.
    {
        auto sparse=std::make_shared<mlt::Scene>();
        sparse->strokes={fill};
        auto remote_blur=std::make_shared<mlt::Stroke>(*blur);
        remote_blur->samples={{{i64(1)<<48,0}}};
        remote_blur->brush.radius=1<<21;
        if (!remote_blur->prepare()) return false;
        sparse->strokes.insert(sparse->strokes.end(),4,remote_blur);
        sparse->layers.push_back({1});
        sparse->layers.back().opacity=0;
        auto hidden=std::make_shared<mlt::Stroke>(*remote_blur);
        hidden->layer=1;
        hidden->samples={{{0,0}}};
        if (!hidden->prepare()) return false;
        sparse->strokes.insert(sparse->strokes.end(),4,hidden);
        auto& gpu=offscreen.compute;
        if (!gpu.export_pixels(base.data(),{sparse,0,sparse},view,255,width,height) ||
            gpu.blur_runs || gpu.recovered_tiles || gpu.native_pixels>2ull*width*height ||
            base[4*(16*width+620)]!=255 || base[4*(16*width+660)]!=0) return false;
    }
    if (!draw(chain,base)) return false;
    auto value=[&](auto& a,int x) { return int(a[4*(16*width+x)]); };
    // The mask ends between field rows. The last native row inside
    // must get the full blur, even though the next field tap is outside.
    {
        auto clipped=std::make_shared<mlt::Stroke>(*blur);
        clipped->centered_mask=true;
        clipped->masks.push_back({{{-4096,-4096},{4096,-4096},{4096,2},{-4096,2}}});
        if (!clipped->prepare()) return false;
        auto masked=std::make_shared<mlt::Scene>();
        masked->strokes={fill,clipped,clipped,clipped,clipped};
        if (!draw(masked,shifted)) return false;
        for (int x=640;x<665;++x) {
            int inner=value(shifted,x);
            int edge=value(shifted,x+width);
            if (inner<30 || abs(inner-edge)>2 || value(shifted,x+2*width)!=0) {
                fprintf(stderr,"Masked blur seam at %d: %d vs %d\n",x,inner,edge);
                return false;
            }
        }
    }
    if (abs(value(base,640)-128)>6 || value(base,490)<=value(base,790)) return false;
    for (int x=360;x<920;++x)
        if (abs(value(base,x)-value(base,x+1))>2) return false;
    // Half the chain acts on a child, then a retained merge passes its
    // result into the remaining parent filters. Both halves need fields.
    auto retained=std::make_shared<mlt::Scene>(*chain);
    retained->layers[0].depth=1;
    retained->layers.push_back({1});
    retained->layers.back().keep=true;
    retained->layers.push_back({2});
    auto parent_filter=std::make_shared<mlt::Stroke>(*blur);
    parent_filter->layer=2;
    for (size_t i=13;i<retained->strokes.size();++i) retained->strokes[i]=parent_filter;
    auto& merged_gpu=offscreen.compute;
    if (!merged_gpu.export_pixels(shifted.data(),{retained,0,retained},view,255,width,height)
        || merged_gpu.blur_runs!=2 || merged_gpu.recovered_tiles) return false;
    for (int x=0;x<width;++x)
        if (abs(value(shifted,x)-value(base,x))>2) return false;
    // Move both runs past the shader's register stack and force a
    // field binding change between the child and its retained parent.
    auto deep=std::make_shared<mlt::Scene>(*retained);
    for (auto& l:deep->layers) l.depth+=9;
    for (int depth=8;depth>=0;--depth) {
        deep->layers.emplace_back();
        deep->layers.back().id=unsigned(12-depth);
        deep->layers.back().depth=depth;
    }
    merged_gpu.field_page_limit=1;
    auto deep_draw=[&](int offset) {
        view.anchor.x=640-offset;
        if (!merged_gpu.export_pixels(shifted.data(),{deep,0,deep},view,255,width,height)
            || merged_gpu.blur_runs!=2 || merged_gpu.recovered_tiles || merged_gpu.command_pages<2) return false;
        for (int x=0;x<width-offset;++x)
            if (abs(value(shifted,x)-value(base,x+offset))>2) return false;
        return true;
    };
    if (!deep_draw(0) || !deep_draw(37) || !merged_gpu.reused_blur) return false;
    merged_gpu.field_page_limit=0;
    view.anchor={640,16};
    // The deepest child cannot fit a single 512px halo in native scratch.
    auto lone=std::make_shared<mlt::Scene>(*deep);
    auto huge=std::make_shared<mlt::Stroke>(*blur);
    huge->brush.radius=1024;
    if (!huge->prepare()) return false;
    lone->strokes={fill,huge};
    if (!draw(lone,shifted) || abs(value(shifted,640)-128)>6) return false;
    if (!draw(chain,base)) return false;
    view.anchor.x-=37;
    if (!draw(chain,shifted) || !offscreen.compute.reused_blur) return false;
    for (int x=0;x<width-37;++x)
        if (abs(value(shifted,x)-value(base,x+37))>1) return false;
    auto edited=std::make_shared<mlt::Scene>(*chain);
    auto dark=std::make_shared<mlt::Stroke>(*fill);
    dark->brush.rgba=255;
    edited->strokes[0]=dark;
    if (!draw(edited,shifted) || offscreen.compute.reused_blur || value(shifted,603)!=0) return false;

    // Packed editor snapshots append live ink after a merged child.
    // The field survives pen movement but must track changes to the child.
    {
        auto packed=std::make_shared<mlt::Scene>(*chain);
        packed->layers[0].depth=1;
        packed->layers[0].limit=packed->strokes.size();
        packed->layers.push_back({1});
        auto& root=packed->layers.back();
        root.first=root.limit=packed->strokes.size();
        if (!draw(packed,base)) return false;
        auto ink=std::make_shared<mlt::Stroke>(*dark);
        ink->layer=1;
        auto live=std::make_shared<mlt::Scene>(*packed);
        live->strokes.push_back(ink);
        ++live->layers.back().limit;
        if (!draw(live,shifted) || !merged_gpu.reused_blur || shifted==base) return false;
        auto changed=std::make_shared<mlt::Scene>(*live);
        changed->strokes[0]=dark;
        if (!draw(changed,base) || merged_gpu.reused_blur || shifted==base) return false;
        if (!draw(live,base) || merged_gpu.reused_blur || shifted!=base) return false;

        // Add a separate, translucent top layer. Compare a live stroke
        // restored from both planes with an independent full replay.
        auto backdrop=std::make_shared<mlt::Scene>(*packed);
        backdrop->layers.push_back({2,{},.65f});
        backdrop->layers.back().first=backdrop->layers.back().limit=backdrop->strokes.size();
        auto pen=std::make_shared<mlt::Stroke>(*ink);
        pen->layer=2;
        auto painted=std::make_shared<mlt::Scene>(*backdrop);
        painted->strokes.push_back(pen);
        ++painted->layers.back().limit;
        if (!draw(painted,base) || !draw(chain,shifted)) return false;
        if (!merged_gpu.prepare({backdrop,0,backdrop},view,255,width,height,nullptr)
            || !merged_gpu.prepare({painted,0,painted},view,255,width,height,nullptr,true)
            || !merged_gpu.reused_paint() || merged_gpu.recovered_tiles
            || !merged_gpu.read(shifted.data()) || shifted!=base) return false;
    }

    // Interleaved ink breaks up shared runs. Replaying six separate
    // 128px kernels must not multiply the halo cost on every native tile.
    auto local=std::make_shared<mlt::Scene>();
    auto tip=std::make_shared<mlt::Stroke>(*blur);
    tip->brush.radius=256;
    auto distant=std::make_shared<mlt::Stroke>();
    distant->samples.push_back({{8192,8192}});
    distant->brush.radius=5;
    if (!tip->prepare() || !distant->prepare()) return false;
    local->strokes.push_back(fill);
    for (int i=0;i<6;++i) {
        local->strokes.push_back(tip);
        local->strokes.push_back(distant);
    }
    // Reuse the surface from the preceding smaller export. A stale grid
    // would split this crop into several short strips.
    auto replay_local=[&](std::vector<u8>& pixels) {
        auto& gpu=offscreen.compute;
        if (!gpu.export_pixels(pixels.data(),{local,0,local},view,255,width,height)) return false;
        fprintf(stderr,"Interleaved blur at %lld: %llu padded pixels, %u fields, center %d\n",
            (long long)view.anchor.x,(unsigned long long)gpu.native_pixels.load(),gpu.blur_runs,
            value(pixels,int(view.anchor.x)));
        return !gpu.blur_runs && !gpu.recovered_tiles && gpu.native_pixels>0
            && gpu.native_pixels<=2ull*(1024+640)*(height+640);
    };
    view.anchor={640,16};
    if (!replay_local(base) || abs(value(base,640)-128)>5) return false;
    view.anchor.x-=37;
    if (!replay_local(shifted)) return false;
    for (int x=0;x<width-37;++x)
        if (abs(value(shifted,x)-value(base,x+37))>2) {
            fprintf(stderr,"Interleaved blur crop mismatch at %d: %d vs %d\n",
                    x,value(shifted,x),value(base,x+37));
            return false;
        }

    // Repeated small kernels can diffuse farther than the local halo.
    // The shared grid must give the same pixels after a translated crop.
    auto narrow=std::make_shared<mlt::Scene>();
    auto narrow_tip=std::make_shared<mlt::Stroke>(*blur);
    narrow_tip->brush.radius=96;
    if (!narrow_tip->prepare()) return false;
    narrow->strokes.push_back(fill);
    narrow->strokes.insert(narrow->strokes.end(),32,narrow_tip);
    view.anchor={640,16};
    if (!draw(narrow,base) || abs(value(base,640)-128)>10) return false;
    view.anchor.x-=37;
    if (!draw(narrow,shifted)) return false;
    for (int x=0;x<width-37;++x)
        if (abs(value(shifted,x)-value(base,x+37))>1) return false;

    // Eight overlapping 48px kernels exceed the local dependency
    // margin even though their combined variance is modest.
    auto medium=std::make_shared<mlt::Scene>();
    medium->strokes.push_back(fill);
    medium->strokes.insert(medium->strokes.end(),8,narrow_tip);
    view.anchor={640,16};
    if (!draw(medium,base) || abs(value(base,640)-128)>10) return false;
    view.anchor.x-=37;
    if (!draw(medium,shifted)) return false;
    for (int x=0;x<width-37;++x)
        if (abs(value(shifted,x)-value(base,x+37))>1) return false;

    // A 16px kernel needs spacing <=4. Adding two isolated 512px
    // kernels makes that common grid exceed the replay sample budget.
    // The wide fields must survive, including across an opacity filter
    // that uses the expanded workspace and a translated export crop.
    auto pressure=std::make_shared<mlt::Scene>();
    auto fine=std::make_shared<mlt::Stroke>(*blur);
    fine->brush.radius=32;
    fine->samples.front().point={0,400};
    auto broad=std::make_shared<mlt::Stroke>(*blur);
    broad->brush.radius=1024;
    auto smooth=std::make_shared<mlt::Stroke>(*broad);
    smooth->brush.mode=mlt::PaintMode::smooth_opacity;
    smooth->brush.continuous=true;
    if (!fine->prepare() || !broad->prepare() || !smooth->prepare()) return false;
    pressure->strokes={fill};
    pressure->strokes.insert(pressure->strokes.end(),226,fine);
    pressure->strokes.insert(pressure->strokes.end(),{broad,smooth,smooth,broad});
    auto partitioned=[&](std::vector<u8>& pixels) {
        auto& gpu=offscreen.compute;
        if (!gpu.export_pixels(pixels.data(),{pressure,0,pressure},view,255,width,height)) return false;
        fprintf(stderr,"Partitioned blur: %u fields, %llu padded pixels, center %d\n",
                gpu.blur_runs,(unsigned long long)gpu.native_pixels.load(),value(pixels,int(view.anchor.x)));
        return gpu.blur_runs==2 && !gpu.recovered_tiles && gpu.native_pixels<8000000
            && abs(value(pixels,int(view.anchor.x))-128)<12;
    };
    view.anchor={640,16};
    if (!partitioned(base)) return false;
    view.anchor.x-=37;
    if (!partitioned(shifted)) return false;
    for (int x=0;x<width-37;++x)
        if (abs(value(shifted,x)-value(base,x+37))>2) return false;

    // Two independent layers, each with a masked Gaussian and spectral
    // chain. Translate a fresh export so a cached view cannot hide seams.
    auto mixed=std::make_shared<mlt::Scene>();
    mixed->layers.emplace_back();
    mixed->layers.back().id=1;
    mixed->layers.back().opacity=0.5f;
    for (unsigned id:{0u,1u}) {
        auto source=std::make_shared<mlt::Stroke>(*fill);
        source->layer=id;
        source->brush.rgba=id ? 0xff0000ff : 0x00ff00ff;
        mixed->strokes.push_back(source);
        for (int j=0;j<4;++j) {
            auto filter=std::make_shared<mlt::Stroke>(*blur);
            filter->layer=id;
            if (j%2) filter->brush.mode=mlt::PaintMode::spectral_blur;
            int edge=j==3 ? 81 : 107;
            filter->masks.push_back({{{-300,-500},{edge,-500},{edge,500},{-300,500}}});
            if (!filter->prepare()) return false;
            mixed->strokes.push_back(filter);
        }
    }
    for (int zoom:{1,2}) {
        view.units_per_pixel=zoom;
        view.anchor={640,16};
        PortableCanvas fresh;
        if (!fresh.init_compute(false)) return false;
        auto export_mixed=[&](mlt::ComputeCanvas& gpu,std::vector<u8>& result) {
            return gpu.export_pixels(result.data(),{mixed,0,mixed},view,255,width,height)
                && gpu.blur_runs==4 && !gpu.recovered_tiles;
        };
        if (!export_mixed(offscreen.compute,base)) return false;
        fresh.compute.field_page_limit=1;
        view.anchor.x-=37;
        if (!export_mixed(fresh.compute,shifted) || fresh.compute.command_pages<4) return false;
        for (int x=0;x<width-37;++x) for (int c=0;c<4;++c) {
            int i=4*(16*width+x)+c;
            if (abs(int(shifted[i])-base[i+37*4])>2) return false;
        }
        if (value(base,640)<20 || base[4*(16*width+640)+1]<20 || value(base,640+108/zoom)>0) return false;
        // Replay the same layers through a merged parent. Both masked
        // chains must write to their child slots, preserving parent alpha.
        auto grouped=std::make_shared<mlt::Scene>(*mixed);
        for (auto& l:grouped->layers) l.depth=1;
        grouped->layers.emplace_back();
        grouped->layers.back().id=2;
        view.anchor.x=640;
        auto& gpu=offscreen.compute;
        if (!gpu.export_pixels(shifted.data(),{grouped,0,grouped},view,255,width,height)
            || gpu.blur_runs!=4 || gpu.reused_blur || gpu.recovered_tiles) return false;
        for (size_t i=0;i<base.size();++i)
            if (abs(int(shifted[i])-int(base[i]))>2) return false;
    }
    return true;
}

static bool test_portable_effects(Milton* m,int size)
{
    auto* r = m->renderer;
    auto& state = *r->portable;
    auto& v = vulkan_presenter;
    auto render = [&]() { return render_portable_canvas(m,1); };
    auto pixel = [&](int x,int y,int channel) {
        if (!v.draw_canvas()) return false;
        auto* surface = SDL_RenderReadPixels(v.renderer,nullptr);
        Uint8 c[4]{};
        bool ok = surface && SDL_ReadSurfacePixel(surface,x,y,c,c+1,c+2,c+3)
            && c[channel]>230 && c[(channel+1)%3]<20;
        SDL_DestroySurface(surface);
        return ok;
    };
    const u8* sampled = nullptr;
    CanvasView view{};
    auto sample = [&]() { return gpu_get_last_rendered_canvas(r,&sampled,&view); };
    int y = size-10;
    const u64 budget = size*size*16;
    gpu_set_navigation_cache_budget(r,budget);
    gpu_set_replay_options(r,budget,true);
#define VK_CHECK(expr) do { if (!(expr)) { fprintf(stderr,"Vulkan check failed at %d: %s (%s)\\n",__LINE__,#expr,SDL_GetError()); return false; } } while (0)
    VK_CHECK(sample() && sampled[(y*size+40)*4+1]>240);

    m->view->pan_center.x = 12;
    m->render_settings.navigation_preview = true;
    VK_CHECK(render() && !v.projections.empty() && !sample() && pixel(28,y,1));
    m->render_settings.navigation_preview = false;
    auto settle = [&](i64 scale) {
        auto deadline = SDL_GetTicks()+10000;
        do {
            SDL_Delay(1);
            if (!render_portable_canvas(m,scale)) return false;
        } while (gpu_canvas_rendering(r) && SDL_GetTicks()<deadline);
        return !gpu_canvas_rendering(r) && state.gpu && v.projections.empty() && sample();
    };
    VK_CHECK(gpu_canvas_rendering(r) && gpu_tile_cache_pending(r));
    VK_CHECK(settle(1) && state.navigation.bytes && pixel(28,y,1));
    m->view->pan_center.x = 0;
    VK_CHECK(render() && state.navigation.hits==1 && sample() && sampled[(y*size+40)*4+1]>240);
    VK_CHECK(pixel(40,y,1));

    // Interrupt an in-flight redraw with a jump to maximum zoom-out.
    // The old result must not become the sampled view.
    const i64 far_scale = i64(VIEW_SCALE_LIMIT)*MLT_RESOLUTION_DEEP;
    VK_CHECK(render_portable_canvas(m,2) && r->portable_pending && !sample());
    VK_CHECK(render_portable_canvas(m,far_scale) && !sample() && !v.projections.empty());
    VK_CHECK(settle(far_scale) && view.scale==far_scale);
    VK_CHECK(settle(1) && view.scale==1 && pixel(40,y,1));
    // A near-scale retained view must win over a newer overview even
    // during rotation, when the projected corners expose older images.
    VK_CHECK(settle(4) && settle(16));
    m->view->angle=0.08f;
    VK_CHECK(render_portable_canvas(m,3) && state.replay && !v.projections.empty());
    VK_CHECK(v.projections.back().scale_error<1.34);
    for (const auto& quad:v.projections) {
        SDL_ScaleMode mode{};
        VK_CHECK(SDL_GetTextureScaleMode(quad.texture,&mode) && mode==SDL_SCALEMODE_LINEAR);
    }
    m->view->angle=0;
    VK_CHECK(settle(1) && pixel(40,y,1));

    auto& strokes = m->canvas->working_layer->strokes;
    Stroke extra = *get(&strokes,0);
    v2l point{75,y};
    extra.points = &point;
    extra.id = 23;
    push(&strokes,extra);
    VK_CHECK(render() && r->portable_pending && !sample() && pixel(75,y,0));
    std::vector<u8> export_pixels(size*size*4);
    VK_CHECK(portable_export(m,export_pixels.data(),*m->view,1)
        && export_pixels[(y*size+75)*4+1]>240 && !sample());
    VK_CHECK(settle(1) && pixel(75,y,1) && state.history.bytes);
    pop(&strokes);
    VK_CHECK(render() && state.history.hits==1 && pixel(75,y,0) && sample());
    Selection move{};
    SelItem item{};
    item.index=1;
    move.n=1;
    move.active=true;
    move.items=&item;
    move.layer_id=m->canvas->working_layer->id;
    m->selection=&move;
    push(&strokes,extra);
    VK_CHECK(settle(1) && pixel(75,y,1));
    VK_CHECK(gpu_prepare_selection(m,true));
    auto cut_ready=SDL_GetTicks()+10000;
    do {
        VK_CHECK(render());
        SDL_Delay(1);
    } while (r->portable_pending && SDL_GetTicks()<cut_ready);
    auto cut=state.frame.source.scene;
    for (int x : {96,112,96}) {
        point.x=x;
        ++get(&strokes,1)->content_revision;
        VK_CHECK(render() && !r->portable_pending && state.frame.source.scene==cut && !sample());
        VK_CHECK(pixel(40,y,1) && pixel(75,y,0) && pixel(x,y,1));
    }
    VK_CHECK(gpu_prepare_selection(m,false) && settle(1) && !v.moving && pixel(96,y,1));
    VK_CHECK(gpu_prepare_selection(m,true));
    point.x=70;
    ++get(&strokes,1)->content_revision;
    VK_CHECK(render());
    point.x=96;
    ++get(&strokes,1)->content_revision;
    VK_CHECK(gpu_prepare_selection(m,false) && settle(1) && !v.moving && pixel(96,y,1) && pixel(70,y,0));
    m->selection=nullptr;
    pop(&strokes);
    VK_CHECK(settle(1));
    // Start beyond the viewport with overlapping filter dependencies.
    // A warm pan must be sampleable immediately, including the new edge.
    PlatformState platform{};
    m->platform=&platform;
    auto* layer=m->canvas->working_layer;
    // Unvisited pixels beyond the native strips must be visible on
    // the first pan frame, but never sampleable until replay completes.
    gpu_set_navigation_cache_budget(r,64ull<<20);
    v2l marks[]={{size+40,y},{6*size+40,y}};
    for (auto& mark:marks) {
        Stroke dot=*get(&layer->strokes,0);
        dot.points=&mark;
        dot.id=701+mark.x;
        dot.brush.radius=12;
        push(&layer->strokes,dot);
    }
    VK_CHECK(settle(1));
    auto& overview=state.overview;
    overview.due=SDL_GetTicks();
    auto ready=SDL_GetTicks()+10000;
    do {
        VK_CHECK(render() && sample());
        SDL_Delay(1);
    } while (overview.job && SDL_GetTicks()<ready);
    VK_CHECK(overview.local && overview.world && !overview.job);
    for (int distance:{size,6*size}) {
        m->view->pan_center.x=distance;
        VK_CHECK(render() && state.replay && !sample() && pixel(40,y,1));
        VK_CHECK(settle(1) && pixel(40,y,1));
    }
    m->view->pan_center.x=0;
    pop(&layer->strokes);
    pop(&layer->strokes);
    VK_CHECK(settle(1) && !overview.local && !overview.world);
    gpu_set_navigation_cache_budget(r,budget);
    Stroke edge=*get(&layer->strokes,0);
    v2l tip{size+3,size/2};
    edge.points=&tip;
    edge.id=501;
    push(&layer->strokes,edge);
    edge.flags=StrokeFlag_BLUR;
    for (int i=0;i<3;++i) {
        ++edge.id;
        push(&layer->strokes,edge);
    }
    LayerEffect effect{};
    effect.type=LayerEffectType_BLUR;
    effect.enabled=true;
    effect.blur.original_scale=1;
    effect.blur.kernel_size=4;
    layer->effects=&effect;
    auto warm = [&]() {
        state.margin.due=SDL_GetTicks();
        auto deadline=SDL_GetTicks()+10000;
        do {
            if (!render() || !sample() || r->portable_pending) return false;
            SDL_Delay(1);
        } while (state.margin.job && SDL_GetTicks()<deadline);
        return state.margin.image && !state.margin.job && !state.margin.due;
    };
    VK_CHECK(settle(1) && platform.wake_after_ms && warm());
    int distance=PortableMargin::padding(size,size);
    VK_CHECK(PortableMargin::fit(7680,4320,64ull<<20)==256);
    int reduced=PortableMargin::fit(3840,2160,4ull<<20);
    VK_CHECK(reduced>0 && reduced<256 && PortableMargin::bytes(3840,2160,reduced)<=(4ull<<20));
    std::vector<u8> reference(size*size*4);
    for (int step : {distance-1,distance+6}) {
        m->view->pan_center.x=step;
        VK_CHECK(render() && !state.replay && !r->portable_pending && sample());
        VK_CHECK(sampled[4*((size/2)*size+size+3-step)+1]>5);
        // Check both stages independently. Sampling reads unfiltered paint.
        // The displayed crop and exported image include the edge pass.
        PortableCanvas raw;
        auto bg=m->view->background_color;
        VK_CHECK(raw.init_compute(r->portable_precision)
            && raw.compute.export_pixels(reference.data(),raw.snapshot(m),canvas_viewport(*m->view,1),
                framework_rgba(bg.r,bg.g,bg.b,1),size,size));
        for (size_t i=0;i<reference.size();++i)
            VK_CHECK(abs(int(sampled[i])-reference[i])<=2);
        // Use identical inputs for the two FXAA implementations. The
        // high-precision cache dithers relative to each strip's origin,
        // which can change which side of a contrast threshold wins.
        VK_CHECK(SDL_UpdateTexture(v.canvas,nullptr,reference.data(),size*4));
        v.show_computed=false;
        bool drawn=v.draw_canvas();
        v.show_computed=true;
        VK_CHECK(drawn && portable_export(m,reference.data(),*m->view,1));
        auto* surface=SDL_RenderReadPixels(v.renderer,nullptr);
        VK_CHECK(surface);
        bool match=SDL_ConvertPixels(size,size,surface->format,surface->pixels,surface->pitch,
                                     SDL_PIXELFORMAT_RGBA32,export_pixels.data(),size*4);
        SDL_DestroySurface(surface);
        VK_CHECK(match);
        for (size_t i=0;i<reference.size();++i)
            if(abs(int(export_pixels[i])-reference[i])>2) {
                fprintf(stderr,"Pan %d size %d at %zu raw %d draw %d export %d\n",step,size,i,sampled[i],export_pixels[i],reference[i]);
                return false;
            }
        VK_CHECK(warm());
    }
    VK_CHECK(render() && !state.margin.job && !state.margin.due);
    layer->effects=nullptr;
    for (int i=0;i<4;++i) pop(&layer->strokes);
    m->view->pan_center.x=0;
    VK_CHECK(settle(1) && !state.margin.image && warm());
    m->view->pan_center.x=distance;
    VK_CHECK(render() && sample());
    state.margin.due=SDL_GetTicks();
    VK_CHECK(render() && state.margin.job);
    m->view->pan_center.x=0;
    m->platform=nullptr;
    VK_CHECK(settle(1) && !state.margin.job && !state.margin.image);

    // The saved drawing that exposed this issue has a rotated camera.
    // Check small repeated drags with a mirrored, rotated view as well.
    auto gui=std::make_unique<MiltonGui>();
    gui->scale=1;
    m->gui=gui.get();
    m->platform=&platform;
    m->view->flipped=true;
    m->view->angle=0.09428588f;
    m->view->scale=31759;
    VK_CHECK(settle(31759));
    state.margin.due=SDL_GetTicks();
    VK_CHECK(render_portable_canvas(m,31759) && state.margin.job);
    auto until=SDL_GetTicks()+10000;
    while (state.margin.job && SDL_GetTicks()<until) {
        SDL_Delay(1);
        VK_CHECK(render_portable_canvas(m,31759));
    }
    VK_CHECK(state.margin.image);
    for (int i=0;i<20;++i) {
        milton_resize_and_pan(m,{1,-1},{size,size});
        VK_CHECK(render_portable_canvas(m,31759) && !state.replay && sample());
    }
    // A zoom keeps the published pan strips until the replacement
    // frame arrives, even if another zoom cancels this replay.
    VK_CHECK(render_portable_canvas(m,38111) && state.replay && state.margin.image);
    VK_CHECK(state.margin.image->projection_only);
    bool strip_visible=false;
    for (auto& quad:v.projections)
        for (auto* strip:state.margin.image->textures)
            if (quad.texture==strip) strip_visible=true;
    VK_CHECK(strip_visible);
    VK_CHECK(settle(40001) && !state.margin.image);
    m->view->pan_center={};
    m->view->flipped=false;
    m->view->angle=0;
    m->view->scale=1;
    VK_CHECK(settle(1) && !state.margin.image);
    m->gui=nullptr;
    m->platform=nullptr;
    gpu_set_navigation_cache_budget(r,0);
    gpu_set_replay_options(r,0,true);
    VK_CHECK(render() && !state.navigation.bytes && !state.history.bytes);

    // The first point must be presented even when another point arrives
    // before publication. Neither preview can be used for a save.
    auto& live = m->working_stroke;
    Stroke saved = live;
    v2l path[] = {{68,y},{90,y}};
    float pressure[] = {1,1};
    live = extra;
    live.points = path;
    live.pressures = pressure;
    VK_CHECK(render() && r->portable_pending && !sample());
    live.num_points = 2;
    auto deadline = SDL_GetTicks()+10000;
    do {
        SDL_Delay(1);
        VK_CHECK(render());
    } while (state.stable && SDL_GetTicks()<deadline);
    VK_CHECK(!state.stable && r->portable_pending && !sample() && pixel(68,y,1) && pixel(90,y,0));
    VK_CHECK(settle(1) && pixel(90,y,1));
    VK_CHECK(render() && !r->portable_pending);
    // A replacement point at the same address and count invalidates the
    // previous request. Cancellation must also restore the original scene.
    path[1].x = 78;
    VK_CHECK(render() && r->portable_pending && !sample());
    path[1].x = 64;
    VK_CHECK(settle(1) && pixel(78,y,0) && pixel(90,y,0));
    path[1].x = 90;
    VK_CHECK(render() && r->portable_pending);
    live = saved;
    VK_CHECK(settle(1) && pixel(68,y,0) && pixel(40,y,1));

    // A full-quality liquefy gesture changes committed geometry. Keep
    // delivering finished edits instead of cancelling on every new dab.
    point.x=64;
    push(&strokes,extra);
    VK_CHECK(settle(1) && pixel(64,y,1));
    gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_EDIT | RenderBackendFlags_LOCAL_STROKE_HISTORY);
    point.x=84;
    ++get(&strokes,1)->content_revision;
    VK_CHECK(render() && r->portable_pending && pixel(40,y,1) && pixel(64,y,1));
    auto first_edit=state.replay->request.source.scene;
    point.x=108;
    ++get(&strokes,1)->content_revision;
    deadline=SDL_GetTicks()+10000;
    do {
        SDL_Delay(1);
        VK_CHECK(render() && !v.show_warp && pixel(40,y,1));
    } while (state.frame.source.scene.get()!=first_edit.get() && r->portable_pending && SDL_GetTicks()<deadline);
    VK_CHECK(r->portable_pending && pixel(84,y,1) && !sample());
    gpu_reset_render_flags(r,0);
    VK_CHECK(settle(1) && pixel(108,y,1) && pixel(84,y,0) && pixel(40,y,1));
    pop(&strokes);
    VK_CHECK(settle(1));
    gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_DRAG);
    // A margin refill can still own the rasterizer when contact starts.
    // The published center must remain usable by the independent warp.
    state.margin.job=std::make_unique<PortableMargin::Job>();
    std::vector<u8> original(size*size*4),warped(original.size());
    VK_CHECK(state.compute.read(original.data(),v.current()));
    for (int n:{31,32,33,65}) {
        for (int i=0;i<n;++i)
            gpu_queue_liquefy_preview(r,{40+i*0.25f,float(y)},{0.25f,0},14);
        VK_CHECK(render() && v.show_warp && pixel(40+n/4,y,1));
        if (state.margin.job) {
            VK_CHECK(state.margin.job->stop.load());
            state.margin.job.reset();
        }
        VK_CHECK(state.compute.read(warped.data(),v.warp));
        for (int row=0;row<size;++row) for (int x=0;x<size;++x) {
            if (abs(row-y)<17 && x>=24 && x<=56+16) continue;
            size_t offset=4*(row*size+x);
            VK_CHECK(!memcmp(&original[offset],&warped[offset],4));
        }
        gpu_clear_liquefy_preview(r);
        VK_CHECK(state.compute.read(warped.data(),v.current()) && warped==original);
    }
    gpu_queue_liquefy_preview(r,{40,float(y)},{16,0},48);
    VK_CHECK(render() && v.show_warp && !sample() && pixel(56,y,1));
    gpu_queue_liquefy_preview(r,{56,float(y)},{12,0},48);
    VK_CHECK(render() && pixel(68,y,1));
    gpu_reset_render_flags(r,0);
    VK_CHECK(render() && !v.show_warp && sample() && pixel(40,y,1) && pixel(68,y,0));

    // Commit a real multi-batch gesture, then undo through selection
    // history. Check every channel of the restored GPU image.
    {
        Selection selection{};
        MiltonSettings settings{};
        auto previous_mode=m->current_mode;
        m->selection=&selection;
        m->settings=&settings;
        m->canvas->arena=arena_init(1024*1024);
        settings.liquefy_fast_preview=true;
        m->current_mode=MiltonMode::LIQUEFY;
        m->liquefy_strength=100;
        m->liquefy_radius=8;
        auto* mark=get(&strokes,0);
        mark->bounding_rect=bounding_box_for_stroke(mark);
        MiltonInput input{};
        input.input_count=2;
        input.points[0]={40,y};
        input.points[1]={108,y};
        liquefy_input(m,&input);
        VK_CHECK(r->liquefy_preview_dabs.count>32);
        gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_DRAG);
        // The raster preview stretches the original dot along the drag.
        // The vector commit instead moves its center to the endpoint.
        VK_CHECK(render() && v.show_warp && state.compute.read(warped.data(),v.warp));
        int last_green=0;
        for (int x=0;x<size;++x)
            if (warped[4*(y*size+x)+1]>127) last_green=x;
        printf("Vulkan drag preview extends to %d, target 108\n",last_green);
        VK_CHECK(last_green>=104 && last_green<=110);
        VK_CHECK(!memcmp(original.data(),warped.data(),size_t(y-12)*size*4));
        auto refresh=liquefy_refresh_deadline(m);
        input.input_count=1;
        input.points[0]={108,y};
        liquefy_input(m,&input);
        VK_CHECK(refresh && selection.liquefy_refresh_at==refresh);
        gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_SETTLE | RenderBackendFlags_LOCAL_STROKE_HISTORY);
        VK_CHECK(render() && v.show_warp && r->portable_pending);
        VK_CHECK(settle(1) && !v.show_warp && pixel(108,y,1) && pixel(40,y,0));
        VK_CHECK(liquefy_active(m) && !selection.undo.count);
        // Resume from the corrected frame and interrupt a second correction.
        gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_DRAG);
        input.points[0]={100,y};
        liquefy_input(m,&input);
        VK_CHECK(render() && v.show_warp);
        gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_SETTLE);
        VK_CHECK(render() && r->portable_pending && v.show_warp);
        gpu_reset_render_flags(r,RenderBackendFlags_LIQUEFY_DRAG);
        input.points[0]={96,y};
        LayerEffect effect{};
        effect.type=LayerEffectType_BLUR;
        effect.enabled=true;
        effect.blur.original_scale=1;
        effect.blur.kernel_size=3;
        auto* layer=m->canvas->working_layer;
        auto* previous_effects=layer->effects;
        layer->effects=&effect;
        liquefy_input(m,&input);
        VK_CHECK(selection.liquefy_defer_refresh && !liquefy_refresh_deadline(m));
        layer->effects=previous_effects;
        // Leaving expensive content cannot make the pending replay cheaper.
        input.points[0]={94,y};
        liquefy_input(m,&input);
        VK_CHECK(!liquefy_refresh_deadline(m));
        deadline=SDL_GetTicks()+10000;
        do {
            VK_CHECK(render() && v.show_warp);
            SDL_Delay(1);
        } while (r->portable_pending && SDL_GetTicks()<deadline);
        VK_CHECK(!r->portable_pending && !r->liquefy_preview_dabs.count);
        VK_CHECK(liquefy_finish(m) && !selection.liquefy_refresh_at);
        gpu_reset_render_flags(r,0);
        VK_CHECK(render() && r->portable_pending && v.show_warp);
        VK_CHECK(settle(1) && !v.show_warp && pixel(94,y,1));
        VK_CHECK(selection_undo_op(m));
        gpu_reset_render_flags(r,RenderBackendFlags_LOCAL_STROKE_HISTORY);
        VK_CHECK(settle(1) && state.compute.read(warped.data(),v.current()) && warped==original);
        gpu_reset_render_flags(r,0);
        selection_reset(m);
        release(&selection.undo);
        release(&selection.redo);
        release(&m->canvas->history);
        arena_free(&m->canvas->arena);
        m->settings=nullptr;
        m->selection=nullptr;
        m->current_mode=previous_mode;
    }
    const u8 blue[] = {0,0,255,255};
    gpu_begin_open_preview(r,*m->view,{size,size},{1,1},blue);
    VK_CHECK(render() && gpu_open_preview_active(r) && pixel(5,5,2));
    gpu_open_preview_presented(r);
    u32 start = r->opening.started;
    gpu_draw_open_preview(r,start+599);
    VK_CHECK(!r->opening.started_fade);
    gpu_draw_open_preview(r,start+600);
    VK_CHECK(r->opening.started_fade && sample() && sampled[0]==255);
    gpu_draw_open_preview(r,start+800);
    VK_CHECK(!gpu_open_preview_active(r) && pixel(5,5,0));
    gpu_begin_open_preview(r,*m->view,{size,size},{1,1},blue);
    gpu_reset_render_flags(r,RenderBackendFlags_HISTORY_CHANGED);
    VK_CHECK(render() && !gpu_open_preview_active(r));
    gpu_reset_render_flags(r,0);

    // Open with a fresh renderer. Simulate a long replay without relying
    // on the speed of the test machine or sampling an unfinished canvas.
    const u8 stripe[] = {255,0,0,255,0,0,255,255};
    for (int attempt=0;attempt<2;++attempt) {
        gpu_clear_tile_cache(r);
        CanvasView restored=*m->view;
        if (!attempt) restored.screen_size.w+=32;
        gpu_begin_open_preview(r,restored,{size,size},{2,1},stripe);
        VK_CHECK(render() && r->opening.replay_pending && v.draw_canvas());
        auto* surface = SDL_RenderReadPixels(v.renderer,nullptr);
        Uint8 c[4]{};
        bool blurred = surface && SDL_ReadSurfacePixel(surface,1,1,c,c+1,c+2,c+3)
            && c[0]>170 && c[0]<210 && c[2]>45 && c[2]<85;
        SDL_DestroySurface(surface);
        VK_CHECK(blurred);
        gpu_open_preview_presented(r);
        VK_CHECK(render() && r->portable->replay && !sample());
        gpu_draw_open_preview(r,r->opening.started+1200);
        VK_CHECK(!r->opening.started_fade && v.progress>0 && v.progress<1);
        if (!attempt) {
            gpu_cancel_open_preview(r);
            gpu_clear_tile_cache(r);
            continue;
        }
        auto deadline = SDL_GetTicks()+10000;
        while (r->opening.replay_pending && SDL_GetTicks()<deadline) {
            SDL_Delay(1);
            VK_CHECK(render());
        }
        VK_CHECK(!r->opening.replay_pending && sample() && r->portable->gpu);
        gpu_draw_open_preview(r,r->opening.started+2000);
        gpu_draw_open_preview(r,r->opening.started+2200);
        VK_CHECK(!gpu_open_preview_active(r) && pixel(40,y,1));
    }
#undef VK_CHECK
    return true;
}

// An opaque blue fill on black has no green contrast. Its sloped edge
// must still receive fractional coverage on screen and in a transparent
// export. Keep interior samples sharp and straight-alpha colors saturated.
static bool test_vulkan_edges(int size)
{
    auto& v=vulkan_presenter;
    auto scene=std::make_shared<mlt::Scene>();
    auto fill=std::make_shared<mlt::Stroke>();
    fill->brush.mode=mlt::PaintMode::fill;
    fill->brush.rgba=0x0000ffff;
    fill->centered_mask=true;
    fill->samples.push_back({{0,0}});
    fill->masks.push_back({{{0,0},{size,0},{size,90},{0,26}}});
    if (!fill->prepare()) return false;
    scene->strokes.push_back(fill);
    mlt::Snapshot snap{scene,0,scene};
    mlt::Viewport view{};
    view.units_per_pixel=1;
    PortableCanvas state;
    std::vector<u8> pixels(size*size*4);
    if (!state.init_compute(false,true)
        || !state.compute.export_pixels(pixels.data(),snap,view,255,size,size)
        || !SDL_UpdateTexture(v.canvas,nullptr,pixels.data(),4*size)
        || !v.draw_canvas()) return false;
    auto* surface=SDL_RenderReadPixels(v.renderer,nullptr);
    if (!surface) return false;
    int partial=0;
    bool ok=true;
    for (int x=8;x<size-8;++x) for (int y=0;y<size;++y) {
        u8 c[4];
        if (!SDL_ReadSurfacePixel(surface,x,y,c,c+1,c+2,c+3)) { ok=false; continue; }
        if (y<20 && c[2]!=255) ok=false;
        if (y>95 && c[2]!=0) ok=false;
        if (c[2]>0 && c[2]<255) ++partial;
    }
    SDL_DestroySurface(surface);
    if (!ok || partial<32 || !state.compute.export_pixels(pixels.data(),snap,view,0,size,size,
        &state.finish,size,size,size,size,0,0,true) || state.compute.recovered_tiles) return false;
    partial=0;
    for (size_t i=0;i<pixels.size();i+=4) if (pixels[i+3] && pixels[i+3]<255) {
        if (pixels[i+2]!=255) return false;
        ++partial;
    }
    return partial>=32;
}

// With a fully saturated hue, the brightest channel over black and
// darkest channel over white both measure the ring's actual coverage.
static bool test_vulkan_picker(int size)
{
    auto& v=vulkan_presenter;
    int center=size/2;
    MiltonGui gui{};
    gui.scale=1;
    gui.picker.data.hsv={0,.5f,.75f};
    gui_hud_picker_open(&gui,{center,center},{size,size});
    const auto& p=gui.hud;
    ImGui::GetIO().DisplaySize=ImVec2(float(size),float(size));
    for (bool hud:{false,true}) for (bool light:{false,true}) {
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui::NewFrame();
        auto* draw=ImGui::GetForegroundDrawList();
        draw->AddRectFilled({0,0},ImGui::GetIO().DisplaySize,light ? IM_COL32_WHITE : IM_COL32_BLACK);
        draw_sdl_picker(draw,p,hud);
        ImGui::Render();
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),v.renderer);
        auto* pixels=SDL_RenderReadPixels(v.renderer,nullptr);
        if (!pixels) return false;
        bool ok=true;
        // The open gap between triangle and wheel must show the canvas.
        Uint8 red,green,blue,alpha;
        int background=light ? 255 : 0;
        ok=SDL_ReadSurfacePixel(pixels,center,center+center/2,&red,&green,&blue,&alpha)
            && red==background && green==background && blue==background;
        int inner=0,outer=0;
        for (int x=center/2;x<3*center/2;++x) for (int y=center;y<size;++y) {
            float distance=std::hypot(x+.5f-center,y+.5f-center);
            float edge=p.wheel_half_width-std::abs(distance-p.wheel_radius);
            if (distance<p.wheel_radius-p.wheel_half_width-2) continue;
            Uint8 r,g,b,a;
            if (!SDL_ReadSurfacePixel(pixels,x,y,&r,&g,&b,&a)) { ok=false; continue; }
            int coverage=light ? 255-min(r,min(g,b)) : max(r,max(g,b));
            int solid=hud ? 204 : 255;
            if (edge>1 && abs(coverage-solid)>3) ok=false;
            if (edge<-1 && coverage>1) ok=false;
            if (coverage>8 && coverage<solid-8) {
                if (distance<p.wheel_radius) ++inner;
                else ++outer;
            }
        }
        SDL_DestroySurface(pixels);
        if (!ok || inner<center/3 || outer<center/3) {
            fprintf(stderr,"Picker %d hud=%d light=%d inner=%d outer=%d coverage=%d\n",
                    size,hud,light,inner,outer,ok);
            return false;
        }
    }
    return true;
}

// Exercise Vulkan without a GL context independently of user files and settings.
static bool test_vulkan_presenter(bool check_gl_restart = true)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    EditorPresentation display;
    bool ok = display.try_open(mlt::GraphicsBackend::Vulkan,128,128,SDL_WINDOW_HIDDEN) == TXT_Count;
    auto* window = display.window;
    auto& v = vulkan_presenter;
    ok = ok && !display.context && !display.drawable && !SDL_GL_GetCurrentContext();
    if (ok) ImGui::GetIO().IniFilename = nullptr;
    if (ok) {
        // Two independent canvases borrow the same precision-specific
        // pipelines but own their work buffers and textures.
        v.prewarm(true);
        PortableCanvas first,second;
        ok=first.init_compute(true) && second.init_compute(true)
            && v.pipelines.creations==2;
    }
    if (ok) ok = test_vulkan_tiles() && test_vulkan_blur_scale();
    for (int size : {128,192}) {
        if (!ok) break;
        ok = SDL_SetWindowSize(window,size,size) && SDL_SyncWindow(window) && v.resize(size,size);
        if (!ok) break;
        // A hidden window may have no swapchain image. Read from an explicit
        // target so the check never reads beyond the previous backbuffer.
        auto* target = SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,size,size);
        ok = target && SDL_SetRenderTarget(v.renderer,target);
        if (!ok) break;
        if (size==128 && !test_vulkan_edges(size)) { fprintf(stderr,"Vulkan edge filter failed\n"); return false; }
        if (!test_vulkan_picker(size)) { fprintf(stderr,"Vulkan picker failed\n"); return false; }
        auto backend = std::make_unique<RenderBackend>();
        auto layer = std::make_unique<Layer>();
        auto editor = std::make_unique<Milton>();
        CanvasState canvas{};
        canvas.root_layer = canvas.working_layer = layer.get();
        CanvasView view{};
        view.scale = 1;
        view.screen_size = {size,size};
        view.background_color = {1,0,0};
        editor->view = &view;
        editor->canvas = &canvas;
        editor->renderer = backend.get();
        layer->flags = LayerFlags_VISIBLE;
        layer->alpha = 1;
        auto& stroke = editor->working_stroke;
        stroke.brush = default_brush();
        stroke.brush.radius = 8;
        stroke.brush.color = {0,1,0,1};
        stroke.num_points = 1;
        v2l point = {40,size-10};
        float pressure = 1;
        stroke.points = &point;
        stroke.pressures = &pressure;
        const u8* sampled = nullptr;
        CanvasView sampled_view{};
        int offset = 4*((size-10)*size+40);
        auto finish_edit = [&]() {
            auto deadline = SDL_GetTicks()+10000;
            do {
                if (!render_portable_canvas(editor.get(),1)) return false;
                if (!backend->portable_pending) return true;
                SDL_Delay(1);
            } while (SDL_GetTicks()<deadline);
            return false;
        };
        ok = gpu_init(backend.get(),&view,nullptr,size==192) && backend->portable_canvas
            && backend->portable_precision==(size==192)
            && render_portable_canvas(editor.get(),1)
            && backend->portable_pending && backend->portable->replay && v.waiting_for_canvas
            && !gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
            && v.draw_canvas() && finish_edit() && !v.waiting_for_canvas
            && backend->portable->gpu && backend->portable->sample_pending
            && gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
            && sampled[offset+1] == 255 && sampled[0] == 255;
        if (!ok) fprintf(stderr,"Size %d first stroke failed, precision %d gpu %d green %d bg %d: %s\n",size,
            backend->portable_precision,backend->portable && backend->portable->gpu,sampled ? sampled[offset+1] : -1,sampled ? sampled[0] : -1,SDL_GetError());
        if (ok) {
            // Supersede a resize before it can publish, then change the
            // background. Only the latest request can become sampleable.
            ok=v.resize(size+8,size) && render_portable_canvas(editor.get(),1)
                && backend->portable_pending && v.waiting_for_canvas
                && v.resize(size,size) && finish_edit() && !v.waiting_for_canvas;
            view.background_color={0,0,1};
            ok=ok && render_portable_canvas(editor.get(),1) && backend->portable_pending
                && !gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
                && finish_edit() && gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
                && sampled[2]==255 && sampled[0]==0;
            backend->portable->fail_launch=true;
            view.background_color={1,0,0};
            ok=ok && render_portable_canvas(editor.get(),1) && !backend->portable_pending
                && gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)
                && sampled[0]==255 && sampled[2]==0;
            backend->portable->fail_launch=false;
            if (!ok) fprintf(stderr,"Resize, background or replay launch recovery failed\n");
        }
        layer->strokes.count = 1;
        auto& committed = layer->strokes.root.data[0];
        committed = stroke;
        stroke.num_points = 0;
        committed.group_id = 1;
        LayerGroup group{};
        group.id = 1;
        group.alpha = 0.5f;
        layer->groups = &group;
        std::vector<u8> data(size*size*4);
        ok = ok && gpu_render_to_buffer(editor.get(),data.data(),1,0,0,size,size,0)
            && data[offset+1] == 255 && data[offset+3] == 128 && !data[3];
        if (!ok) fprintf(stderr,"Alpha %u color %u\n",data[offset+3],data[offset+1]);
        // Compare with CPU tiles directly, even when exports also run on GPU.
        auto compare = [&](bool expect_gpu) {
            if (!finish_edit() || backend->portable->gpu!=expect_gpu
                || !gpu_get_last_rendered_canvas(backend.get(),&sampled,&sampled_view)) return false;
            mlt::Frame reference;
            auto& frame = backend->portable->frame;
            if (!mlt::render(frame.source,frame.view,size,size,reference,nullptr,128,backend->portable_precision)) return false;
            portable_composite(reference,data.data(),view.background_color,1,{0,0,size,size});
            for (size_t i=0; i<data.size(); ++i) {
                if (abs(int(data[i])-int(sampled[i]))>2) {
                    fprintf(stderr,"Difference at %zu: CPU %u GPU %u\n",i,data[i],sampled[i]);
                    return false;
                }
            }
            return true;
        };
        ok = ok && compare(true);
        LayerEffect blur{};
        blur.type = LayerEffectType_BLUR;
        blur.enabled = true;
        blur.blur.original_scale = 1;
        blur.blur.kernel_size = 4;
        layer->effects = &blur;
        ok = ok && compare(true);
        if (ok) {
            v2i out{2*size+5,2*size+1};
            std::vector<u8> scaled(out.w*out.h*4), expected(scaled.size());
            if (size==128 && !test_export_tiles(editor.get())) return false;
            // The native export includes the final canvas edge filter.
            // The eyedropper data above intentionally precedes that pass.
            if (!portable_export(editor.get(),data.data(),view,1)) return false;
            CanvasView shifted=view;
            shifted.zoom_center.x+=7;
            std::vector<u8> fresh(data.size()), cached(data.size());
            auto* renderer=editor->renderer;
            if (!portable_export(editor.get(),fresh.data(),shifted,1)) return false;
            gpu_begin_video_frames(renderer);
            bool match=renderer->video_surface
                && portable_export(editor.get(),cached.data(),view,1) && data==cached
                && portable_export(editor.get(),cached.data(),shifted,1) && fresh==cached
                && portable_export(editor.get(),cached.data(),view,1) && data==cached;
            gpu_end_video_frames(renderer);
            if (!match || renderer->video_surface) return false;
            gpu_resample_export(data.data(),{size,size},size,size,expected.data(),out);
            ok = gpu_render_image_to_buffer(editor.get(),scaled.data(),rect_from_xywh(0,0,size,size),out,1,nullptr);
            for (size_t i=0;ok && i<scaled.size();++i) if (abs(int(scaled[i])-int(expected[i]))>3) {
                fprintf(stderr,"Native crop mismatch at %zu: GPU %u CPU %u\n",i,scaled[i],expected[i]);
                ok=false;
            }
            if (!ok) fprintf(stderr,"Image resolution export failed\n");
            ImageTiles plan;
            ok=ok && plan.init(editor.get(),rect_from_xywh(0,0,size,size),out,73);
            std::vector<u8> parts(scaled.size());
            for (int t=0;ok && t<plan.rows*plan.cols;++t) {
                int start=((t/plan.cols)*out.w+t%plan.cols)*plan.edge;
                ok=plan.render(editor.get(),t,parts.data()+start*4,out.w,1);
            }
            for (size_t i=0;ok && i<parts.size();++i) {
                if (abs(int(parts[i])-int(scaled[i]))>2) {
                    fprintf(stderr,"Export tile seam at %zu: %d vs %d\n",i,parts[i],scaled[i]);
                    ok=false;
                }
            }
            gpu_resample_export(data.data(),{size,size},size-0.25,size-0.75,expected.data(),out);
            ok = ok && portable_export(editor.get(),scaled.data(),view,1,out,size-0.25,size-0.75);
            for (size_t i=0;ok && i<scaled.size();++i) if (abs(int(scaled[i])-int(expected[i]))>3) {
                fprintf(stderr,"Scaled export mismatch at %zu: GPU %u CPU %u\n",i,scaled[i],expected[i]);
                ok = false;
            }
        }
        layer->effects = nullptr;
        stroke.num_points = 1;
        v2l center = {50,size-12};
        stroke.points = &center;
        stroke.brush.color = {0,0,0.5f,0.5f};
        stroke.brush.shape = BrushShape_RECTANGLE;
        stroke.brush.shape_aspect = 0.7f;
        stroke.brush.corner_radius = 0.5f;
        stroke.brush.shape_axis_x = 0.8f;
        stroke.brush.shape_axis_y = 0.6f;
        ok = ok && compare(true);
        stroke.flags = StrokeFlag_ERASER;
        stroke.brush.alpha = 0.5f;
        ok = ok && compare(true);
        v2l outer[] = {{25,size-30},{75,size-30},{75,size},{25,size}};
        v2l hole[] = {{41,size-16},{48,size-16},{48,size-6},{41,size-6}};
        StrokeMask mask{}, inverse{};
        mask.count = inverse.count = 4;
        mask.points = outer;
        inverse.points = hole;
        inverse.inverted = true;
        mask.parent = &inverse;
        stroke.mask = &mask;
        stroke.flags = StrokeFlag_FILL;
        ok = ok && compare(true);
        // The far vertex must be clipped without leaving the GPU.
        outer[0].x = -(1ll<<35);
        ok = ok && compare(true);
        outer[0].x = 25;
        ok = ok && compare(true);
        stroke.flags = 0;
        ok = ok && compare(true);
        stroke.mask = nullptr;
        stroke.id = 42;
        push(&layer->strokes,stroke);
        stroke.brush.shape = BrushShape_ROUND;
        stroke.brush.alpha = 0.8f;
        stroke.flags = StrokeFlag_BLUR;
        layer->effects = &blur;
        ok = ok && compare(true);
        stroke.flags |= StrokeFlag_SPECTRAL_BLUR;
        ok = ok && compare(true);
        layer->effects = nullptr;
        stroke.flags = StrokeFlag_OPACITY_SMOOTH;
        ok = ok && compare(true);
        pop(&layer->strokes);
        stroke.flags = StrokeFlag_PRESERVE_OPACITY;
        stroke.brush.shape = BrushShape_BRISTLE;
        stroke.bristles = &DEFAULT_BRISTLES;
        ok = ok && compare(true);
        stroke.num_points = 0;
        group.alpha = 1;
        ok = ok && finish_edit() && backend->portable->gpu && !SDL_GL_GetCurrentContext();
        if (!ok) fprintf(stderr,"Before effects: %d, %s\n",size,SDL_GetError());
        if (ok) ok = test_portable_effects(editor.get(),size);
        gpu_release_data(backend.get());
        if (!ok) { std::fprintf(stderr,"Editor canvas or export failed: %s\n",SDL_GetError()); break; }
        ImGui::GetIO().DisplaySize = ImVec2(float(size),float(size));
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui::NewFrame();
        unsigned char icon[] = {0,0,255,255};
        v.upload(7,icon,1,1);
        ImGui::GetForegroundDrawList()->AddImage(gui_texture_id(7),ImVec2(0,0),ImVec2(20,20));
        ImGui::Render();
        ok = v.compose(ImGui::GetDrawData());
        SDL_Surface* pixels = ok ? SDL_RenderReadPixels(v.renderer,nullptr) : nullptr;
        Uint8 r,g,b,a;
        ok = pixels && pixels->w == size && pixels->h == size
            && SDL_ReadSurfacePixel(pixels,10,10,&r,&g,&b,&a) && b>240
            && SDL_ReadSurfacePixel(pixels,40,10,&r,&g,&b,&a) && r>240 && g<10
            && SDL_ReadSurfacePixel(pixels,40,size-10,&r,&g,&b,&a) && g>240 && r<10;
        if (!ok && pixels) {
            std::fprintf(stderr,"Expected %d, got %dx%d\n",size,pixels->w,pixels->h);
            for (int i : {0,1,2}) {
                SDL_ReadSurfacePixel(pixels,i ? 40 : 10,i==2 ? size-10 : 10,&r,&g,&b,&a);
                std::fprintf(stderr,"Pixel %d = %u,%u,%u,%u\n",i,r,g,b,a);
            }
        }
        SDL_DestroySurface(pixels);
        SDL_SetRenderTarget(v.renderer,nullptr);
        SDL_DestroyTexture(target);
        if (ok) ok = SDL_RenderPresent(v.renderer);
    }
    if (ok) ok=test_mask_fill(window);
    if (!ok) std::fprintf(stderr,"Vulkan presentation check failed: %s\n",SDL_GetError());
    display.close();
    if (v.pipelines.device || v.warmer || v.pipelines.creations) return false;
    if (ok && check_gl_restart) {
        ok = display.try_open(mlt::GraphicsBackend::OpenGL,128,128,SDL_WINDOW_HIDDEN) == TXT_Count
            && !display.vulkan && !v.renderer && display.context && v.icons.empty();
        display.close();
    }
    SDL_Quit();
    return ok;
}
