// CPU reference and recovery path. Match canvas.comp's per-tip blend,
// retaining the strongest coverage and the bounded arc-length sum.
struct SegmentCoverage { float cap=0,peak=0,limit=0,sum=0; };

inline void accumulate_segment(SegmentCoverage& info,const segments::Path& path,
        const Brush& brush,int k,size_t i,float x,float y)
{
    auto t=path.tips[k];
    auto a=path.points[i], b=path.points[i+1];
    auto start=segments::endpoint(a,t), stop=segments::endpoint(b,t);
    float dx=stop.x-start.x,dy=stop.y-start.y;
    float qx=x-start.x,qy=y-start.y;
    float inv=1/std::fmax(dx*dx+dy*dy,1e-20f);
    float center=unit((qx*dx+qy*dy)*inv);
    float c=1,s=0,scale=1;
    if (t.aspect<1) {
        float u=a.u+center*(b.u-a.u),v=a.v+center*(b.v-a.v);
        float angle=std::atan2(v,u)+t.angle;
        c=std::cos(angle); s=std::sin(angle);
    }
    auto local_x=[&](float u,float v){return (u*c+v*s)*t.aspect;};
    auto local_y=[&](float u,float v){return v*c-u*s;};
    float mx=local_x(dx,dy),my=local_y(dx,dy),len=std::hypot(mx,my);
    auto closest=[&](float u,float v) {
        return unit((local_x(u,v)*mx+local_y(u,v)*my)/std::fmax(len*len,1e-20f));
    };
    if (t.aspect<1) {
        center=closest(qx,qy);
        float u=local_x(qx,qy)-center*mx,v=local_y(qx,qy)-center*my;
        if (std::hypot(u,v)<0.0001f) { u=-my; v=mx; }
        if (u || v) scale=std::hypot(u*t.aspect,v)/std::hypot(u,v);
    }
    auto radius=[&](float f){return (start.r+f*(stop.r-start.r))*t.aspect;};
    auto pressure=[&](float f){return a.pressure+f*(b.pressure-a.pressure);};
    auto opacity=[&](float p){return pressure_factor(p,brush.minimum_opacity,true);};
    int samples=brush.bristles ? 4 : 1;
    float cap=0,alpha=0;
    for (int j=0;j<samples;++j) {
        float u=qx+(samples==1 ? 0 : (j&1)*0.5f-0.25f);
        float v=qy+(samples==1 ? 0 : (j>>1)*0.5f-0.25f);
        float raw=(u*dx+v*dy)*inv,f=t.aspect<1 ? closest(u,v) : unit(raw);
        float r=radius(f);
        if (r<=0) continue;
        float d=std::hypot(local_x(u,v)-f*mx,local_y(u,v)-f*my);
        float aa=brush.bristles ? scale*0.5f : 1;
        float cover=unit(0.5f+(r-d)/aa);
        if (brush.bristles) {
            cover-=unit(0.5f-(r+d)/aa);
            d=std::fmin(d,std::fmax(0.f,r-0.25f*aa));
        }
        float p=pressure(f);
        if (raw<0 || raw>1) p=std::fmin(raw<0 ? a.pressure : b.pressure,unit(pressure(raw)));
        float shape=segments::feather(d/r,brush.hardness);
        float a0=cover*opacity(p)/samples;
        cap+=a0*std::sqrt(std::fmax(0.f,shape));
        alpha+=a0*shape;
    }
    float r=radius(center);
    info.sum+=alpha*std::fmin(len,r)/std::fmax(2*r*path.mean,1e-8f);
    info.cap=std::fmax(info.cap,cap);
    info.peak=std::fmax(info.peak,alpha);
    if (brush.bristles && alpha>0)
        info.limit=std::fmax(info.limit,opacity(pressure(center))*unit(1.5f-2*r/scale));
}

inline bool paint_segments(const Stroke& stroke,const segments::Path& path,const Viewport& view,
                           int w,int h,std::vector<Pixel>& layer,std::vector<float>& mask,
                           const std::atomic_bool* cancel)
{
    const auto& b=stroke.brush;
    Pixel ink=Pixel::from_rgba(b.rgba);
    std::vector<Pixel> isolated(b.isolated ? layer.size() : 0);
    std::vector<SegmentCoverage> info(layer.size());
    std::vector<int> touched;
    for (int k=0;k<path.count;++k) {
        auto a=segments::endpoint(path.points[0],path.tips[k]);
        for (size_t i=1;i<path.points.size();++i) {
            if (cancel && cancel->load()) return false;
            auto z=segments::endpoint(path.points[i],path.tips[k]);
            float r=std::fmax(a.r,z.r)+0.75f;
            // Discard off-screen proxy segments before narrowing to int.
            if (std::fmin(a.x,z.x)-r>=w || std::fmax(a.x,z.x)+r<0 ||
                std::fmin(a.y,z.y)-r>=h || std::fmax(a.y,z.y)+r<0) { a=z; continue; }
            int l=int(std::fmax(0.f,std::fmin(a.x,z.x)-r)),right=int(std::fmin(float(w-1),std::fmax(a.x,z.x)+r));
            int top=int(std::fmax(0.f,std::fmin(a.y,z.y)-r)),bottom=int(std::fmin(float(h-1),std::fmax(a.y,z.y)+r));
            for (int y=top;y<=bottom;++y) for (int x=l;x<=right;++x) {
                auto& entry=info[y*w+x];
                bool first=!entry.peak;
                accumulate_segment(entry,path,b,k,i-1,float(x),float(y));
                if (first && entry.peak) touched.push_back(y*w+x);
            }
            a=z;
        }
        for (int i:touched) {
            auto value=info[i];
            info[i]={};
            float coverage=std::fmax(value.peak,std::fmin(value.cap,value.sum));
            if (b.mode!=PaintMode::paint && b.mode!=PaintMode::erase) {
                mask[i]+=coverage*(1-mask[i]);
                continue;
            }
            if (!stroke.accepts(view,{i%w,i/w})) continue;
            auto& dst=b.isolated ? isolated[i] : layer[i];
            float alpha=ink.alpha*coverage;
            if (b.mode==PaintMode::erase) dst.alpha*=1-alpha;
            else {
                bool preserve=b.isolated || b.preserve_opacity;
                float total=alpha+dst.alpha*(1-alpha);
                dst.over(ink,coverage,preserve);
                if (preserve) dst.alpha+=0.625f*std::fmax(0.f,std::fmin(total,value.limit*ink.alpha)-dst.alpha);
            }
        }
        touched.clear();
    }
    if (b.isolated) for (size_t i=0;i<layer.size();++i) layer[i].over(isolated[i],1);
    return true;
}
