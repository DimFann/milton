#pragma once
#include "compute_pipelines.h"
#include <algorithm>

#include "canvas/raster.h"
#include "canvas/clip_polygon.h"
#include "compute_finish.h"
#include "tile_recovery.h"
#include "tile_diagnostics.h"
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
    SDL_GPUComputePipeline* stroke_pipeline=nullptr;
    ComputePipelines* programs=nullptr;
    const Uint8* stroke_code=nullptr;
    size_t stroke_bytes=0;
    bool borrowed=false;
    SDL_GPUTexture* output = nullptr;
    SDL_GPUTexture* precise = nullptr;
    ComputeFinish* resolve = nullptr;
    SDL_GPUBuffer* scratch = nullptr;
    Word scratch_bytes = 0;
    SDL_GPUBuffer* pigments = nullptr;
    Word pigment_bytes = 0;
    SDL_GPUBuffer* paint=nullptr;
    Word paint_bytes=0;
    SDL_GPUBuffer* spill=nullptr;
    Word spill_bytes=0;
    bool layered_paint=false;
    Frame checkpoint;
    size_t skip_strokes=0;
    bool save_paint=false;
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
        std::uint64_t occupied = 0;
        float floor_alpha=0,peak_alpha=0;
    };

    struct Region { int x,y,w,h; };
    struct Filter {
        Region rect;
        bool spectral=false;
        int stride=1;
    };

    // Half-open screen rectangles. Work backwards through the paint order:
    // a filter needs its input under its mask plus its own kernel. Sibling
    // layers inherit their parent's reads, never another sibling's margin.
    struct Rect {
        int l,t,r,b;
        bool empty() const { return l>=r || t>=b; }
        Rect intersect(Rect a) const {
            return {l>a.l?l:a.l,t>a.t?t:a.t,r<a.r?r:a.r,b<a.b?b:a.b};
        }
        Rect grow(std::int64_t n) const { return {l-int(n),t-int(n),r+int(n),b+int(n)}; }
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
                if (!view.to_pixel(corner,p) || std::abs(double(p.x))>1e8 || std::abs(double(p.y))>1e8) {
                    // A box outside the precise editor range need not
                    // contribute to every tile. Bound its projected corners
                    // with an outward error allowance before narrowing.
                    if (view.units_per_pixel<=0 || !std::isfinite(view.rotation)) return fallback;
                    double u=distance_axis(corner.x,view.center.x)/view.units_per_pixel;
                    double v=distance_axis(corner.y,view.center.y)/view.units_per_pixel;
                    double c=std::cos(view.rotation),s=std::sin(view.rotation);
                    double x=view.anchor.x+(view.mirrored ? -1 : 1)*(u*c+v*s);
                    double y=view.anchor.y+v*c-u*s;
                    double pad=4+1e-12*(std::abs(u)+std::abs(v)+std::abs(x)+std::abs(y));
                    auto bounded=[](double n){return int(std::clamp(n,-1e8,1e8));};
                    result.extend({bounded(x-pad),bounded(y-pad),bounded(x+pad),bounded(y+pad)});
                    continue;
                }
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
    struct FieldPage { SDL_GPUBuffer* buffer; };
    std::vector<FieldPage> extra_fields;
    size_t runs_per_page=1;
    void release_extra_fields() {
        for (auto page:extra_fields) SDL_ReleaseGPUBuffer(device,page.buffer);
        extra_fields.clear();
    }
    Word field_bytes=0;
    struct FieldGrid { int width,height,x,y; };
    FieldGrid field_grid{};
    int spacing=1;
    bool building=false;
    size_t field_start=0, field_layer=0, field_end=0;

    static constexpr int brush_halo=320;
    static int workspace_edge(int edge,int planes) {
        while (std::int64_t(edge)*edge*planes*16>121*1024*1024) edge-=32;
        return edge;
    }
    static int local_margin(int levels) {
        return (workspace_edge(1408,levels+2)-128)/2;
    }

    // Stroke bounds include twice the maximum radius. A wide round filter
    // can miss a tile entirely even when that conservative box covers it.
    // Match the segment encoder before expanding the tile's source halo.
    static Rect filter_footprint(const Stroke& stroke,const Viewport& view,Rect clip) {
        segments::Path path;
        if (clip.empty() || stroke.brush.bristles || !path.project(stroke,view)) return clip;
        Rect result{};
        auto a=segments::endpoint(path.points.front(),path.tips[0]);
        for (size_t i=1;i<path.points.size();++i) {
            auto b=segments::endpoint(path.points[i],path.tips[0]);
            float r=(std::max)(a.r,b.r)+1;
            Rect box{int(std::floor((std::min)(a.x,b.x)-r)),int(std::floor((std::min)(a.y,b.y)-r)),
                     int(std::ceil((std::max)(a.x,b.x)+r)),int(std::ceil((std::max)(a.y,b.y)+r))};
            auto hit=box.intersect(clip);
            if (!hit.empty()) {
                if (result.empty()) result=hit;
                else result.extend(hit);
            }
            a=b;
        }
        return result;
    }

    int plan(const Scene& scene,const Viewport& view,const std::vector<Rect>& bounds,
                    Rect core,int limit,std::vector<Rect>& clips,const std::atomic_bool* cancel) {
        Rect reads[66]{}, total=core, outer=core.grow(limit);
        if (!building) reads[0]=core;
        clips.assign(bounds.size(),{});
        for (size_t i=building ? field_layer+1 : scene.layers.size();i>(building ? field_start : 0);--i) {
            auto& layer=scene.layers[i-1];
            // An invisible group discards its children and contributes
            // no filter reads. Its siblings still use the parent demand.
            if (!layer.visible || !layer.opacity) {
                reads[layer.depth+1]={};
                continue;
            }
            Rect input=reads[layer.depth+(layer.keep ? 1 : 0)];
            if (!input.empty()) {
                if (layer.blur) input=input.grow(composite::kernel(layer.blur,view)).intersect(outer);
                for (auto radius : layer.extra_blurs)
                    input=input.grow(composite::kernel(radius,view)).intersect(outer);
            }
            // Budget residual brush history separately from layer effects.
            // Runs already read their source taps on the shared grid. Adding
            // every other radius forces small cores to replay the same paint.
            Rect layer_limit=building ? outer : input.grow(brush_halo).intersect(outer);
            auto describe=[&](size_t j,Rect& paint,std::int64_t& margin) {
                const auto& s=*scene.strokes[j];
                if (s.layer!=layer.id) return false;
                if (!building && !runs.empty() && run_ids[j]>=0) {
                    auto& run=runs[run_ids[j]];
                    if (j!=run.first) return false;
                    paint=run.bounds.grow(2*spacing);
                    return true;
                }
                paint=bounds[j];
                auto mode=s.brush.mode;
                if (mode==PaintMode::blur || mode==PaintMode::spectral_blur || mode==PaintMode::smooth_opacity)
                    margin=composite::kernel(s.brush.radius,view,true);
                // Field construction starts with no demand. A captured
                // stroke introduces a read only where its tip can land.
                // Follow those reads into earlier siblings and children.
                if (building && run_ids[j]>=0) {
                    paint=filter_footprint(s,view,paint);
                    if (paint.empty()) return false;
                    if (input.empty()) input=paint;
                    else input.extend(paint);
                } else if (input.empty()) return false;
                else if (margin) paint=filter_footprint(s,view,paint.intersect(input));
                if (margin>brush_halo && !paint.empty())
                    layer_limit.extend(paint.grow(margin).intersect(outer));
                return true;
            };
            size_t end=building && i==field_layer+1 ? field_end : layer.end(scene.strokes.size());
            if (!tiles::dependencies(layer.first>skip_strokes ? layer.first : skip_strokes,
                    end,input,layer_limit,describe,
                    [&](size_t j,Rect clip){ clips[j]=clip; },
                    [&]{ return cancel && cancel->load(); })) return -1;
            reads[layer.depth+1]=input;
            if (!input.empty()) total.extend(input);
        }
        return int(std::fmax(1.,std::fmax(std::fmax(core.l-total.l,core.t-total.t),
                                         std::fmax(total.r-core.r,total.b-core.b))));
    }


    bool allocate(Word w, Word h, Word bytes)
    {
        if (!output || (resolve && !precise) || w!=width || h!=height) {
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
    // Inspect after prepare/export or after joining the worker.
    TileReport last_failure{};
    std::atomic<unsigned> gpu_retries{0};
    bool reused_paint() const { return skip_strokes!=0; }
    std::atomic<unsigned> mask_batches{0},mask_chains{0},strand_jobs{0};
    unsigned blur_runs=0;
    bool reused_blur=false;
    std::atomic<unsigned> recovered_tiles{0}, split_tiles{0}, command_pages{0};
    std::atomic<unsigned> stroke_pages{0};
#if !defined(TESTING)
private:
    static constexpr Word command_words=16*1024*1024;
public:
#else
    Word command_words=16*1024*1024;
#endif
#if defined(TESTING)
    double update_fraction=0;
    unsigned field_page_limit=0;
    std::atomic_bool* cancel_signal=nullptr;
    bool force_first_recovery=false,force_expanded=false,force_overview=false;
    unsigned strand_limit=3072;
    unsigned fail_allocations=0;
    bool cancel_after_draw=false;
    std::atomic<std::uint64_t> native_pixels{0};
#endif
    ComputeCanvas() = default;
    ComputeCanvas(const ComputeCanvas&) = delete;
    ComputeCanvas& operator=(const ComputeCanvas&) = delete;
    ~ComputeCanvas() {
        release_extra_fields();
        if (coverage) SDL_ReleaseGPUBuffer(device,coverage);
        if (spill) SDL_ReleaseGPUBuffer(device,spill);
        if (paint) SDL_ReleaseGPUBuffer(device,paint);
        if (pigments) SDL_ReleaseGPUBuffer(device,pigments);
        if (fields) SDL_ReleaseGPUBuffer(device,fields);
        if (scratch) SDL_ReleaseGPUBuffer(device,scratch);
        if (precise) SDL_ReleaseGPUTexture(device,precise);
        if (output) SDL_ReleaseGPUTexture(device,output);
        if (storage) SDL_ReleaseGPUBuffer(device,storage);
        if (staging) SDL_ReleaseGPUTransferBuffer(device,staging);
        if (pipeline && !borrowed) SDL_ReleaseGPUComputePipeline(device,pipeline);
        if (stroke_pipeline && !borrowed) SDL_ReleaseGPUComputePipeline(device,stroke_pipeline);
    }

    // The optional resolve pass consumes a matching rgba16f canvas shader.
    bool init(SDL_Renderer* renderer, const Uint8* code, size_t bytes, ComputeFinish* finish = nullptr) {
        auto* gpu = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
            SDL_PROP_RENDERER_GPU_DEVICE_POINTER,nullptr));
        return init_device(gpu,code,bytes,finish);
    }

    bool init_device(SDL_GPUDevice* gpu,const Uint8* code,size_t bytes,ComputeFinish* finish = nullptr,
                     ComputePipelines* cache=nullptr) {
        if (attempted) return pipeline!=nullptr;
        attempted = true;
        resolve = finish;
        device = gpu;
        if (!device || !(SDL_GetGPUShaderFormats(device)&SDL_GPU_SHADERFORMAT_SPIRV)) return false;
        borrowed=cache && cache->device==device;
        programs=borrowed ? cache : nullptr;
        pipeline=create_pipeline(code,bytes,resolve ? ComputePipelines::canvas16 : ComputePipelines::canvas8);
        return pipeline!=nullptr;
    }

    // Provide immutable SPIR-V with device lifetime. Compile lazily so
    // ordinary scenes pay no additional pipeline creation cost.
    void set_stroke_shader(const Uint8* code,size_t bytes) {
        stroke_code=code;
        stroke_bytes=bytes;
    }

private:
    SDL_GPUComputePipeline* create_pipeline(const Uint8* code,size_t bytes,ComputePipelines::Program slot) {
        SDL_GPUComputePipelineCreateInfo info{};
        info.code = code;
        info.code_size = bytes;
        info.entrypoint = "main";
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.num_uniform_buffers = 1;
        info.num_readwrite_storage_buffers = 6;
        info.num_readonly_storage_buffers = info.num_readwrite_storage_textures = 1;
        info.threadcount_x = info.threadcount_y = 8;
        info.threadcount_z = 1;
        return programs ? programs->acquire(slot,info) : SDL_CreateGPUComputePipeline(device,&info);
    }

    struct Tile {
        int w,h,left,top,pad,levels,phase = 0,cell = 32;
        Region range{};
        int partial=0, building=0,stride=1,strand_jobs=0;
        FieldGrid grid{};
        int spacing=1,checkpoint=0,pitch=0,expanded=0;
    };
    SDL_GPUFence* outstanding = nullptr;
    bool drain() {
        if (!outstanding) return true;
        bool ready=SDL_WaitForGPUFences(device,true,&outstanding,1);
        SDL_ReleaseGPUFence(device,outstanding);
        outstanding=nullptr;
        return ready;
    }
    std::mutex submission,diagnostics;

    void report(TileReport& info,Uint64 start,const char* action) {
        info.elapsed_ns=SDL_GetTicksNS()-start;
        std::lock_guard<std::mutex> lock(diagnostics);
        last_failure=info;
        if (info.reason==TileFailure::cancelled) return;
        SDL_Log("Canvas tile action=%s reason=%s x=%d y=%d width=%d height=%d margin=%d "
                "revision=%llu scale=%lld bytes=%zu peak_dabs=%zu mask_points=%zu filters=%zu ms=%.3f",
                action,info.label(),info.x,info.y,info.width,info.height,info.margin,
                (unsigned long long)info.revision,(long long)info.camera.units_per_pixel,
                info.command_bytes,info.peak_dabs,info.mask_points,info.filters,info.elapsed_ns/1e6);
    }
    Frame previous;
    // Interrupted output is valid only outside this rectangle. Never publish
    // it directly, even if the next request reverts to the original scene.
    Frame interrupted;
    Rect damage{};
    Word previous_bg = 0;
    Viewport grid{};
    bool grid_valid = false;
    int grid_width=0,grid_height=0;

    #include "compute_masks.inl"
    #include "compute_encode.inl"
    #include "compute_submit.inl"
    #include "compute_stroke_pages.inl"

    #include "compute_blur.inl"

    // Checkpoint one expensive editable layer in full precision. Restore
    // only for a matching camera and immutable stroke prefix. A later
    // filter may sample outside the viewport and requires normal replay.
    bool prepare_paint(const Snapshot& snapshot,const Viewport& view,int w,int h,
                       bool incremental,bool capture,int& border) {
        skip_strokes=0;
        save_paint=false;
        auto& scene=*snapshot.scene;
        if (!spill) {
            SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,16};
            spill=SDL_CreateGPUBuffer(device,&info);
            if (!spill) return false;
        }
        layered_paint=scene.layers.size()>1;
        bool eligible=!scene.layers.empty() && (!layered_paint || packed_root(scene));
        if (eligible) {
            auto& root=scene.layers.back();
            eligible=!root.depth && !root.keep && !root.under && root.visible && root.opacity>0
                && !root.blur && root.extra_blurs.empty();
        }
        if (eligible && checkpoint.source.scene && checkpoint.same_view(view,w,h)
            && same_layers(*checkpoint.source.scene,scene)) {
            auto& saved=checkpoint.source.scene->strokes;
            if (saved.size()<=scene.strokes.size()
                && std::equal(saved.begin(),saved.end(),scene.strokes.begin())) {
                int reach=1;
                for (size_t i=saved.size();i<scene.strokes.size();++i) {
                    const auto& stroke=*scene.strokes[i];
                    if (stroke.layer!=scene.layers.back().id) return true;
                    auto mode=stroke.brush.mode;
                    if (mode!=PaintMode::blur && mode!=PaintMode::spectral_blur
                        && mode!=PaintMode::smooth_opacity) continue;
                    int radius=composite::kernel(stroke.brush.radius,view,true);
                    Rect reads=Rect::project(stroke.bounds,view,{0,0,w,h}).grow(radius);
                    // Keep the snapshot for later edits even if this filter
                    // needs offscreen input. Replay its dirty area normally.
                    if (reads.l<0 || reads.t<0 || reads.r>w || reads.b>h) return true;
                    reach=(std::min)(border,reach+radius);
                }
                skip_strokes=saved.size();
                border=reach;
                return true;
            }
        }
        checkpoint={};
        if (eligible && capture && !incremental && !scene.strokes.empty()
            && (border>1 || scene.strokes.size()>=256) && std::uint64_t(w)*h<=4194304) {
            Word bytes=Word(w*h)*(layered_paint ? 32 : 16);
            if (paint_bytes<bytes) {
                SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,bytes};
                if (auto* next=SDL_CreateGPUBuffer(device,&info)) {
                    if (paint) SDL_ReleaseGPUBuffer(device,paint);
                    paint=next;
                    paint_bytes=bytes;
                }
            }
            save_paint=paint_bytes>=bytes;
        }
        if (!paint) {
            SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,16};
            paint=SDL_CreateGPUBuffer(device,&info);
        }
        return paint!=nullptr;
    }

    bool rasterize(const Snapshot& scene,const Viewport& view,Word background,int w,int h,
                   const std::atomic_bool* cancel = nullptr, Rect covered = {},bool capture=false) {
        if (!pipeline || !scene.scene || view.units_per_pixel<=0 || w<=0 || h<=0
            || Word(w)*std::uint64_t(h)>(1ull<<26)) return false;
        last_failure={};
        gpu_retries=0;
        recovered_tiles=0;
        split_tiles=0;
#if defined(TESTING)
        native_pixels=0;
#endif
        command_pages=0; stroke_pages=0; mask_batches=0; mask_chains=0; strand_jobs=0;
        if (cancel && cancel->load()) {
            last_failure={TileFailure::cancelled,view,{},scene.revision,0,0,w,h};
            return false;
        }
        int levels = 2;
        for (auto& layer : scene.scene->layers) {
            if (layer.depth>64) return false;
            if (int(layer.depth)+2>levels) levels = int(layer.depth)+2;
        }
        Rect repair{};
        if (interrupted.source.scene) {
            previous=std::move(interrupted);
            repair=damage;
        }
        Bounds dirty{};
        bool reuse = previous.source.scene && previous_bg==background && previous.same_view(view,w,h)
            && raster::changes(*previous.source.scene,*scene.scene,dirty);
        int border = raster::padding(*scene.scene,view,928);
        int margin = reuse ? edit_margin(*previous.source.scene,*scene.scene,view,border) : border;
        Frame base=std::move(previous);
        previous={};
        auto reserve=[&](auto allocate_resource) {
            auto started=SDL_GetTicksNS();
            if (allocate_resource()) return true;
            TileReport issue{TileFailure::allocation,view,{},scene.revision,0,0,w,h,border};
            if (cancel && cancel->load()) {
                issue.reason=TileFailure::cancelled;
                report(issue,started,"stop");
                return false;
            }
            report(issue,started,"retry");
            ++gpu_retries;
            if (drain() && allocate_resource()) return true;
            report(issue,started,"frame");
            return false;
        };
        // Only adaptive tiles depend on the surface dimensions. Fixed
        // tiles keep their canvas origin across resizes. Fresh navigation
        // strips have no allocation and inherit the original grid.
        if (width && border>=brush_halo && (grid_width!=w || grid_height!=h)) grid_valid=false;
        if (!reserve([&]{ return allocate(w,h,4); })) return false;
        // Keep the output allocation across edits. Include all possible
        // downstream filter reads, then restrict the dispatched core. The
        // reverse pass adds the input halo separately for each such core.
        Rect update{0,0,w,h};
        if (reuse) {
            if (dirty.low.x>dirty.high.x) update = {};
            else update = update.intersect(Rect::project(dirty,view,update).grow(margin));
        }
        if (reuse && !repair.empty()) {
            if (update.empty()) update=repair;
            else update.extend(repair);
        }
        if (!reserve([&]{ return prepare_paint(scene,view,w,h,reuse,capture,border); })) return false;
        if (skip_strokes) levels=2;
        std::vector<Rect> bounds(scene.scene->strokes.size());
        for (size_t i=skip_strokes;i<bounds.size();++i)
            bounds[i]=Rect::project(scene.scene->strokes[i]->bounds,view,{-border,-border,w+border,h+border});
        runs.clear();
        reused_blur=false;
        if (!skip_strokes && !update.empty()) {
            bool eligible=border>=256 || border>local_margin(levels);
            reused_blur=eligible && reuse_blur(*scene.scene,view,w,h);
            if (!reused_blur) {
                bool had_fields=bool(cached.scene);
                cached={};
                release_extra_fields();
                if (eligible && !prepare_blur(scene,view,bounds,w,h,levels,cancel)) runs.clear();
                // An earlier edit can propagate through the entire field.
                if (reuse && (had_fields || !runs.empty())) {
                    update={0,0,w,h};
                    reuse=false;
                }
            }
        }
        blur_runs=unsigned(runs.size());
#if defined(TESTING)
        update_fraction=update.empty()?0.:double(update.r-update.l)*(update.b-update.t)/(double(w)*h);
#endif
        if (!fields && !reserve([&]{ return reserve_fields(16); })) return false;
        // Use larger tiles when the actual stack and filter planes fit.
        // This avoids replaying the same wide blur margins many times.
        // Expanded tiles spill layers 2 and 3 into a separate buffer.
        bool expanded=border>320 && levels<=6 && ((levels>2 && levels<=4) || (runs.empty() && !cached.scene));
        if (expanded) for (size_t i=skip_strokes;i<bounds.size();++i) {
            if (!runs.empty() && run_ids[i]>=0) continue;
            if (scene.scene->strokes[i]->brush.mode==PaintMode::spectral_blur) { expanded=false; break; }
        }
        int edge=expanded ? 1984 : border>256 ? 1408 : 1024;
        // A spectral pass has five vec4 planes per pixel. Split the core
        // before scheduling a region too large even for a single pass.
        if (border>512 && !expanded) for (size_t i=skip_strokes;i<bounds.size();++i) {
            if ((!runs.empty() && run_ids[i]>=0) || bounds[i].intersect(update.grow(brush_halo)).empty()) continue;
            auto& brush=scene.scene->strokes[i]->brush;
            if (brush.mode==PaintMode::spectral_blur && composite::kernel(brush.radius,view,true)>=256) {
                edge=1248;
                break;
            }
        }
        edge=workspace_edge(edge,expanded ? 2 : levels+2);
        // Deep groups use additional scratch planes. Keep the full halo
        // whenever it fits, including tiles with no filter commands.
        int max_pad=(edge-128)/2;
        if (border>max_pad) border=max_pad;
        int side = border>1 ? edge-2*border : (levels>9 ? edge-2 : 1024);
        // Avoid forcing tiny cores on the entire scene when only a few
        // tiles actually need the maximum halo. Split those before upload.
        if (side<512 && edge>=512) side=512;
        if ((edge==1408 || !runs.empty()) && side<768 && border>320) side=768;
        // In a dense overview most tips can fall into one 1024px tile.
        // Smaller cores let the bin builders feed the GPU concurrently
        // and keep each tile's strand work list within its scratch budget.
        constexpr size_t overview_samples=45000;
        if (border<=1 && side==1024 && scene.scene->strokes.size()>=256) {
            size_t samples=0;
            for (size_t i=skip_strokes;i<bounds.size();++i) {
                const auto& stroke=*scene.scene->strokes[i];
                if (stroke.brush.bristles && stroke.brush.radius/view.units_per_pixel<=12
                    && !bounds[i].intersect(update).empty()) samples+=stroke.samples.size();
                if (samples>overview_samples) {
                    side=512;
                    break;
                }
            }
        }
        auto visit = [&](auto&& self,int x,int y,int tw,int th,int pressure=0) -> bool {
            if (cancel && cancel->load()) return false;
            std::vector<Rect> clips;
            int pad=plan(*scene.scene,view,bounds,{x,y,x+tw,y+th},border,clips,cancel);
            if (pad<0) return false;
            // Storage planes are linear. A long narrow strip can fit even
            // if one dimension exceeds the nominal square tile size.
            // Up to four levels fit without touching shared fields.
            // Only an actual local spectral pass competes for that buffer.
            int capacity=edge;
            if (levels<=4 && !runs.empty() && pad>brush_halo && edge<1984) {
                capacity=1984;
                for (size_t i=0;i<clips.size();++i) {
                    if (clips[i].empty() || run_ids[i]>=0) continue;
                    if (scene.scene->strokes[i]->brush.mode==PaintMode::spectral_blur) {
                        capacity=edge;
                        break;
                    }
                }
            }
            if (border>1 && (tw+2*pad)*(th+2*pad)>capacity*capacity) {
                if (tw>=th) return self(self,x,y,tw/2,th) && self(self,x+tw/2,y,tw-tw/2,th);
                return self(self,x,y,tw,th/2) && self(self,x,y+th/2,tw,th-th/2);
            }
            Tile tile{tw+2*pad,th+2*pad,x,y,pad,levels};
            tile.expanded=(expanded || capacity>edge) && tile.w*tile.h*(levels+2)*16>121*1024*1024;
#if defined(TESTING)
            native_pixels+=std::uint64_t(tile.w)*tile.h;
            if (force_expanded && levels>=3 && levels<=6 && runs.empty()) tile.expanded=true;
#endif
            // At overview scales many whole strokes occupy only a handful
            // of pixels. Keep their dab lists local to a single workgroup.
            size_t tiny_samples=0, broad_samples=0;
            size_t smallStrands=0;
            for (size_t i=0;i<clips.size();++i) {
                if (clips[i].empty()) continue;
                const auto& stroke=*scene.scene->strokes[i];
                if (bounds[i].r-bounds[i].l<=32 && bounds[i].b-bounds[i].t<=32)
                    tiny_samples+=stroke.samples.size();
                if (stroke.brush.bristles && stroke.brush.radius/view.units_per_pixel<=12)
                    smallStrands+=stroke.samples.size();
                if (stroke.brush.tip==Tip::rectangle && stroke.brush.radius/view.units_per_pixel>=768)
                    broad_samples+=stroke.samples.size();
            }
            // Deep zoom can put thousands of spans across most of the
            // tile. Doubling bin width quarters the repeated references.
            // Dense per-pixel loops still retry with finer bins in dispatch.
            // Compact masters can concentrate in a small part of a
            // large tile. Start parallel tip jobs at the same threshold
            // as a 512px tile, independently of the outer tile size.
            if (smallStrands>overview_samples/4 || tiny_samples>50000) tile.cell=8;
            else if (broad_samples>=1024) tile.cell=64;
            else if (expanded) tile.cell=levels>4 ? 32 : 16;
#if defined(TESTING)
            if (force_overview) tile.cell=8;
#endif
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
            if (reuse && repair.empty() && !region.overlaps(dirty)) return true;
            TileReport info{TileFailure::geometry,view,region,scene.revision,x,y,tw,th,pad};
            auto start=SDL_GetTicksNS();
#if defined(TESTING)
            if (force_first_recovery && !x && !y) info.reason=TileFailure::submission;
            else
#endif
            {
                if (dispatch(tile,scene,local,background,clips,info,cancel)) return true;
                if (cancel && cancel->load()) {
                    info.reason=TileFailure::cancelled;
                    report(info,start,"stop");
                    return false;
                }
                // Mapping pressure and transient allocation failures can
                // clear when earlier submissions release their resources.
                if (!pressure && (info.reason==TileFailure::allocation || info.reason==TileFailure::transfer)) {
                    report(info,start,"retry");
                    ++gpu_retries;
                    bool ready;
                    {
                        std::lock_guard<std::mutex> lock(submission);
                        ready=drain();
                    }
                    if (ready && dispatch(tile,scene,local,background,clips,info,cancel)) return true;
                }
            }
            if (cancel && cancel->load()) {
                info.reason=TileFailure::cancelled;
                report(info,start,"stop");
                return false;
            }
            // Repeated allocation failure can affect every child, even
            // when halving a tile no longer reduces the allocation size.
            if (info.reason==TileFailure::allocation) ++pressure;
            if (!info.can_split() || pressure>2 || (tw<=32 && th<=32)) {
                report(info,start,"cpu");
                ++recovered_tiles;
                return recover_tile(device,resolve ? precise : output,resolve!=nullptr,
                                    scene,view,background,x,y,tw,th,cancel);
            }
            report(info,start,"split");
            ++split_tiles;
            if (tw>=th) return self(self,x,y,tw/2,th,pressure) && self(self,x+tw/2,y,tw-tw/2,th,pressure);
            return self(self,x,y,tw,th/2,pressure) && self(self,x,y+th/2,tw,th-th/2,pressure);
        };
        // Keep tile boundaries fixed on the painted surface across pans,
        // including the separate strips rendered around an idle viewport.
        int dx=0,dy=0;
        if (!grid_valid || !offset(view,grid,dx,dy)) {
            grid=view;
            grid_valid=true;
            grid_width=w;
            grid_height=h;
        }
        int step_x=side,step_y=side;
        if (border>=brush_halo && side>=512) {
            // Balance the shorter axis first. Use spare plane capacity to
            // remove an entire row or column of repeated halo work. Keep
            // the same grid when rendering neighboring navigation strips.
            auto fit=[&](int length,int cross,int& step,int& across) {
                int rows=(cross+side-1)/side;
                int span=(cross+rows-1)/rows;
                int capacity=(std::min)(1024,edge*edge/(span+2*brush_halo)-2*brush_halo);
                if (capacity<=side) return;
                int columns=(length+capacity-1)/capacity;
                if (columns>=(length+side-1)/side) return;
                step=(length+columns-1)/columns;
                across=span;
            };
            if (grid_width>=grid_height) fit(grid_width,grid_height,step_x,step_y);
            else fit(grid_height,grid_width,step_y,step_x);
        }
        int left=(dx%step_x-step_x)%step_x, top=(dy%step_y-step_y)%step_y;
        const int cols=(w-left+step_x-1)/step_x, count=cols*((h-top+step_y-1)/step_y);
        std::atomic<int> next{0};
        std::atomic_bool failed{false};
        auto process = [&]() {
            while (!failed.load()) {
                int index=next.fetch_add(1);
                if (index>=count) break;
                int x=left+(index%cols)*step_x, y=top+(index/cols)*step_y;
                Rect part = update.intersect({x,y,x+step_x,y+step_y});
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
        if (count>=4 && scene.scene->strokes.size()-skip_strokes>=256 && SDL_GetSystemRAM()>=8192) {
            auto run = [](void* arg) -> int { (*static_cast<decltype(process)*>(arg))(); return 0; };
            for (int i=0;i<2 && i+3<=SDL_GetNumLogicalCPUCores();++i)
                helpers[i]=SDL_CreateThread(run,"Canvas bins",&process);
        }
        process();
        for (auto* helper : helpers) if (helper) SDL_WaitThread(helper,nullptr);
        bool drained=drain();
        bool cancelled=cancel && cancel->load();
#if defined(TESTING)
        cancelled|=cancel_after_draw;
#endif
        if (cancelled) {
            if (reuse && drained && covered.empty()) {
                interrupted=std::move(base);
                damage=update;
            }
            if (last_failure.reason!=TileFailure::cancelled)
                last_failure={TileFailure::cancelled,view,{},scene.revision,0,0,w,h};
            return false;
        }
        if (!drained || failed.load()) return false;
        previous = {w,h,{},scene,view};
        if (save_paint && !recovered_tiles) checkpoint=previous;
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
                 const std::atomic_bool* cancel,bool live=false) {
        return rasterize(scene,view,background,w,h,cancel,{},!live);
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
        grid_width=owner.grid_width;
        grid_height=owner.grid_height;
        grid_valid=owner.grid_valid;
        auto exchange = [&]() {
            std::swap(pipeline,owner.pipeline);
            std::swap(stroke_pipeline,owner.stroke_pipeline);
            std::swap(stroke_code,owner.stroke_code);
            std::swap(stroke_bytes,owner.stroke_bytes);
            std::swap(programs,owner.programs);
            std::swap(coverage,owner.coverage);
            std::swap(coverage_bytes,owner.coverage_bytes);
            std::swap(pigments,owner.pigments);
            std::swap(pigment_bytes,owner.pigment_bytes);
            std::swap(spill,owner.spill);
            std::swap(spill_bytes,owner.spill_bytes);
            if (!owner.checkpoint.source.scene) {
                std::swap(paint,owner.paint);
                std::swap(paint_bytes,owner.paint_bytes);
            }
            std::swap(scratch,owner.scratch);
            std::swap(scratch_bytes,owner.scratch_bytes);
            std::swap(cached,owner.cached);
            std::swap(fields,owner.fields);
            std::swap(extra_fields,owner.extra_fields);
            std::swap(runs_per_page,owner.runs_per_page);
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
        interrupted={};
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
                       double crop_w=0,double crop_h=0,double offset_x=0,double offset_y=0,bool antialias=false,
                       const ExportClip* clip=nullptr) {
        if (!pixels || !rasterize(scene,view,background,w,h)) return false;
        SDL_GPUTexture* scaled = nullptr;
        SDL_GPUTexture* filtered = nullptr;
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
            // Search along the native pixel grid. Running the edge search
            // at fractional output positions makes its decisions depend on
            // crop phase and can introduce bands across smooth gradients.
            if (antialias && (out_w!=w || out_h!=h || crop_w!=w || crop_h!=h || offset_x || offset_y)) {
                info.width=w;
                info.height=h;
                info.usage|=SDL_GPU_TEXTUREUSAGE_SAMPLER;
                filtered=SDL_CreateGPUTexture(device,&info);
                if (!filtered) { SDL_ReleaseGPUTexture(device,scaled); return false; }
            }
        }
        bool ok = false;
        if (auto* cmd = SDL_AcquireGPUCommandBuffer(device)) {
            resolve_color(cmd);
            if (scaled) {
                ComputeFinish::Params params{};
                if (filtered) {
                    params.reserved[1]=1;
                    scaler->dispatch(cmd,output,filtered,w,h,params);
                }
                params.reserved[0] = 1;
                params.reserved[1] = filtered ? 2 : int(antialias);
                params.motion[0][0] = float(crop_w/w);
                params.motion[0][1] = float(crop_h/h);
                params.motion[0][2] = float(offset_x/w);
                params.motion[0][3] = float(offset_y/h);
                scaler->dispatch(cmd,filtered ? filtered : output,scaled,out_w,out_h,params);
                if (clip) scaler->clip(cmd,output,scaled,*clip);
            }
            ok = SDL_SubmitGPUCommandBuffer(cmd) && (scaled ? download(pixels,scaled,out_w,out_h)
                                                           : download(pixels,output,width,height));
        }
        if (filtered) SDL_ReleaseGPUTexture(device,filtered);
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
