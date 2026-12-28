// Compare the post-resolve clip against an unmasked export on each
// backend. A doubled bridge joins the inner hole to the outer polygon.
static bool test_export_tiles(Milton* m)
{
    auto* view=m->view;
    v2l points[]={{32,32},{95,35},{91,96},{33,93},{32,32},
                  {48,49},{80,51},{76,77},{46,81},{48,49},{32,32}};
    for (auto& p:points) p=raster_to_canvas(view,{int(p.x),int(p.y)});
    StrokeMask mask{};
    mask.count=array_count(points);
    mask.points=points;
    Rect bounds=rect_from_xywh(32,32,64,64);
    for (v2i size:{v2i{139,141},v2i{8191,7},v2i{8192,7},v2i{8193,7},v2i{3,65535}}) {
        int edge=size.w==139 ? 47 : 2048;
        float alpha=size.w==139 ? 0.f : 0.5f;
        std::vector<u8> expected(size_t(size.w)*size.h*4),actual(expected.size());
        auto render=[&](u8* buffer,const StrokeMask* region) {
            ImageTiles plan;
            if (!plan.init(m,bounds,size,edge,region)) return false;
            for (int t=0;t<plan.rows*plan.cols;++t) {
                int start=((t/plan.cols)*size.w+t%plan.cols)*plan.edge;
                if (!plan.render(m,t,buffer+start*4,size.w,alpha)) return false;
            }
            return true;
        };
        if (!render(expected.data(),nullptr) || !render(actual.data(),&mask)) return false;
        v4f bg=alpha ? color_rgb_to_rgba(m->renderer->background_color,alpha) : v4f{};
        selection_clip_export(view,&mask,bounds,size,expected.data(),bg);
        for (size_t i=0;i<expected.size();++i) if (actual[i]!=expected[i]) {
            fprintf(stderr,"Export mask %dx%d byte %zu: %d expected %d\n",
                    size.w,size.h,i,actual[i],expected[i]);
            return false;
        }
    }
    ImageTiles wide;
    if (!wide.init(m,bounds,{2560,1369}) || wide.cols*wide.rows!=1) return false;
    ImageTiles invalid;
    return !invalid.init(m,bounds,{65536,1});
}

static bool test_export_progress()
{
    ImageTiles plan;
    plan.rows=plan.cols=2;
    plan.edge=2;
    plan.resolution={3,3};
    u8 data[36]{};
    enum Outcome { ExportSucceeded, RenderError, WriteError, FinishError, Cancel };
    for (auto result:{ExportSucceeded,RenderError,WriteError,FinishError,Cancel}) {
        int last=0,started=0,writes=0,attempts=0;
        bool completed=false,finalized=false,valid=true;
        auto show=[&](Texts stage,int index,int done) {
            valid=valid && !completed && done>=last && done<=last+1;
            last=done;
            if (stage==TXT_export_render_tile) {
                ++started;
                valid=valid && index==started && done==index-1;
                if (result==Cancel && index==2) return false;
            }
            if (stage==TXT_dialog_image_exported_successfully) {
                completed=true;
                valid=valid && finalized && done==5;
            } else valid=valid && done<=4;
            return true;
        };
        auto render=[&](int i,u8* dst) {
            auto attempt=[&]() { return ++attempts!=2 && !(result==RenderError && i==2); };
            return dst==data+(i%2)*8 && (attempt() || attempt());
        };
        auto write=[&](u8* dst,int lines) {
            ++writes;
            return dst==data && lines==3-writes && result!=WriteError;
        };
        auto finish=[&]() {
            SDL_Delay(20);
            valid=valid && !completed && last==4 && started==4 && writes==2 && attempts==5;
            finalized=true;
            return result!=FinishError;
        };
        bool ok=export_image_bands(plan,true,data,render,write,finish,show);
        if (!valid || ok!=(result==ExportSucceeded) || completed!=ok ||
            finalized!=(ok || result==FinishError)) return false;
    }
    return true;
}
