// Private ComputeCanvas implementation. Build ordered brush, layer and filter commands for one tile or page.
struct Page { size_t first=0,end=SIZE_MAX; };
bool encode(const Snapshot& snapshot, const Viewport& view, int w, int h,
                   Word background, std::vector<Word>& data, std::vector<Filter>& filters,
                   int cell, bool& dense, bool& overflow,
                   const std::vector<Rect>& clips,int ox,int oy,
                   const std::atomic_bool* cancel,Page page,TileReport& stats)
{
    // Offsets are word indices. Each bin references shared brush and dab
    // records, so a large brush crossing many bins stores its geometry once.
    segments::Path path;
    size_t op=0;
    const int cols = (w+cell-1)/cell, rows = (h+cell-1)/cell;
    std::vector<Bin> bins(cols*rows);
    // Work in canvas units relative to the camera, normalized to pixels.
    // Pigment tables come from the same source as the CPU implementation.
    data = {background,bits(float(view.anchor.x)),bits(float(view.anchor.y)),
            bits(float(std::cos(view.rotation))),bits(float(std::sin(view.rotation))),
            bits(float(view.units_per_pixel)),bits(view.mirrored ? -1.f : 1.f)};
    for (auto& row : pigment::basis) for (float v : row) data.push_back(bits(v));
    for (auto& row : pigment::match) for (float v : row) data.push_back(bits(v));
    constexpr Word header = 77;
    data.resize(header+1+bins.size());
    size_t commands = 0;
    // Record high-water marks even when encoding stops mid-operation.
    struct Measure {
        TileReport& report;
        const std::vector<Word>& data;
        const size_t& commands;
        const std::vector<Filter>& filters;
        size_t points=0;
        ~Measure() {
            size_t bytes=(commands+data.size())*sizeof(Word);
            if (bytes>report.command_bytes) report.command_bytes=bytes;
            if (points>report.mask_points) report.mask_points=points;
            size_t count=0;
            for (auto& f:filters) count+=f.rect.w>=0;
            if (count>report.filters) report.filters=count;
        }
    } measure{stats,data,commands,filters};
    auto exhausted = [&]() {
        overflow = commands+data.size()>command_words;
        return overflow;
    };
    auto filter_table = [&](Word op,std::int64_t radius,bool brush) {
        auto weights = composite::weights(radius,view,brush);
        data[op+5] = Word(data.size());
        data.push_back(Word(weights.size()-1));
        for (float tap : weights) data.push_back(bits(tap));
    };
    // Adjacent strokes made through one selection often carry copies
    // of the same chain. Share one page-local record and one coverage
    // evaluation per pixel until a different chain is encountered.
    const std::vector<Mask>* previous_masks=nullptr;
    bool centered=false;
    Word mask_offset=0;
    auto matches=[&](const std::vector<Mask>& masks) {
        if (!previous_masks || previous_masks->size()!=masks.size()) return false;
        for (size_t i=0;i<masks.size();++i) {
            auto& a=masks[i];
            auto& b=(*previous_masks)[i];
            if (a.inverted!=b.inverted || a.points.size()!=b.points.size()
                || a.points.empty() || std::memcmp(a.points.data(),b.points.data(),
                                                  a.points.size()*sizeof(Point))) return false;
        }
        return true;
    };
    // A page can resume with populated accumulators. Only elide empty
    // finishes when we own the complete stream from transparent black.
    const bool sparse = !building && !page.first && page.end==SIZE_MAX
        && snapshot.scene->layers.size()>1 && runs.empty();
    for (const auto& layer : snapshot.scene->layers) {
        if (layer.depth>64) return false;
        const auto slot = layer.depth<64 ? std::uint64_t(1)<<layer.depth : 0;
        auto field_op=[&](Word type,Word id) {
            Word index=Word(data.size());
            data.insert(data.end(),{type,id});
            for (auto& bin:bins) bin.words.push_back(index);
            commands+=bins.size();
        };
        if (layer.visible && layer.opacity) for (size_t i=layer.first;i<=layer.end(clips.size());++i) {
            if (building && i && run_ids[i-1]>=0 && runs[run_ids[i-1]].end==i) {
                field_op(257,Word(run_ids[i-1]));
                if (i==runs.back().end) break;
            }
            if (i==layer.end(clips.size())) break;
            const auto& ref=snapshot.scene->strokes[i];
            auto clip=clips[i];
            if (ref->layer!=layer.id || clip.empty()) continue;
            if (op++<page.first || op>page.end) continue;
            if (!building && !runs.empty() && run_ids[i]>=0) {
                field_op(258,Word(run_ids[i]));
                continue;
            }
            clip.l-=ox; clip.r-=ox; clip.t-=oy; clip.b-=oy;
            if (cancel && cancel->load()) return false;
            const auto& b = ref->brush;
            const bool filter = b.mode==PaintMode::blur || b.mode==PaintMode::spectral_blur
                             || b.mode==PaintMode::smooth_opacity;
            if (filter && b.mode!=PaintMode::smooth_opacity && !composite::kernel(b.radius,view,true)) continue;
            const Word brush = Word(data.size());
            const Word flags = (b.tip==Tip::rectangle ? 1u : 0u) | (b.mode==PaintMode::erase ? 2u : 0u)
                             | (b.preserve_opacity ? 4u : 0u) | (b.mode==PaintMode::fill ? 8u : 0u)
                             | (b.mode==PaintMode::cut ? 16u : 0u) | (filter ? 32u : 0u)
                             | (b.mode==PaintMode::spectral_blur ? 64u : 0u)
                             | (b.mode==PaintMode::smooth_opacity ? 128u : 0u)
                             | (building && run_ids[i]>=0 ? 256u : 0u);
            data.insert(data.end(),{129+layer.depth,b.rgba,flags,bits(b.hardness),bits(b.corner),
                                    0,0});
            bool write_masks=false;
            if (!ref->masks.empty()) {
                if (centered==ref->centered_mask && matches(ref->masks)) data[brush+6]=mask_offset;
                else {
                    write_masks=true;
                    previous_masks=&ref->masks;
                    data[brush+6]=mask_offset=Word(data.size());
                    centered=ref->centered_mask;
                    data.push_back(Word(ref->masks.size()) | (centered ? 0x80000000u : 0u));
                }
            }
            if (write_masks) for (auto& mask : ref->masks) {
                measure.points+=mask.points.size();
                if (mask.points.size()<3) return false;
                // Only clip the raster request. The document keeps the
                // complete polygon for offscreen fill, pan and export.
                double extent=std::abs(double(view.anchor.x))+std::abs(double(view.anchor.y))+w+h+4;
                std::vector<ClipVertex> poly;
                poly.reserve(mask.points.size());
                bool outside=false;
                for (auto p:mask.points) {
                    if ((poly.size()&4095)==0 && cancel && cancel->load()) return false;
                    double x=distance_axis(p.x,view.center.x)/view.units_per_pixel;
                    double y=distance_axis(p.y,view.center.y)/view.units_per_pixel;
                    outside |= std::abs(x)>extent || std::abs(y)>extent;
                    poly.push_back({x,y});
                }
                if (outside) clip_polygon(poly,-extent,-extent,extent,extent);
                // Axis-aligned selections use the same half-open test as the
                // winding loop. Keep the comparison in canvas coordinates.
                if (poly.size()==4) {
                    auto a=poly[0],b=poly[1],c=poly[2],d=poly[3];
                    if ((a.x==b.x && b.y==c.y && c.x==d.x && d.y==a.y)
                        || (a.y==b.y && b.x==c.x && c.y==d.y && d.x==a.x)) {
                        data.insert(data.end(),{0xffffffffu,Word(mask.inverted),
                            bits(float(std::fmin(a.x,c.x))),bits(float(std::fmin(a.y,c.y))),
                            bits(float(std::fmax(a.x,c.x))),bits(float(std::fmax(a.y,c.y)))});
                        continue;
                    }
                }
                data.push_back(Word(poly.size()));
                data.push_back(mask.inverted);
                if (poly.empty()) continue;
                float previous_y=float(poly.back().y);
                for (size_t start=0;start<poly.size();start+=16) {
                    size_t block=data.size();
                    data.resize(block+2);
                    float low=previous_y, high=previous_y;
                    for (size_t j=start;j<start+16 && j<poly.size();++j) {
                        double x=poly[j].x;
                        previous_y=float(poly[j].y);
                        if (previous_y<low) low=previous_y;
                        if (previous_y>high) high=previous_y;
                        data.insert(data.end(),{bits(float(x)),bits(previous_y)});
                    }
                    data[block]=bits(low);
                    data[block+1]=bits(high);
                }
            }
            if (exhausted()) return false;
            if (b.mode==PaintMode::fill) {
                for (int y=clip.t/cell;y<=(clip.b-1)/cell;++y)
                    for (int x=clip.l/cell;x<=(clip.r-1)/cell;++x) {
                        auto& bin=bins[y*cols+x];
                        bin.occupied |= slot;
                        bin.words.insert(bin.words.end(),{brush,0});
                        commands+=2;
                    }
                continue;
            }
            auto before = commands;
            int x0 = cols, x1 = -1, y0 = rows, y1 = -1;
            if (path.project(*ref,view)) {
                #include "compute_segments.inl"
            } else {
                Dab last{};
                bool have_last = false;
                auto emit = [&](const Dab& d) {
                    // Projected samples can coincide at low zoom. Coverage is
                    // the maximum over dabs, so exact repetitions add nothing.
                    if (have_last && !d.hx && !d.hy && !last.hx && !last.hy && last.x==d.x && last.y==d.y && last.radius==d.radius &&
                        last.angle==d.angle && last.aspect==d.aspect && last.opacity==d.opacity) return true;
                    last = d;
                    have_last = true;
                    float c=std::cos(d.angle), s=std::sin(d.angle);
                    float mx=d.radius*1.5f+1, my=mx;
                    if (d.tip==Tip::rectangle) {
                        // Bound the actual rotated tip and antialias fringe.
                        mx=std::abs(d.hx)+(d.radius+std::abs(d.dr))*(std::abs(c)+b.aspect*std::abs(s))+0.5f;
                        my=std::abs(d.hy)+(d.radius+std::abs(d.dr))*(std::abs(s)+b.aspect*std::abs(c))+0.5f;
                    } else if (d.aspect==1) mx=my=d.radius+0.5f;
                    if (d.x+mx<clip.l || d.x-mx>=clip.r || d.y+my<clip.t || d.y-my>=clip.b)
                        return true;
                    int left = (d.x-mx<clip.l ? clip.l : int(d.x-mx))/cell;
                    int right = (d.x+mx>=clip.r ? clip.r-1 : int(d.x+mx))/cell;
                    int top = (d.y-my<clip.t ? clip.t : int(d.y-my))/cell;
                    int bottom = (d.y+my>=clip.b ? clip.b-1 : int(d.y+my))/cell;
                    if (filter) {
                        if (left<x0) x0=left;
                        if (right>x1) x1=right;
                        if (top<y0) y0=top;
                        if (bottom>y1) y1=bottom;
                    }
                    Word index = Word(data.size());
                    float aspect = d.tip==Tip::rectangle ? b.aspect : d.aspect;
                    data.insert(data.end(),{bits(d.x),bits(d.y),bits(d.radius),bits(aspect),
                                            bits(c),bits(s),bits(d.opacity)});
                    const float hx=c*d.hx+s*d.hy, hy=c*d.hy-s*d.hx;
                    if (d.tip==Tip::rectangle)
                        data.insert(data.end(),{bits(hx),bits(hy),bits(d.dr),bits(d.da)});
                    // Project the entire bin onto both tip axes. Include a
                    // rounding allowance for large camera-relative positions.
                    const bool wide=d.tip==Tip::rectangle && d.radius>=cell*2;
                    const float peak=d.opacity+std::abs(d.da);
                    const float radius=d.radius+std::abs(d.dr);
                    const float error=0.01f+0.000002f*(radius+std::abs(d.x)+std::abs(d.y));
                    const float reach=(std::abs(c)+std::abs(s))*(cell-1)*0.5f+error;
                    const float dir=d.da<0 ? -1.f : 1.f;
                    const float r=d.radius+dir*d.dr;
                    const float core=std::fmin(r*b.hardness*b.hardness,r-0.5f/aspect);
                    for (int y=top;y<=bottom;++y) for (int x=left;x<=right;++x) {
                        auto& bin = bins[y*cols+x];
                        if (bin.last==brush && peak<=bin.floor_alpha) continue;
                        float guaranteed=0;
                        if (wide) {
                            float dx=x*cell+(cell-1)*0.5f-d.x, dy=y*cell+(cell-1)*0.5f-d.y;
                            float u=dx*c+dy*s,v=dy*c-dx*s;
                            if (std::abs(u)>radius+std::abs(hx)+reach+0.5f ||
                                std::abs(v)>radius*aspect+std::abs(hy)+reach+0.5f) continue;
                            // The more opaque endpoint alone covers every
                            // pixel at full strength inside its unfeathered core.
                            if (!b.corner && std::abs(u-dir*hx)+reach<core
                                && std::abs(v-dir*hy)+reach<core*aspect)
                                guaranteed=peak;
                        }
                        if (bin.last!=brush) {
                            bin.floor_alpha=bin.peak_alpha=0;
                            bin.last = brush;
                            bin.occupied |= slot;
                            bin.words.push_back(brush);
                            bin.count = Word(bin.words.size());
                            bin.words.push_back(0);
                            commands += 2;
                        }
                        // Coverage is a maximum within one stroke. Drop
                        // dominated references only before a continuation
                        // has been scheduled for this bin.
                        if (guaranteed>0 && guaranteed>=bin.peak_alpha && bin.words[bin.count]<=8192) {
                            commands-=bin.words[bin.count];
                            bin.words.resize(bin.count+1);
                            bin.words[bin.count]=0;
                        }
                        if (guaranteed>bin.floor_alpha) bin.floor_alpha=guaranteed;
                        if (peak>bin.peak_alpha) bin.peak_alpha=peak;
                        ++bin.words[bin.count];
                        bin.words.push_back(index);
                        ++commands;
                        if (exhausted()) return false;
                        // Only the inner per-stroke loop traverses this many
                        // dabs. Unrelated strokes must not trigger a retry.
                        auto count=bin.words[bin.count];
                        if (count>stats.peak_dabs) stats.peak_dabs=count;
                        if (count>32768u && cell>8) { dense = true; return false; }
                        // A negative width marks a coverage continuation. Each
                        // bin resumes only its own stroke, before any blur pass.
                        if (count>8192 && (count-1)%8192==0)
                            filters.push_back({{x*cell,y*cell,-cell,cell}});
                    }
                    return true;
                };
                // At far zoom, many samples project onto one texel. A
                // centered half-pixel tip can reach only its center and four
                // axis neighbors. Opposite neighbors have equal coverage.
                // Keep the winning dabs, preserving max coverage exactly.
                Dab best[3]{};
                float score[3]{};
                int run=0;
                auto flush = [&]() {
                    if (run && !emit(best[0])) return false;
                    if (run>1) for (int i=1;i<3;++i)
                        if (score[i]>0 && !emit(best[i])) return false;
                    run=0;
                    return true;
                };
                auto rank = [&](const Dab& d) {
                    for (int i=0;i<3;++i) {
                        float a=composite::coverage(d,b,float(i==1),float(i==2));
                        if (a>score[i]) { score[i]=a; best[i]=d; }
                    }
                };
                if (!sample_path<true>(*ref,view,w,h,[&](const Dab& d) {
                    if (cancel && cancel->load()) return false;
                    if (run && (d.hx || d.hy || d.x!=best[0].x || d.y!=best[0].y || d.radius!=0.5f) && !flush()) return false;
                    if (d.hx || d.hy || d.radius!=0.5f || d.x!=std::trunc(d.x) || d.y!=std::trunc(d.y)) return emit(d);
                    if (!run) { best[0]=d; run=1; return true; }
                    if (d.angle==best[0].angle && d.aspect==best[0].aspect && d.opacity<=best[0].opacity) return true;
                    if (run==1) {
                        score[0]=score[1]=score[2]=0;
                        rank(best[0]);
                        run=2;
                    }
                    rank(d);
                    return true;
                }) || !flush()) return false;
            }
            if (filter && commands!=before) {
                filter_table(brush,b.radius,true);
                // Only pixels in the footprint plus the read halo need
                // to suspend their stack. Other bins keep replaying.
                int halo = (int(data[data[brush+5]])+cell-1)/cell;
                x0 = x0>halo ? x0-halo : 0;
                y0 = y0>halo ? y0-halo : 0;
                x1 = x1+halo<cols ? x1+halo : cols-1;
                y1 = y1+halo<rows ? y1+halo : rows-1;
                for (int y=y0;y<=y1;++y) for (int x=x0;x<=x1;++x) {
                    auto& bin = bins[y*cols+x];
                    if (bin.last!=brush) {
                        bin.occupied |= slot;
                        bin.words.insert(bin.words.end(),{brush,0});
                        commands += 2;
                    }
                }
                int right=(x1+1)*cell, bottom=(y1+1)*cell;
                filters.push_back({{x0*cell,y0*cell,(right<w ? right : w)-x0*cell,
                                    (bottom<h ? bottom : h)-y0*cell},
                                   b.mode==PaintMode::spectral_blur});
                // Wide Gaussian output varies slowly. Keep every source tap,
                // then interpolate the filtered contribution only. Preserve
                // at least 32 intervals per radius and the native brush mask.
                auto& f=filters.back();
                int radius=int(data[data[brush+5]]);
                if (!building && b.mode==PaintMode::blur && radius>=128 &&
                    f.rect.w>=8 && f.rect.h>=8)
                    f.stride=radius>=512 ? 16 : radius>=256 ? 8 : 4;
            }
        }
        if (building) break;
        if (op++<page.first || op>page.end) continue;
        auto blur = [&](std::int64_t radius) {
            Word op = Word(data.size());
            data.insert(data.end(),{129+layer.depth,255,8|32,0,0,0,0});
            filter_table(op,radius,false);
            for (auto& bin : bins) {
                bin.occupied |= slot;
                bin.words.insert(bin.words.end(),{op,0});
            }
            commands += bins.size()*2;
            filters.push_back({{0,0,w,h}});
        };
        if (layer.visible && layer.opacity) {
            if (layer.blur) blur(layer.blur);
            for (auto radius : layer.extra_blurs) blur(radius);
        }
        const Word finish = Word(data.size());
        data.insert(data.end(),{1+layer.depth,bits(layer.visible ? layer.opacity : 0.f),layer.keep ? 1u : layer.under ? 2u : 0u});
        for (auto& bin : bins) {
            if (sparse && slot && !(bin.occupied & slot)) continue;
            bin.words.push_back(finish);
            ++commands;
            if (!layer.keep) {
                bin.occupied &= ~slot;
                if (layer.depth) bin.occupied |= std::uint64_t(1)<<(layer.depth-1);
            }
        }
        if (exhausted()) return false;
    }
    data.reserve(data.size()+commands);
    for (size_t i=0;i<bins.size();++i) {
        data[header+i] = Word(data.size());
        data.insert(data.end(),bins[i].words.begin(),bins[i].words.end());
    }
    data[header+bins.size()] = Word(data.size());
    commands=0; // bin words are now part of data
    return true;
}
