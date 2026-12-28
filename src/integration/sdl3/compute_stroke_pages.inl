// Called with the submission lock held after an individual paint operation
// overflows. Its brush header and mask key already belong to this tile.
bool stream_stroke(Tile tile,const Stroke& stroke,const Viewport& view,Rect clip,Page page,
                   std::vector<Word>& data,TileReport& stats,const std::atomic_bool* cancel,
                   const MaskPage& masks,MaskPage& mask_cache) {
    if (!stroke_code || (cancel && cancel->load())) return false;
    if (!stroke_pipeline)
        stroke_pipeline=create_pipeline(stroke_code,stroke_bytes,ComputePipelines::stroke_page);
    if (!stroke_pipeline) return false;
    const int cell=tile.cell,cols=(tile.w+cell-1)/cell,rows=(tile.h+cell-1)/cell;
    const Word brush=78+cols*rows;
    const Word header=brush+15;
    if (data.size()<brush+7 || header>=command_words) return false;
    data.resize(header);
    data[brush+2]&=511u;
    const auto& b=stroke.brush;
    const bool filter=(data[brush+2]&32u)!=0;
    std::vector<float> weights;
    if (filter) weights=composite::weights(b.radius,view,true);
    const size_t taps=filter ? weights.size()+1 : 0;
    if (header+taps>=command_words) return false;

    std::vector<std::vector<Word>> bins(cols*rows);
    std::vector<Filter> filters;
    size_t references=0;
    unsigned records=0;
    bool first=true,start_tip=true;
    // Layer finishes and field captures always follow the stroke. Only
    // the final coverage page may start its horizontal and vertical passes.
    tile.partial=1;
    auto flush=[&](bool end_tip,bool last) {
        if (cancel && cancel->load()) return false;
        data[brush+7]=(first ? 1u : 0u)|(start_tip ? 2u : 0u)|(end_tip ? 4u : 0u)|(last ? 8u : 0u);
        if (last && filter) {
            data[brush+5]=Word(data.size());
            data.push_back(Word(weights.size()-1));
            for (float weight:weights) data.push_back(bits(weight));
            Filter f{{0,0,tile.w,tile.h},b.mode==PaintMode::spectral_blur};
            int radius=int(weights.size()-1);
            if (!building && !f.spectral && radius>=128 && tile.w>=8 && tile.h>=8)
                f.stride=radius>=512 ? 16 : radius>=256 ? 8 : 4;
            filters.push_back(f);
        }
        for (size_t j=0;j<bins.size();++j) {
            data[77+j]=Word(data.size());
            data.insert(data.end(),bins[j].begin(),bins[j].end());
            bins[j].clear();
        }
        data[brush-1]=Word(data.size());
        if (data.size()>command_words ||
            !upload(tile,data,filters,stats,cancel,view,masks,mask_cache,0,
                    !first || page.first!=0,page.bank,true)) return false;
        ++command_pages;
        ++stroke_pages;
#if defined(TESTING)
        if (cancel_signal) cancel_signal->store(true);
#endif
        first=false;
        start_tip=end_tip;
        references=records=0;
        data.resize(header);
        return true;
    };
    // Bound work even when all references land in one cell. No page
    // stores pointers into another upload or splits a segment endpoint.
    auto append=[&](float l,float t,float r,float bottom,const Word* record,unsigned words) {
        if (r<clip.l || bottom<clip.t || l>=clip.r || t>=clip.b) return true;
        int x0=(l<clip.l ? clip.l : int(l))/cell,x1=(r>=clip.r ? clip.r-1 : int(r))/cell;
        int y0=(t<clip.t ? clip.t : int(t))/cell,y1=(bottom>=clip.b ? clip.b-1 : int(bottom))/cell;
        size_t cost=words+size_t(x1-x0+1)*(y1-y0+1);
        if (header+cost+taps>command_words) return false;
        if ((records==8192 || data.size()+references+cost+taps>command_words) && !flush(false,false))
            return false;
        Word offset=Word(data.size());
        data.insert(data.end(),record,record+words);
        for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x)
            bins[y*cols+x].push_back(offset);
        references+=cost-words;
        ++records;
        return true;
    };

    segments::Path path;
    if (path.project(stroke,view)) {
        data[brush+2]|=512u|(b.bristles ? 1024u : 0u)|(b.isolated ? 2048u : 0u);
        // Finish each tip in order. Keep both its peak and integrated
        // coverage until the final segment, including across page breaks.
        for (int k=0;k<path.count;++k) {
            auto tip=path.tips[k];
            Word params[]={bits(tip.x),bits(tip.y),bits(tip.radius),bits(tip.aspect),
                           bits(tip.angle),bits(b.minimum_opacity),bits(path.mean)};
            std::copy(params,params+7,data.begin()+brush+8);
            for (size_t i=1;i<path.points.size();++i) {
                if ((i&1023)==0 && cancel && cancel->load()) return false;
                auto a=path.points[i-1],z=path.points[i];
                auto p=segments::endpoint(a,tip),q=segments::endpoint(z,tip);
                float r=(std::max)(p.r,q.r)+0.75f;
                Word record[]={bits(a.x),bits(a.y),bits(a.u),bits(a.v),bits(a.size),bits(a.pressure),
                               bits(z.x),bits(z.y),bits(z.u),bits(z.v),bits(z.size),bits(z.pressure)};
                if (!append((std::min)(p.x,q.x)-r,(std::min)(p.y,q.y)-r,
                            (std::max)(p.x,q.x)+r,(std::max)(p.y,q.y)+r,record,12)) return false;
            }
            if (!flush(true,k+1==path.count)) return false;
        }
        return true;
    }
    if (!sample_path<true>(stroke,view,tile.w,tile.h,[&](const Dab& d) {
        if (cancel && cancel->load()) return false;
        float c=std::cos(d.angle),s=std::sin(d.angle);
        bool rect=d.tip==Tip::rectangle;
        float aspect=rect ? b.aspect : d.aspect;
        float mx=d.radius*1.5f+1,my=mx;
        if (rect) {
            float radius=d.radius+std::abs(d.dr);
            mx=std::abs(d.hx)+radius*(std::abs(c)+aspect*std::abs(s))+0.5f;
            my=std::abs(d.hy)+radius*(std::abs(s)+aspect*std::abs(c))+0.5f;
        }
        Word record[]={bits(d.x),bits(d.y),bits(d.radius),bits(aspect),bits(c),bits(s),bits(d.opacity),
                       bits(c*d.hx+s*d.hy),bits(c*d.hy-s*d.hx),bits(d.dr),bits(d.da)};
        return append(d.x-mx,d.y-my,d.x+mx,d.y+my,record,rect ? 11 : 7);
    })) return false;
    return flush(true,true);
}
