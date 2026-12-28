// Inside encode(). Keep the master and tip table shared by every bin.
// A bin stores just a six-bit tip, two-bit run length and 24-bit offset of the
// first endpoint. Tip-major order permits a single live tip accumulator.
data[brush+2] |= 512u | (b.bristles ? 1024u : 0u) | (b.isolated ? 2048u : 0u);
data[brush+4]=Word(data.size());
data.push_back(bits(b.minimum_opacity));
data.push_back(bits(path.mean));
for (int k=0;k<path.count;++k) {
    auto t=path.tips[k];
    data.insert(data.end(),{bits(t.x),bits(t.y),bits(t.radius),bits(t.aspect),bits(t.angle)});
}
const Word base=Word(data.size());
if (path.points.size()>command_words/6) { overflow=true; return false; }
for (auto p:path.points)
    data.insert(data.end(),{bits(p.x),bits(p.y),bits(p.u),bits(p.v),bits(p.size),bits(p.pressure)});
if (exhausted()) return false;
// At overview scales one workgroup covers much of the brush. Index
// the master once and let the GPU expand all tips in their original order.
float projected=float(double(b.radius)/view.units_per_pixel);
bool sharedTips=path.count>1 && projected<=12;
if (sharedTips) data[brush+2]|=Word(path.count)<<16;
for (int k=0;k<(sharedTips ? 1 : path.count);++k) {
    if (cancel && cancel->load()) return false;
    auto tip=sharedTips ? segments::TipData{0,0,projected,1,0} : path.tips[k];
    auto a=segments::endpoint(path.points[0],tip);
    for (size_t j=1;j<path.points.size();++j) {
        if ((j&1023)==0 && cancel && cancel->load()) return false;
        size_t first=j;
        auto z=segments::endpoint(path.points[j],tip);
        float r=(a.r>z.r ? a.r : z.r)+0.75f+(sharedTips ? 1.f/view.units_per_pixel : 0.f);
        float l=(a.x<z.x ? a.x : z.x)-r, right=(a.x>z.x ? a.x : z.x)+r;
        float top=(a.y<z.y ? a.y : z.y)-r, bottom=(a.y>z.y ? a.y : z.y)+r;
        float dx=z.x-a.x,dy=z.y-a.y;
        // Amortize binning and uploads for tightly spaced samples.
        // Retain every segment and test its exact bounds on the GPU.
        if (b.bristles && !sharedTips && j+3<path.points.size()
            && right-l<cell && bottom-top<cell) {
            for (int n=0;n<3;++n) {
                auto next=segments::endpoint(path.points[j+1],tip);
                if (std::abs(next.x-z.x)>cell || std::abs(next.y-z.y)>cell || next.r>cell) break;
                ++j;
                float margin=next.r+0.75f;
                l=l<next.x-margin ? l : next.x-margin;
                right=right>next.x+margin ? right : next.x+margin;
                top=top<next.y-margin ? top : next.y-margin;
                bottom=bottom>next.y+margin ? bottom : next.y+margin;
                z=next;
            }
        }
        a=z;
        if (right<clip.l || bottom<clip.t || l>=clip.r || top>=clip.b) continue;
        int localx0=(l<clip.l ? clip.l : int(l))/cell, localx1=(right>=clip.r ? clip.r-1 : int(right))/cell;
        int localy0=(top<clip.t ? clip.t : int(top))/cell, localy1=(bottom>=clip.b ? clip.b-1 : int(bottom))/cell;
        Word refIndex=(Word(k)<<26) | (Word(j-first)<<24) | (base+Word(6*(first-1)));
        // Cull the empty corners of long diagonal bounds.
        bool diagonal=first==j && localx1-localx0>2 && localy1-localy0>2;
        float reach=diagonal ? r*std::sqrt(dx*dx+dy*dy)+0.5f*cell*(std::abs(dx)+std::abs(dy)) : 0;
        for (int y=localy0;y<=localy1;++y) for (int x=localx0;x<=localx1;++x) {
            if (diagonal && std::abs(((x+0.5f)*cell-z.x)*dy-((y+0.5f)*cell-z.y)*dx)>reach) continue;
            auto& bin=bins[y*cols+x];
            if (bin.last!=brush) {
                if (filter) {
                    if (x<x0) x0=x;
                    if (x>x1) x1=x;
                    if (y<y0) y0=y;
                    if (y>y1) y1=y;
                }
                bin.occupied |= slot;
                bin.last=brush;
                bin.words.push_back(brush);
                bin.count=Word(bin.words.size());
                bin.words.push_back(0);
                commands+=2;
            }
            auto count=++bin.words[bin.count];
            // At sixteen references, tag this stroke for parallel tip
            // evaluation. Insert the job slot before its reference count.
            if (sharedTips && !filter && cell==8 && count==16) {
                strands.push_back({Word(y*cols+x),bin.count-1});
                bin.words[bin.count-1]|=0x80000000u;
                bin.words.insert(bin.words.begin()+bin.count,0xffffffffu);
                ++bin.count;
                commands+=3;
            }
            if (count>stats.peak_dabs) stats.peak_dabs=count;
            bin.words.push_back(refIndex);
            ++commands;
            if (exhausted()) return false;
        }
    }
}
