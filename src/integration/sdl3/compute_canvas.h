#pragma once

#include "canvas/raster.h"
#include "canvas/clip_polygon.h"
#include "compute_finish.h"
#include "tile_recovery.h"
#include <SDL3/SDL.h>
#include <cstring>
#include <mutex>

namespace mlt {

// Vulkan compute rasterizer for SDL's GPU renderer. The caller supplies the
// compiled canvas.comp shader, renderer-owned RGBA32 output and snapshot.
// False requests CPU fallback when the view exceeds device or command limits.
class ComputeCanvas {
    using Word = std::uint32_t;
    SDL_GPUDevice* device = nullptr;
    SDL_GPUComputePipeline* pipeline = nullptr;
    SDL_GPUTexture* output = nullptr;
    SDL_GPUTexture* precise = nullptr;
    ComputeFinish* resolve = nullptr;
    SDL_GPUBuffer* scratch = nullptr;
    Word scratch_bytes = 0;
    SDL_GPUBuffer* storage = nullptr;
    SDL_GPUTransferBuffer* staging = nullptr;
    Word capacity = 0, width = 0, height = 0;
    bool attempted = false;

    static Word bits(float f) {
        Word value;
        std::memcpy(&value,&f,sizeof(value));
        return value;
    }

    struct Bin {
        std::vector<Word> words;
        Word last = 0, count = 0;
    };

    struct Region { int x,y,w,h; };

    // Half-open screen rectangles. Work backwards through the paint order:
    // a filter needs its input under its mask plus its own kernel. Sibling
    // layers inherit their parent's reads, never another sibling's margin.
    struct Rect {
        int l,t,r,b;
        bool empty() const { return l>=r || t>=b; }
        Rect intersect(Rect a) const {
            return {l>a.l?l:a.l,t>a.t?t:a.t,r<a.r?r:a.r,b<a.b?b:a.b};
        }
        Rect grow(int n) const { return {l-n,t-n,r+n,b+n}; }
        void extend(Rect a) {
            if (a.l<l) l=a.l;
            if (a.t<t) t=a.t;
            if (a.r>r) r=a.r;
            if (a.b>b) b=a.b;
        }
        static Rect project(const Bounds& box,const Viewport& view,Rect fallback) {
            auto a=box.low,b=box.high;
            Rect result{INT32_MAX,INT32_MAX,INT32_MIN,INT32_MIN};
            for (Point corner : {a,b,Point{a.x,b.y},Point{b.x,a.y}}) {
                Point p;
                if (!view.to_pixel(corner,p) || std::abs(double(p.x))>1e8 || std::abs(double(p.y))>1e8)
                    return fallback;
                result.extend({int(p.x)-2,int(p.y)-2,int(p.x)+3,int(p.y)+3});
            }
            return result;
        }
    };

    // A change at the end of a root layer cannot affect earlier blur
    // strokes or sibling layers. Only its layer filters spread the change.
    // Fall back to the full dependency margin for mixed or nested edits.
    static int edit_margin(const Scene& old,const Scene& next,const Viewport& view,int limit) {
        size_t i=0;
        while (i<old.strokes.size() && i<next.strokes.size() && old.strokes[i]==next.strokes[i]) ++i;
        if (i==old.strokes.size() && i==next.strokes.size()) return 0;
        auto id=(i<old.strokes.size() ? old : next).strokes[i]->layer;
        const auto* layer=next.find(id);
        if (!layer || layer->depth) return limit;
        size_t a=old.strokes.size(), b=next.strokes.size();
        while (a>i && b>i && old.strokes[a-1]==next.strokes[b-1]) {
            if (next.strokes[b-1]->layer==id) return limit;
            --a;
            --b;
        }
        for (size_t j=i;j<a;++j) if (old.strokes[j]->layer!=id) return limit;
        for (size_t j=i;j<b;++j) if (next.strokes[j]->layer!=id) return limit;
        int margin = 1+composite::kernel(layer->blur,view);
        for (auto radius : layer->extra_blurs) {
            margin+=composite::kernel(radius,view);
            if (margin>=limit) return limit;
        }
        return margin<limit ? margin : limit;
    }

    struct BlurRun { size_t first,end; Rect bounds; };
    std::vector<BlurRun> runs;
    std::vector<int> run_ids;
    SDL_GPUBuffer* fields=nullptr;
    Word field_bytes=0;
    struct FieldGrid { int width,height,x,y; };
    FieldGrid field_grid{};
    int spacing=1;
    bool building=false;

    int plan(const Scene& scene,const Viewport& view,const std::vector<Rect>& bounds,
                    Rect core,int limit,std::vector<Rect>& clips) {
        Rect reads[66]{core}, total=core, outer=core.grow(limit);
        clips.resize(bounds.size());
        for (size_t i=scene.layers.size();i>0;--i) {
            auto& layer=scene.layers[i-1];
            Rect input=reads[layer.depth];
            if (layer.blur) input=input.grow(composite::kernel(layer.blur,view)).intersect(outer);
            for (auto radius : layer.extra_blurs)
                input=input.grow(composite::kernel(radius,view)).intersect(outer);
            for (size_t j=scene.strokes.size();j>0;--j) {
                auto& s=*scene.strokes[j-1];
                if (s.layer!=layer.id) continue;
                if (!building && !runs.empty() && run_ids[j-1]>=0) {
                    auto& run=runs[run_ids[j-1]];
                    if (j-1==run.first) clips[j-1]=input.intersect(run.bounds.grow(2*spacing));
                    continue;
                }
                auto& clip=clips[j-1];
                clip=input.intersect(bounds[j-1]);
                if (clip.empty()) continue;
                auto mode=s.brush.mode;
                if (mode==PaintMode::blur || mode==PaintMode::spectral_blur || mode==PaintMode::smooth_opacity)
                    input.extend(clip.grow(composite::kernel(s.brush.radius,view,true)).intersect(outer));
            }
            reads[layer.depth+1]=input;
            total.extend(input);
        }
        return int(std::fmax(1.,std::fmax(std::fmax(core.l-total.l,core.t-total.t),
                                         std::fmax(total.r-core.r,total.b-core.b))));
    }

    struct Page { size_t first=0,end=SIZE_MAX; };
    bool encode(const Snapshot& snapshot, const Viewport& view, int w, int h,
                       Word background, std::vector<Word>& data, std::vector<Region>& filters,
                       bool& spectral, int cell, bool& dense, bool& overflow,
                       const std::vector<Rect>& clips,int ox,int oy,
                       const std::atomic_bool* cancel,Page page)
    {
        // Offsets are word indices. Each bin references shared brush and dab
        // records, so a large brush crossing many bins stores its geometry once.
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
        for (const auto& layer : snapshot.scene->layers) {
            if (layer.depth>64) return false;
            auto field_op=[&](Word type,Word id) {
                Word index=Word(data.size());
                data.insert(data.end(),{type,id});
                for (auto& bin:bins) bin.words.push_back(index);
                commands+=bins.size();
            };
            if (layer.visible && layer.opacity) for (size_t i=0;i<=clips.size();++i) {
                if (building && i && run_ids[i-1]>=0 && runs[run_ids[i-1]].end==i) {
                    field_op(257,Word(run_ids[i-1]));
                    if (i==runs.back().end) break;
                }
                if (i==clips.size()) break;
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
                    if (matches(ref->masks)) data[brush+6]=mask_offset;
                    else {
                        write_masks=true;
                        previous_masks=&ref->masks;
                        data[brush+6]=mask_offset=Word(data.size());
                        data.push_back(Word(ref->masks.size()));
                    }
                }
                if (write_masks) for (auto& mask : ref->masks) {
                    if (mask.points.size()<3) return false;
                    // Only clip the raster request. The document keeps the
                    // complete polygon for offscreen fill, pan and export.
                    double extent=std::abs(double(view.anchor.x))+std::abs(double(view.anchor.y))+w+h+4;
                    std::vector<ClipVertex> poly;
                    poly.reserve(mask.points.size());
                    bool outside=false;
                    for (auto p:mask.points) {
                        double x=distance_axis(p.x,view.center.x)/view.units_per_pixel;
                        double y=distance_axis(p.y,view.center.y)/view.units_per_pixel;
                        outside |= std::abs(x)>extent || std::abs(y)>extent;
                        poly.push_back({x,y});
                    }
                    if (outside) clip_polygon(poly,-extent,-extent,extent,extent);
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
                            bin.words.insert(bin.words.end(),{brush,0});
                            commands+=2;
                        }
                    continue;
                }
                auto before = commands;
                int x0 = cols, x1 = -1, y0 = rows, y1 = -1;
                Dab last{};
                bool have_last = false;
                auto emit = [&](const Dab& d) {
                    // Projected samples can coincide at low zoom. Coverage is
                    // the maximum over dabs, so exact repetitions add nothing.
                    if (have_last && last.x==d.x && last.y==d.y && last.radius==d.radius &&
                        last.angle==d.angle && last.aspect==d.aspect && last.opacity==d.opacity) return true;
                    last = d;
                    have_last = true;
                    float c=std::cos(d.angle), s=std::sin(d.angle);
                    float mx=d.radius*1.5f+1, my=mx;
                    if (d.tip==Tip::rectangle) {
                        // Bound the actual rotated tip and antialias fringe.
                        mx=d.radius*(std::abs(c)+b.aspect*std::abs(s))+0.5f;
                        my=d.radius*(std::abs(s)+b.aspect*std::abs(c))+0.5f;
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
                    for (int y=top;y<=bottom;++y) for (int x=left;x<=right;++x) {
                        auto& bin = bins[y*cols+x];
                        if (bin.last!=brush) {
                            bin.last = brush;
                            bin.words.push_back(brush);
                            bin.count = Word(bin.words.size());
                            bin.words.push_back(0);
                            commands += 2;
                        }
                        ++bin.words[bin.count];
                        bin.words.push_back(index);
                        ++commands;
                        if (exhausted()) return false;
                        // Only the inner per-stroke loop traverses this many
                        // dabs. Unrelated strokes must not trigger a retry.
                        auto count=bin.words[bin.count];
                        if (count>32768u && cell>8) { dense = true; return false; }
                        // A negative width marks a coverage continuation. Each
                        // bin resumes only its own stroke, before any blur pass.
                        if (count>8192 && (count-1)%8192==0)
                            filters.push_back({x*cell,y*cell,-cell,cell});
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
                if (!sample_stroke(*ref,view,w,h,[&](const Dab& d) {
                    if (cancel && cancel->load()) return false;
                    if (run && (d.x!=best[0].x || d.y!=best[0].y || d.radius!=0.5f) && !flush()) return false;
                    if (d.radius!=0.5f || d.x!=std::trunc(d.x) || d.y!=std::trunc(d.y)) return emit(d);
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
                            bin.words.insert(bin.words.end(),{brush,0});
                            commands += 2;
                        }
                    }
                    if (b.mode==PaintMode::spectral_blur) spectral = true;
                    filters.push_back({x0*cell,y0*cell,(x1-x0+1)*cell,(y1-y0+1)*cell});
                }
            }
            if (building) break;
            if (op++<page.first || op>page.end) continue;
            auto blur = [&](std::int64_t radius) {
                Word op = Word(data.size());
                data.insert(data.end(),{129+layer.depth,255,8|32,0,0,0,0});
                filter_table(op,radius,false);
                for (auto& bin : bins) bin.words.insert(bin.words.end(),{op,0});
                commands += bins.size()*2;
                filters.push_back({0,0,w,h});
            };
            if (layer.visible && layer.opacity) {
                if (layer.blur) blur(layer.blur);
                for (auto radius : layer.extra_blurs) blur(radius);
            }
            const Word finish = Word(data.size());
            data.insert(data.end(),{1+layer.depth,bits(layer.visible ? layer.opacity : 0.f)});
            commands += bins.size();
            if (exhausted()) return false;
            for (auto& bin : bins) bin.words.push_back(finish);
        }
        data.reserve(data.size()+commands);
        for (size_t i=0;i<bins.size();++i) {
            data[header+i] = Word(data.size());
            data.insert(data.end(),bins[i].words.begin(),bins[i].words.end());
        }
        data[header+bins.size()] = Word(data.size());
        return true;
    }

    bool allocate(Word w, Word h, Word bytes)
    {
        if (!output || w!=width || h!=height) {
            if (output) SDL_ReleaseGPUTexture(device,output);
            if (precise) SDL_ReleaseGPUTexture(device,precise);
            precise = nullptr;
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = width = w;
            info.height = height = h;
            info.num_levels = info.layer_count_or_depth = 1;
            output = SDL_CreateGPUTexture(device,&info);
            if (output && resolve) {
                info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
                info.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
                precise = SDL_CreateGPUTexture(device,&info);
            }
        }
        if (!output || (resolve && !precise)) return false;
        if (capacity < bytes) {
            if (storage) SDL_ReleaseGPUBuffer(device,storage);
            if (staging) SDL_ReleaseGPUTransferBuffer(device,staging);
            capacity = 0;
            Word size = 4096;
            while (size<bytes) size *= 2;
            SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,size};
            SDL_GPUTransferBufferCreateInfo t{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,size};
            storage = SDL_CreateGPUBuffer(device,&b);
            staging = SDL_CreateGPUTransferBuffer(device,&t);
            if (!storage || !staging) return false;
            capacity = size;
        }
        return true;
    }

public:
    unsigned blur_runs=0;
    bool reused_blur=false;
    std::atomic<unsigned> recovered_tiles{0}, split_tiles{0}, command_pages{0};
#if !defined(TESTING)
private:
    static constexpr Word command_words=16*1024*1024;
public:
#else
    Word command_words=16*1024*1024;
#endif
#if defined(TESTING)
    bool force_first_recovery=false;
#endif
    ComputeCanvas() = default;
    ComputeCanvas(const ComputeCanvas&) = delete;
    ComputeCanvas& operator=(const ComputeCanvas&) = delete;
    ~ComputeCanvas() {
        if (fields) SDL_ReleaseGPUBuffer(device,fields);
        if (scratch) SDL_ReleaseGPUBuffer(device,scratch);
        if (precise) SDL_ReleaseGPUTexture(device,precise);
        if (output) SDL_ReleaseGPUTexture(device,output);
        if (storage) SDL_ReleaseGPUBuffer(device,storage);
        if (staging) SDL_ReleaseGPUTransferBuffer(device,staging);
        if (pipeline) SDL_ReleaseGPUComputePipeline(device,pipeline);
    }

    // The optional resolve pass consumes a matching rgba16f canvas shader.
    bool init(SDL_Renderer* renderer, const Uint8* code, size_t bytes, ComputeFinish* finish = nullptr) {
        auto* gpu = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
            SDL_PROP_RENDERER_GPU_DEVICE_POINTER,nullptr));
        return init_device(gpu,code,bytes,finish);
    }

    bool init_device(SDL_GPUDevice* gpu,const Uint8* code,size_t bytes,ComputeFinish* finish = nullptr) {
        if (attempted) return pipeline!=nullptr;
        attempted = true;
        resolve = finish;
        device = gpu;
        if (!device || !(SDL_GetGPUShaderFormats(device)&SDL_GPU_SHADERFORMAT_SPIRV)) return false;
        SDL_GPUComputePipelineCreateInfo info{};
        info.code = code;
        info.code_size = bytes;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.num_uniform_buffers = 1;
        info.num_readwrite_storage_buffers = 2;
        info.num_readonly_storage_buffers = info.num_readwrite_storage_textures = 1;
        info.threadcount_x = info.threadcount_y = 8;
        info.threadcount_z = 1;
        pipeline = SDL_CreateGPUComputePipeline(device,&info);
        return pipeline!=nullptr;
    }

private:
    struct Tile {
        int w,h,left,top,pad,levels,phase = 0,cell = 32;
        Region range{};
        int partial=0, building=0,reserved[2]{};
        FieldGrid grid{};
        int spacing=1,padding[3]{};
    };
    SDL_GPUFence* outstanding = nullptr;
    bool drain() {
        if (!outstanding) return true;
        bool ready=SDL_WaitForGPUFences(device,true,&outstanding,1);
        SDL_ReleaseGPUFence(device,outstanding);
        outstanding=nullptr;
        return ready;
    }
    std::mutex submission;
    Frame previous;
    Word previous_bg = 0;
    Viewport grid{};
    bool grid_valid = false;

    bool dispatch(Tile tile, const Snapshot& scene, const Viewport& view, Word background,const std::vector<Rect>& clips,
                  bool& overflow,const std::atomic_bool* cancel) {
        std::vector<Word> data;
        std::vector<Region> filters;
        bool spectral = false;
        // Subdivide only overcrowded tiles. Stop at an 8x8 workgroup,
        // bounding both the per-pixel loop and total command storage.
        for (;;) {
            bool dense = false;
            if (encode(scene,view,tile.w,tile.h,background,data,filters,spectral,tile.cell,dense,overflow,clips,tile.left-tile.pad,tile.top-tile.pad,cancel,{})) break;
            if (overflow) {
                if (building) return false;
                // Split the paint stream at operation boundaries. A whole
                // layer may span many uploads but is composited only once.
                size_t count=scene.scene->layers.size();
                for (const auto& l:scene.scene->layers) if (l.visible && l.opacity)
                    for (size_t j=0;j<clips.size();++j)
                        if (scene.scene->strokes[j]->layer==l.id && !clips[j].empty()) ++count;
                if (count<2) return false;
                bool pigment=false;
                for (const auto& stroke:scene.scene->strokes)
                    if (stroke->brush.mode==PaintMode::spectral_blur) { pigment=true; break; }
                // Scratch must stay alive across all pages of this tile.
                std::lock_guard<std::mutex> lock(submission);
                auto send=[&](auto&& self,Page page) -> bool {
                    if (cancel && cancel->load()) return false;
                    data.clear();
                    filters.clear();
                    overflow=dense=false;
                    if (!encode(scene,view,tile.w,tile.h,background,data,filters,pigment,
                                tile.cell,dense,overflow,clips,tile.left-tile.pad,tile.top-tile.pad,cancel,page)) {
                        if (page.end-page.first<=1 || !overflow) return false;
                        size_t mid=page.first+(page.end-page.first)/2;
                        return self(self,{page.first,mid}) && self(self,{mid,page.end});
                    }
                    tile.partial=page.end!=count;
                    ++command_pages;
                    return upload(tile,data,filters,pigment,overflow,cancel,page.first!=0);
                };
                if (send(send,{0,count/2}) && send(send,{count/2,count})) return true;
                overflow=true;
                return false;
            }
            if (!dense) return false;
            if (tile.cell<=8) { overflow = true; return false; }
            tile.cell /= 2;
            filters.clear();
            spectral = false;
        }
        // Workers share only the upload buffers and GPU scratch planes.
        // Serialize submission so the next tile can safely reuse both.
        std::lock_guard<std::mutex> lock(submission);
        return upload(tile,data,filters,spectral,overflow,cancel,false);
    }

    bool upload(Tile tile,const std::vector<Word>& data,const std::vector<Region>& filters,
                bool spectral,bool& overflow,const std::atomic_bool* cancel,bool resume) {
        if (cancel && cancel->load()) return false;
        Word bytes = Word(data.size()*sizeof(Word));
        if (!allocate(width,height,bytes)) { overflow=true; return false; }
        Word required = (resume || tile.partial || !filters.empty() || tile.levels>9)
            ? Word(tile.w*tile.h*(tile.levels+(spectral ? 7 : 2))*16) : 16;
        if (required>121*1024*1024) { overflow=true; return false; }
        if (scratch_bytes<required) {
            if (scratch) SDL_ReleaseGPUBuffer(device,scratch);
            SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,required};
            scratch = SDL_CreateGPUBuffer(device,&b);
            scratch_bytes = scratch ? required : 0;
            if (!scratch) { overflow=true; return false; }
        }
        auto* ptr = SDL_MapGPUTransferBuffer(device,staging,true);
        if (!ptr) return false;
        std::memcpy(ptr,data.data(),bytes);
        SDL_UnmapGPUTransferBuffer(device,staging);
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{staging,0};
        SDL_GPUBufferRegion dst{storage,0,bytes};
        SDL_UploadToGPUBuffer(copy,&src,&dst,true);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUStorageTextureReadWriteBinding binding{resolve ? precise : output,0,0,false};
        SDL_GPUStorageBufferReadWriteBinding work[]={{scratch,false},{fields,false}};
        tile.building=building;
        tile.grid=field_grid;
        tile.spacing=spacing;
        // Each filter suspends the stream, gathers horizontal sums, then
        // applies the vertical pass before continuing the remaining commands.
        // Keep the stream cursor and layer stack in scratch across submissions.
        // Split only between complete filters so presentation can interleave.
        constexpr Word batch = 64;
        for (Word i=0;i<=filters.size()*2;++i) {
            if (i>1 && (i-1)%(2*batch)==0) {
                if (!submit(cmd,true) || (cancel && cancel->load())) return false;
                cmd=SDL_AcquireGPUCommandBuffer(device);
                if (!cmd) return false;
            }
            tile.phase = i==0 ? (resume ? 4 : 0) : (i%2 ? 1 : 2);
            tile.range = i ? filters[(i-1)/2] : Region{0,0,tile.w,tile.h};
            if (tile.range.w<0) {
                if (tile.phase==1) continue;
                tile.phase=3;
                tile.range.w=-tile.range.w;
            }
            SDL_PushGPUComputeUniformData(cmd,0,&tile,sizeof(tile));
            auto* pass = SDL_BeginGPUComputePass(cmd,&binding,1,work,2);
            SDL_BindGPUComputePipeline(pass,pipeline);
            SDL_BindGPUComputeStorageBuffers(pass,0,&storage,1);
            SDL_DispatchGPUCompute(pass,(tile.range.w+7)/8,(tile.range.h+7)/8,1);
            SDL_EndGPUComputePass(pass);
        }
        return submit(cmd,cancel || resume || tile.partial || filters.size()>batch);
    }

    bool submit(SDL_GPUCommandBuffer* cmd,bool throttle) {
        if (!throttle) return SDL_SubmitGPUCommandBuffer(cmd);
        // Leave room in the shared queue for presentation. Overlap the
        // current submission with the preceding one, then wait on the worker.
        auto* fence=SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (!fence) return false;
        bool ready=drain();
        outstanding=fence;
        return ready;
    }

    #include "compute_blur.inl"

    bool rasterize(const Snapshot& scene,const Viewport& view,Word background,int w,int h,
                   const std::atomic_bool* cancel = nullptr, Rect covered = {}) {
        if (!pipeline || !scene.scene || view.units_per_pixel<=0 || w<=0 || h<=0
            || Word(w)*std::uint64_t(h)>(1ull<<26)) return false;
        recovered_tiles=0;
        split_tiles=0;
        command_pages=0;
        int levels = 2;
        for (auto& layer : scene.scene->layers) {
            if (layer.depth>64) return false;
            if (int(layer.depth)+2>levels) levels = int(layer.depth)+2;
        }
        Bounds dirty{};
        bool reuse = previous.source.scene && previous_bg==background && previous.same_view(view,w,h)
            && raster::changes(*previous.source.scene,*scene.scene,dirty);
        int border = raster::padding(*scene.scene,view);
        int margin = reuse ? edit_margin(*previous.source.scene,*scene.scene,view,border) : border;
        previous = {}; // A partial submission must never become a cache hit.
        if (!allocate(w,h,4)) return false;
        // Keep the output allocation across edits. Include all possible
        // downstream filter reads, then restrict the dispatched core. The
        // reverse pass adds the input halo separately for each such core.
        Rect update{0,0,w,h};
        if (reuse) {
            if (dirty.low.x>dirty.high.x) update = {};
            else update = update.intersect(Rect::project(dirty,view,update).grow(margin));
        }
        std::vector<Rect> bounds;
        bounds.reserve(scene.scene->strokes.size());
        for (auto& ref : scene.scene->strokes)
            bounds.push_back(Rect::project(ref->bounds,view,{-border,-border,w+border,h+border}));
        runs.clear();
        reused_blur=false;
        if (!update.empty()) {
            bool eligible=border>=256 && levels==2 && scene.scene->layers.size()==1
                && scene.scene->layers.front().visible && scene.scene->layers.front().opacity;
            reused_blur=eligible && reuse_blur(*scene.scene,view,w,h);
            if (!reused_blur) {
                bool had_fields=bool(cached.scene);
                cached={};
                if (eligible && !prepare_blur(scene,view,bounds,w,h,cancel)) runs.clear();
                // An earlier edit can propagate through the entire field.
                if (reuse && (had_fields || !runs.empty())) {
                    update={0,0,w,h};
                    reuse=false;
                }
            }
        }
        blur_runs=unsigned(runs.size());
        if (!fields && !reserve_fields(16)) return false;
        // Use larger tiles when the actual stack and filter planes fit.
        // This avoids replaying the same wide blur margins many times.
        // Pigment scratch is needed only for tiles that actually execute
        // a spectral brush. Offscreen pigment strokes must not shrink
        // every tile and multiply work on the same blur margins.
        auto scratch_edge=[&](int planes) {
            int size=border>256 ? 1408 : 1024;
            while (size*size*(levels+planes)*16>121*1024*1024) size-=32;
            return size;
        };
        int edge=scratch_edge(2), spectral_edge=scratch_edge(7);
        // Deep groups use additional scratch planes. Keep the full halo
        // whenever it fits, including tiles with no filter commands.
        int max_pad=(edge-128)/2;
        if (border>max_pad) border=max_pad;
        int side = border>1 ? edge-2*border : (levels>9 ? edge-2 : 1024);
        // Avoid forcing tiny cores on the entire scene when only a few
        // tiles actually need the maximum halo. Split those before upload.
        if (side<512 && edge>=512) side=512;
        auto visit = [&](auto&& self,int x,int y,int tw,int th) -> bool {
            if (cancel && cancel->load()) return false;
            std::vector<Rect> clips;
            int pad=plan(*scene.scene,view,bounds,{x,y,x+tw,y+th},border,clips);
            int limit=edge;
            if (pad>1 && (tw+2*pad>spectral_edge || th+2*pad>spectral_edge)) {
                for (size_t i=0;i<clips.size();++i) {
                    if (clips[i].empty() || scene.scene->strokes[i]->brush.mode!=PaintMode::spectral_blur) continue;
                    limit=spectral_edge;
                    int available=(limit-128)/2;
                    if (pad>available)
                        pad=plan(*scene.scene,view,bounds,{x,y,x+tw,y+th},available,clips);
                    break;
                }
            }
            if (border>1 && (tw+2*pad>limit || th+2*pad>limit)) {
                if (tw>=th) return self(self,x,y,tw/2,th) && self(self,x+tw/2,y,tw-tw/2,th);
                return self(self,x,y,tw,th/2) && self(self,x,y+th/2,tw,th-th/2);
            }
            Tile tile{tw+2*pad,th+2*pad,x,y,pad,levels};
            // At overview scales many whole strokes occupy only a handful
            // of pixels. Keep their dab lists local to a single workgroup.
            size_t tiny_samples = 0;
            for (size_t i=0;i<clips.size();++i)
                if (!clips[i].empty() && bounds[i].r-bounds[i].l<=32 && bounds[i].b-bounds[i].t<=32)
                    tiny_samples+=scene.scene->strokes[i]->samples.size();
            if (tiny_samples>50000) tile.cell=8;
            Viewport local = view;
            if (!translate(view.anchor.x,pad-x,local.anchor.x) || !translate(view.anchor.y,pad-y,local.anchor.y))
                return false;
            Bounds region{};
            for (Point corner : {Point{-2,-2},Point{tile.w+2,-2},Point{-2,tile.h+2},Point{tile.w+2,tile.h+2}}) {
                Point point;
                if (!local.to_canvas(corner,point)) return false;
                if (corner.x==-2 && corner.y==-2) region={point,point};
                else region.extend(point);
            }
            if (reuse && !region.overlaps(dirty)) return true;
            bool overflow = false;
#if defined(TESTING)
            if (!(force_first_recovery && !x && !y))
#endif
            {
                if (dispatch(tile,scene,local,background,clips,overflow,cancel)) return true;
            }
            if (cancel && cancel->load()) return false;
            if (!overflow || (tw<=32 && th<=32)) {
                SDL_Log("Recovering GPU tile at %d,%d (%dx%d): %s",x,y,tw,th,
                        overflow ? "tile command or allocation budget" : SDL_GetError());
                ++recovered_tiles;
                return recover_tile(device,resolve ? precise : output,resolve!=nullptr,
                                    scene,view,background,x,y,tw,th,cancel);
            }
            ++split_tiles;
            if (tw>=th) return self(self,x,y,tw/2,th) && self(self,x+tw/2,y,tw-tw/2,th);
            return self(self,x,y,tw,th/2) && self(self,x,y+th/2,tw,th-th/2);
        };
        // Keep tile boundaries fixed on the painted surface across pans,
        // including the separate strips rendered around an idle viewport.
        int dx=0,dy=0;
        if (!grid_valid || !offset(view,grid,dx,dy)) {
            grid=view;
            grid_valid=true;
        }
        int left=(dx%side-side)%side, top=(dy%side-side)%side;
        const int cols=(w-left+side-1)/side, count=cols*((h-top+side-1)/side);
        std::atomic<int> next{0};
        std::atomic_bool failed{false};
        auto process = [&]() {
            while (!failed.load()) {
                int index=next.fetch_add(1);
                if (index>=count) break;
                int x=left+(index%cols)*side, y=top+(index/cols)*side;
                Rect part = update.intersect({x,y,x+side,y+side});
                auto paint = [&](Rect a) {
                    return a.empty() || visit(visit,a.l,a.t,a.r-a.l,a.b-a.t);
                };
                Rect skip=part.intersect(covered);
                // Exclude only output pixels. Each strip still walks the
                // entire filter chain and reads across the shared edge.
                bool ok = skip.empty() ? paint(part) :
                    paint({part.l,part.t,part.r,skip.t}) && paint({part.l,skip.b,part.r,part.b})
                    && paint({part.l,skip.t,skip.l,skip.b}) && paint({skip.r,skip.t,part.r,skip.b});
                if (!ok) failed.store(true);
            }
        };
        // Limit parallel command storage and leave a core for presentation.
        SDL_Thread* helpers[2]{};
        if (count>=4 && scene.scene->strokes.size()>=256 && SDL_GetSystemRAM()>=8192) {
            auto run = [](void* arg) -> int { (*static_cast<decltype(process)*>(arg))(); return 0; };
            for (int i=0;i<2 && i+3<=SDL_GetNumLogicalCPUCores();++i)
                helpers[i]=SDL_CreateThread(run,"Canvas bins",&process);
        }
        process();
        for (auto* helper : helpers) if (helper) SDL_WaitThread(helper,nullptr);
        if (!drain() || failed.load()) return false;
        previous = {w,h,{},scene,view};
        previous_bg = background;
        return true;
    }

    void resolve_color(SDL_GPUCommandBuffer* cmd) {
        if (resolve) {
            ComputeFinish::Params params{};
            params.dither = 1;
            resolve->dispatch(cmd,precise,output,width,height,params);
        }
    }

public:
    // Source pixel containing the destination's top-left corner. Fractional
    // translations need fresh sampling. Allow small rounding errors from
    // accumulating integer canvas units over multiple rotated drag events.
    static bool offset(const Viewport& source,const Viewport& dest,int& x,int& y) {
        double a,b;
        if (source.units_per_pixel!=dest.units_per_pixel || source.rotation!=dest.rotation
            || source.mirrored!=dest.mirrored || !source.project(dest.center,a,b)) return false;
        a-=dest.anchor.x;
        b-=dest.anchor.y;
        if (std::abs(a)>1e8 || std::abs(b)>1e8 || std::abs(a-std::round(a))>1.0/128
            || std::abs(b-std::round(b))>1.0/128) return false;
        x=int(std::round(a));
        y=int(std::round(b));
        return true;
    }

    // After init, a worker with exclusive ownership can replay a snapshot
    // without touching the SDL renderer. Publish on the window thread.
    bool prepare(const Snapshot& scene,const Viewport& view,Word background,int w,int h,
                 const std::atomic_bool* cancel) {
        return rasterize(scene,view,background,w,h,cancel);
    }

    bool draw(SDL_Texture* target, const Snapshot& scene, const Viewport& view, Word background) {
        return target && rasterize(scene,view,background,target->w,target->h) && publish(target);
    }

    // Run on a fresh surface while the foreground rasterizer is idle.
    // Borrow its pipeline and scratch buffers, leaving its resolved and
    // high precision edit surfaces available for sampling and future edits.
    bool prepare_edges(ComputeCanvas& owner,const Frame& frame,Word bg,SDL_Rect covered,
                       const std::atomic_bool* cancel) {
        if (device || !owner.pipeline) return false;
        device=owner.device;
        resolve=owner.resolve;
        grid=owner.grid;
        grid_valid=owner.grid_valid;
        auto exchange = [&]() {
            std::swap(pipeline,owner.pipeline);
            std::swap(scratch,owner.scratch);
            std::swap(scratch_bytes,owner.scratch_bytes);
            std::swap(cached,owner.cached);
            std::swap(fields,owner.fields);
            std::swap(field_bytes,owner.field_bytes);
            std::swap(storage,owner.storage);
            std::swap(staging,owner.staging);
            std::swap(capacity,owner.capacity);
        };
        exchange();
        bool ok=rasterize(frame.source,frame.view,bg,frame.width,frame.height,cancel,
            {covered.x,covered.y,covered.x+covered.w,covered.y+covered.h});
        exchange();
        return ok;
    }

    // The renderer presents a separate copy. Reuse the resolved edit
    // surface as the center of a pan cache, including after a history hit.
    bool remember(SDL_Texture* source,const Frame& frame) {
        if (!output || width!=Word(source->w) || height!=Word(source->h)) return false;
        if (previous.matches(frame.source,frame.view,frame.width,frame.height)) return true;
        auto* src=ComputeFinish::texture(source);
        if (!src) return false;
        auto* cmd=SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        previous={};
        auto* pass=SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{src},to{output};
        SDL_CopyGPUTextureToTexture(pass,&from,&to,width,height,1,false);
        SDL_EndGPUCopyPass(pass);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    // Assemble a viewport or refill overlapping parts of an edge strip.
    // Every rectangle is in the previous cache's coordinate system.
    bool crop(SDL_Texture* target,int x,int y,int pad,SDL_Texture* const edges[4],
              const SDL_Rect areas[4]) const {
        auto* dst=ComputeFinish::texture(target);
        if (!dst || !output) return false;
        SDL_GPUTexture* sources[5]={output};
        for (int i=0;i<4;++i)
            if (!(sources[i+1]=ComputeFinish::texture(edges[i]))) return false;
        auto* cmd=SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        auto* pass=SDL_BeginGPUCopyPass(cmd);
        for (int i=0;i<5;++i) {
            SDL_Rect area=i ? areas[i-1] : SDL_Rect{pad,pad,int(width),int(height)};
            auto part=Rect{x,y,x+target->w,y+target->h}.intersect(
                {area.x,area.y,area.x+area.w,area.y+area.h});
            if (part.empty()) continue;
            SDL_GPUTextureLocation from{sources[i]},to{dst};
            from.x=part.l-area.x;
            from.y=part.t-area.y;
            to.x=part.l-x;
            to.y=part.t-y;
            SDL_CopyGPUTextureToTexture(pass,&from,&to,part.r-part.l,part.b-part.t,1,false);
        }
        SDL_EndGPUCopyPass(pass);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    bool publish(SDL_Texture* target,SDL_Texture* reuse=nullptr,int x=0,int y=0) {
        auto* shared = reuse ? ComputeFinish::texture(reuse) : nullptr;
        if (reuse && !shared) return false;
        auto* dest = ComputeFinish::texture(target);
        if (!dest || target->format!=SDL_PIXELFORMAT_RGBA32 || !previous.source.scene
            || int(width)!=target->w || int(height)!=target->h) return false;
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return false;
        resolve_color(cmd);
        auto* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation from{output}, to{dest};
        SDL_CopyGPUTextureToTexture(copy,&from,&to,width,height,1,false);
        if (shared) {
            Rect area=Rect{0,0,int(width),int(height)}.intersect({x,y,x+reuse->w,y+reuse->h});
            if (!area.empty()) {
                from.texture=shared;
                from.x=area.l-x;
                from.y=area.t-y;
                to.x=area.l;
                to.y=area.t;
                SDL_CopyGPUTextureToTexture(copy,&from,&to,area.r-area.l,area.b-area.t,1,false);
            }
        }
        SDL_EndGPUCopyPass(copy);
        return SDL_SubmitGPUCommandBuffer(cmd);
    }

    // Offscreen renders have independent state. Only the final resolution
    // crosses the GPU/CPU boundary, even for fractional crops.
    bool export_pixels(void* pixels,const Snapshot& scene,const Viewport& view,Word background,
                       int w,int h,ComputeFinish* scaler=nullptr,int out_w=0,int out_h=0,
                       double crop_w=0,double crop_h=0,double offset_x=0,double offset_y=0) {
        if (!pixels || !rasterize(scene,view,background,w,h)) return false;
        SDL_GPUTexture* scaled = nullptr;
        if (scaler) {
            if (out_w<=0 || out_h<=0 || std::uint64_t(out_w)*out_h>(1ull<<26)) return false;
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
            info.width = out_w;
            info.height = out_h;
            info.num_levels = info.layer_count_or_depth = 1;
            scaled = SDL_CreateGPUTexture(device,&info);
            if (!scaled) return false;
        }
        bool ok = false;
        if (auto* cmd = SDL_AcquireGPUCommandBuffer(device)) {
            resolve_color(cmd);
            if (scaled) {
                ComputeFinish::Params params{};
                params.reserved[0] = 1;
                params.motion[0][0] = float(crop_w/w);
                params.motion[0][1] = float(crop_h/h);
                params.motion[0][2] = float(offset_x/w);
                params.motion[0][3] = float(offset_y/h);
                scaler->dispatch(cmd,output,scaled,out_w,out_h,params);
            }
            ok = SDL_SubmitGPUCommandBuffer(cmd) && (scaled ? download(pixels,scaled,out_w,out_h)
                                                           : download(pixels,output,width,height));
        }
        if (scaled) SDL_ReleaseGPUTexture(device,scaled);
        return ok;
    }

    bool read(void* pixels, SDL_Texture* cached = nullptr) const {
        auto* source = cached ? ComputeFinish::texture(cached) : output;
        if (!source || !pixels || (cached && (cached->w!=int(width) || cached->h!=int(height)))) return false;
        return download(pixels,source,width,height);
    }

private:
    bool download(void* pixels,SDL_GPUTexture* source,Word width,Word height) const {
        SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,width*height*4};
        auto* buffer = SDL_CreateGPUTransferBuffer(device,&info);
        if (!buffer) return false;
        auto* cmd = SDL_AcquireGPUCommandBuffer(device);
        bool ok = false;
        if (cmd) {
            auto* copy = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureRegion region{};
            region.texture = source;
            region.w = width;
            region.h = height;
            region.d = 1;
            SDL_GPUTextureTransferInfo dst{buffer};
            SDL_DownloadFromGPUTexture(copy,&region,&dst);
            SDL_EndGPUCopyPass(copy);
            auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
            if (fence && SDL_WaitForGPUFences(device,true,&fence,1)) {
                if (auto* ptr = SDL_MapGPUTransferBuffer(device,buffer,false)) {
                    std::memcpy(pixels,ptr,info.size);
                    SDL_UnmapGPUTransferBuffer(device,buffer);
                    ok = true;
                }
            }
            if (fence) SDL_ReleaseGPUFence(device,fence);
        }
        SDL_ReleaseGPUTransferBuffer(device,buffer);
        return ok;
    }
};

} // namespace mlt
