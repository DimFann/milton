// Private ComputeCanvas implementation. Build ordered brush, layer and filter commands for one tile or page.
struct Page { size_t first=0,end=SIZE_MAX,bank=0; size_t* stroke=nullptr; };
bool encode(const Snapshot& snapshot, const Viewport& view, int w, int h,
                   Word background, std::vector<Word>& data, std::vector<Filter>& filters,
                   int cell, bool& dense, bool& overflow,
                   const std::vector<Rect>& clips,int ox,int oy,
                   const std::atomic_bool* cancel,Page page,TileReport& stats,MaskPage& masks,Word& tasks)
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
    masks.clear();
    tasks=0;
    struct StrandTask { Word bin,offset; };
    std::vector<StrandTask> strands;
    MaskKey last_inline{};
    Word inline_offset=0;
    // A page can resume with populated accumulators. Only elide empty
    // finishes when we own the complete stream from transparent black.
    const bool sparse = !building && !page.first && page.end==SIZE_MAX
        && snapshot.scene->layers.size()>1;
    const auto& layers=snapshot.scene->layers;
    for (size_t k=building ? field_start : 0;k<layers.size();++k) {
        if (skip_strokes && k+1<layers.size()) continue;
        const auto& layer=layers[k];
        if (layer.depth>64) return false;
        // Field construction keeps delta and replacement weight in
        // slots 0 and 1. Only actual layers spill to the deep stack.
        Word depth=layer.depth+Word(building);
        const auto slot = layer.depth<64 ? std::uint64_t(1)<<layer.depth : 0;
        auto field_op=[&](Word type,Word id,Word mask,Rect region) {
            Word index=Word(data.size());
            data.insert(data.end(),{type,Word(id-page.bank*runs_per_page),mask});
            for (int y=region.t/cell;y<=(region.b-1)/cell;++y)
                for (int x=region.l/cell;x<=(region.r-1)/cell;++x) {
                    bins[y*cols+x].occupied |= slot;
                    bins[y*cols+x].words.push_back(index);
                    ++commands;
                }
        };
        if (layer.visible && layer.opacity) for (size_t i=layer.first;i<=layer.end(clips.size());++i) {
            if (building && i && snapshot.scene->strokes[i-1]->layer==layer.id && run_ids[i-1]>=0 && runs[run_ids[i-1]].end==i) {
                if (op++>=page.first && op<=page.end) {
                    if (size_t(run_ids[i-1])/runs_per_page!=page.bank) return false;
                    field_op(257,Word(run_ids[i-1]),0,{0,0,w,h});
                    if (exhausted()) return false;
                }
                if (k==field_layer && i==field_end) break;
            }
            if (i==layer.end(clips.size())) break;
            const auto& ref=snapshot.scene->strokes[i];
            auto clip=clips[i];
            if (ref->layer!=layer.id || clip.empty()) continue;
            if (op++<page.first || op>page.end) continue;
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
            data.insert(data.end(),{129+depth,b.rgba,flags,bits(b.hardness),bits(b.corner),
                                    0,0});
            if (!ref->masks.empty()) {
                const auto& chain=ref->masks;
                MaskKey key{&chain,ref->centered_mask};
                size_t points=0;
                bool small_contours=true;
                for (auto& mask:chain) {
                    if (mask.points.size()>2048) small_contours=false;
                    points+=mask.points.size();
                    measure.points+=mask.points.size();
                    if (mask.points.size()<3) return false;
                }
                // Intersections can reject a pixel after any contour. Allow
                // more total edges for layered selections to avoid repeated
                // full-tile mask passes, but bound each polygon scan.
                // Field bindings split otherwise ordinary tiles into pages.
                // Each page can share its own inline mask records. Only a
                // single-op retry needs an external mask because stream_stroke
                // replaces the commands following the brush header.
                if (small_contours && points<=4096 && !page.stroke
                    && points*8+128<command_words) {
                    if (!inline_offset || !(last_inline==key)) {
                        std::vector<ClipVertex> poly;
                        last_inline=key;
                        inline_offset=Word(data.size());
                        data.push_back(Word(chain.size()) | (key.centered ? 0x80000000u : 0u));
                        for (auto& mask:chain) {
                            if (!project_mask(mask,view,w,h,poly,cancel)) return false;
                            mask_record(data,mask,poly,0,poly.size());
                        }
                    }
                    data[brush+6]=inline_offset;
                } else {
                    size_t bit=0;
                    while (bit<masks.size() && !(masks[bit]==key)) ++bit;
                    if (bit==31) { overflow=true; return false; }
                    if (bit==masks.size()) masks.push_back(key);
                    data[brush+6]=0x80000000u | (1u<<bit);
                }
            }
            if (!building && !runs.empty() && run_ids[i]>=0) {
                if (size_t(run_ids[i])/runs_per_page!=page.bank) return false;
                field_op(258+layer.depth,Word(run_ids[i]),data[brush+6],clip);
                if (exhausted()) return false;
                continue;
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
            if (page.stroke) *page.stroke=i;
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
                    // At deep zoom most individual bristles miss the tile.
                    // Reject them before computing their rotated basis.
                    float c=1, s=0;
                    float mx=d.radius*1.5f+1, my=mx;
                    if (d.tip==Tip::rectangle) {
                        c=std::cos(d.angle); s=std::sin(d.angle);
                        // Bound the actual rotated tip and antialias fringe.
                        mx=std::abs(d.hx)+(d.radius+std::abs(d.dr))*(std::abs(c)+b.aspect*std::abs(s))+0.5f;
                        my=std::abs(d.hy)+(d.radius+std::abs(d.dr))*(std::abs(s)+b.aspect*std::abs(c))+0.5f;
                    } else if (d.aspect==1) mx=my=d.radius+0.5f;
                    // A feathered rectangle reaches zero at its geometric
                    // boundary. Reject subpixel dabs whose rotated bounds
                    // contain no sample center before uploading them.
                    if (d.tip==Tip::rectangle && b.hardness<1 && !d.hx && !d.hy && d.radius<.5f) {
                        float dx=std::abs(d.x-std::round(d.x)),dy=std::abs(d.y-std::round(d.y));
                        if (dx>mx-.4999f || dy>my-.4999f) return true;
                    }
                    if (d.x+mx<clip.l || d.x-mx>=clip.r || d.y+my<clip.t || d.y-my>=clip.b)
                        return true;
                    if (d.tip!=Tip::rectangle) {
                        c=std::cos(d.angle); s=std::sin(d.angle);
                    }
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
                if (!building && (b.mode==PaintMode::blur || b.mode==PaintMode::smooth_opacity) && radius>=128 &&
                    f.rect.w>=8 && f.rect.h>=8)
                    f.stride=radius>=512 ? 16 : radius>=256 ? 8 : 4;
            }
        }
        if (building && k==field_layer) break;
        if (op++<page.first || op>page.end) continue;
        auto blur = [&](std::int64_t radius) {
            Word op = Word(data.size());
            data.insert(data.end(),{129+depth,255,8|32,0,0,0,0});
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
        // The last root must run even in empty bins to capture transparent
        // paint or composite a previously captured backdrop.
        bool final_root=!building && k+1==layers.size() && (save_paint || skip_strokes);
        data.insert(data.end(),{1+depth,bits(layer.visible ? layer.opacity : 0.f),final_root ? 3u : layer.keep ? 1u : layer.under ? 2u : 0u});
        for (auto& bin : bins) {
            if (!final_root && sparse && slot && !(bin.occupied & slot)) continue;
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
    // Append a compact work list after the last bin. Each entry points
    // to an independent 8x8 stroke intersection in the ordered stream.
    // Two full-precision values per pixel and tip, 32 KiB per job.
    // Keep the heaviest jobs within 96 MiB. Unassigned entries retain
    // the sentinel and evaluate the original segments during composition.
    constexpr size_t capacity_jobs=3072;
    if (strands.size()>capacity_jobs) {
        auto weight=[&](StrandTask a){return bins[a.bin].words[a.offset+2];};
        std::nth_element(strands.begin(),strands.begin()+capacity_jobs,strands.end(),
            [&](StrandTask a,StrandTask b){return weight(a)>weight(b);});
        strands.resize(capacity_jobs);
    }
    Word job=0;
    for (auto task:strands) {
        data[data[header+task.bin]+task.offset+1]=job++;
        data.push_back(data[header+task.bin]+task.offset);
        data.push_back(task.bin);
    }
    tasks=Word(strands.size());
    commands=0; // bin words are now part of data
    return true;
}
