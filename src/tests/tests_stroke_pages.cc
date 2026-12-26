// Exercise the actual upload path at small budgets so a failure cannot
// hide behind spatial subdivision or a cached previous frame.
static bool test_vulkan_stroke_pages()
{
    using namespace mlt;
    Viewport view{};
    view.units_per_pixel=1;
    auto check_scene=[&](const std::shared_ptr<Scene>& scene,int size,unsigned limit,
                         bool expect_pages,bool precise=false,bool interrupt=false,bool shared=false) {
        Snapshot snap{scene,0,scene};
        PortableCanvas native,paged;
        if (!native.init_compute(precise) || !paged.init_compute(precise)) return false;
        auto& gpu=paged.compute;
        gpu.command_words=limit;
        std::vector<u8> a(size*size*4),b(a.size());
        if (!native.compute.export_pixels(a.data(),snap,view,0,size,size)
            || native.compute.recovered_tiles || native.compute.stroke_pages) return false;
        if (interrupt) {
            std::atomic_bool cancelled{false};
            gpu.cancel_signal=&cancelled;
            if (gpu.prepare(snap,view,0,size,size,&cancelled) || !cancelled ||
                gpu.stroke_pages!=1 || gpu.recovered_tiles) return false;
            gpu.cancel_signal=nullptr;
        }
        if (!gpu.export_pixels(b.data(),snap,view,0,size,size) || gpu.recovered_tiles ||
            gpu.split_tiles || (gpu.stroke_pages>=2)!=expect_pages || (shared && !gpu.blur_runs)) {
            fprintf(stderr,"Stroke budget %u: pages %u, splits %u, recoveries %u\n",limit,
                    gpu.stroke_pages.load(),gpu.split_tiles.load(),gpu.recovered_tiles.load());
            return false;
        }
        for (size_t i=0;i<a.size();++i) if (abs(int(a[i])-int(b[i]))>(precise ? 1 : 0)) {
            fprintf(stderr,"Stroke budget %u: byte %zu expected %u got %u\n",limit,i,a[i],b[i]);
            return false;
        }
        return true;
    };
    for (int n:{8191,8192,8193}) for (int kind=0;kind<3;++kind) {
        auto scene=std::make_shared<Scene>();
        auto mark=std::make_shared<mlt::Stroke>();
        mark->brush.radius=3;
        mark->brush.rgba=0x80302059;
        mark->brush.minimum_opacity=0;
        mark->brush.pressure_size=false;
        if (kind==1) {
            auto under=std::make_shared<mlt::Stroke>();
            under->samples.push_back({{4,4}});
            under->brush.radius=5;
            if (!under->prepare()) return false;
            scene->strokes.push_back(under);
            mark->brush.mode=PaintMode::erase;
        }
        if (kind==2) {
            mark->brush.continuous=true;
            mark->brush.tip=Tip::bristle;
            mark->brush.bristles=std::make_shared<const SpeckleMap>(SpeckleMap{
                2,{{-200,0,300},{200,0,300}}});
        }
        for (int i=0;i<n+(kind==2);++i)
            mark->samples.push_back({{4+(kind==2 ? i%2 : 0),4},i==0 ? 1.f : i%2 ? .3f : .6f});
        if (!mark->prepare()) return false;
        scene->strokes.push_back(mark);
        // One bin, seven brush words, two bin words and eight per dab.
        // Shared tips add a table and one master point per segment end.
        unsigned words=79+7+2+(kind==2 ? 12+6*(n+1)+n : 8*n);
        for (int delta:{-1,0,1})
            if (!check_scene(scene,8,words+delta,delta<0)) return false;
    }
    // One dab past the real 64 MiB single-operation budget. Keep every
    // sample distinct from its neighbors and put the maximum on the first
    // page. A second blend would increase alpha, a reset would lower it.
    {
        PortableCanvas large;
        if (!large.init_compute(false)) return false;
        auto scene=std::make_shared<Scene>();
        auto mark=std::make_shared<mlt::Stroke>();
        mark->brush.radius=3;
        mark->brush.pressure_size=false;
        mark->brush.rgba=0x12345660;
        mark->brush.minimum_opacity=0;
        auto& gpu=large.compute;
        unsigned count=(gpu.command_words-88)/8+1;
        mark->samples.reserve(count);
        for (unsigned i=0;i<count;++i)
            mark->samples.push_back({{4,4},!i ? 1.f : i%2 ? .35f : .55f});
        if (!mark->prepare()) return false;
        scene->strokes={mark};
        u8 pixels[8*8*4]{};
        if (!gpu.export_pixels(pixels,{scene,0,scene},view,0,8,8)) return false;
        fprintf(stdout,"Oversized stroke: %u dabs, %u GPU pages, %u recoveries, alpha %u\n",
                count,gpu.stroke_pages.load(),gpu.recovered_tiles.load(),pixels[4*36+3]);
        if (gpu.stroke_pages!=(count+8191)/8192 || gpu.recovered_tiles || gpu.split_tiles ||
            pixels[4*36+3]!=96 || pixels[3]) return false;
    }
    for (int kind=0;kind<10;++kind) {
        auto scene=std::make_shared<Scene>();
        auto base=std::make_shared<mlt::Stroke>();
        base->samples.push_back({{8,12}});
        base->brush.radius=9;
        base->brush.rgba=0x1234e6c0;
        auto mark=std::make_shared<mlt::Stroke>();
        auto& b=mark->brush;
        b.rgba=0xf4682860;
        b.radius=6;
        b.minimum_opacity=.2f;
        b.hardness=.6f;
        b.continuous=kind>=2;
        if (kind==0) b.tip=Tip::rectangle;
        if (kind==1 || kind==5) b.mode=PaintMode::erase;
        if (kind>=3 && kind<=5) {
            b.tip=Tip::bristle;
            b.isolated=kind==4;
            b.preserve_opacity=kind==3;
            b.bristles=std::make_shared<const SpeckleMap>(SpeckleMap{
                3,{{-210,0,310,155,35},{190,0,330},{0,250,380}}});
        }
        if (kind==6) b.mode=PaintMode::blur;
        if (kind==7) b.mode=PaintMode::spectral_blur;
        if (kind==8) b.mode=PaintMode::smooth_opacity;
        if (kind==9) {
            b.mode=PaintMode::blur;
            b.radius=144;
        }
        for (int j=0;j<180;++j)
            mark->samples.push_back({{5+j%14,7+j%9},.25f+.075f*(j%10),.025f*j});
        mark->masks={{{{2,2},{18,2},{18,19},{2,19}}}};
        auto after=std::make_shared<mlt::Stroke>(*base);
        after->brush.mode=PaintMode::blur;
        after->brush.radius=4;
        if (!base->prepare() || !mark->prepare() || !after->prepare()) return false;
        scene->strokes={base,mark,after};
        if (kind==9) {
            // Force a split inside shared blur construction. The capture
            // must see the completed contribution from all four filters.
            scene->strokes.insert(scene->strokes.begin()+1,3,mark);
            scene->layers.front().depth=1;
            scene->layers.push_back({1});
        }
        if (!check_scene(scene,24,384,true,kind%2==0,kind==4,kind==9)) {
            fprintf(stderr,"Oversized stroke case %d failed\n",kind);
            return false;
        }
    }
    return true;
}
