// Private ComputeCanvas implementation. Schedule GPU replay, bounding upload size and outstanding submissions.
bool dispatch(Tile tile, const Snapshot& scene, const Viewport& view, Word background,const std::vector<Rect>& clips,
              TileReport& info,const std::atomic_bool* cancel) {
    MaskPage masks,mask_cache;
    Word tasks=0;
    bool overflow=false;
    std::vector<Word> data;
    std::vector<Filter> filters;
    // Subdivide only overcrowded tiles. Stop at an 8x8 workgroup,
    // bounding both the per-pixel loop and total command storage.
    for (;;) {
        bool dense = false;
        bool paged=!runs.empty() && !extra_fields.empty();
        overflow=paged;
        if (!paged && encode(scene,view,tile.w,tile.h,background,data,filters,tile.cell,dense,overflow,clips,tile.left-tile.pad,tile.top-tile.pad,cancel,{},info,masks,tasks)) break;
        if (overflow) {
            info.reason=TileFailure::commands;
            // Follow encode's operation order, including captures after
            // each run. A page binds one field buffer. Layers can resume
            // across bindings without reapplying their compositing.
            std::vector<Page> pages(1);
            size_t count=0;
            bool bound=false;
            auto bind=[&](int id) {
                size_t bank=size_t(id)/runs_per_page;
                if (bound && pages.back().bank!=bank) {
                    pages.back().end=count;
                    pages.push_back({count});
                }
                pages.back().bank=bank;
                bound=true;
            };
            auto& layers=scene.scene->layers;
            for (size_t k=building ? field_start : 0;k<layers.size();++k) {
                auto& l=layers[k];
                size_t end=building && k==field_layer ? field_end : l.end(clips.size());
                if (l.visible && l.opacity) for (size_t j=l.first;j<end;++j) {
                    if (scene.scene->strokes[j]->layer!=l.id) continue;
                    int id=runs.empty() ? -1 : run_ids[j];
                    if (!clips[j].empty()) {
                        if (!building && id>=0) bind(id);
                        ++count;
                    }
                    if (building && id>=0 && runs[id].end==j+1) {
                        bind(id);
                        ++count;
                    }
                }
                if (building && k==field_layer) break;
                ++count;
            }
            pages.back().end=count;
            // Encode the first page on each worker concurrently. Once the
            // first upload starts, keep scratch exclusive through the last
            // continuation, including any streamed single-stroke pages.
            std::unique_lock<std::mutex> lock(submission,std::defer_lock);
            auto acquire=[&]() {
                if (!lock.owns_lock()) lock.lock();
                return !cancel || !cancel->load();
            };
            auto send=[&](auto&& self,Page page) -> bool {
                if (cancel && cancel->load()) return false;
                data.clear();
                filters.clear();
                overflow=dense=false;
                size_t stroke=SIZE_MAX;
                if (page.end-page.first==1) page.stroke=&stroke;
                if (!encode(scene,view,tile.w,tile.h,background,data,filters,
                            tile.cell,dense,overflow,clips,tile.left-tile.pad,tile.top-tile.pad,cancel,page,info,masks,tasks)) {
                    info.reason=overflow ? TileFailure::commands :
                                dense ? TileFailure::density : TileFailure::geometry;
                    if (dense && tile.cell>8) {
                        tile.cell/=2;
                        return self(self,page);
                    }
                    if (!overflow) return false;
                    if (page.end-page.first<=1) {
                        if (stroke==SIZE_MAX || page.end==count) return false;
                        auto clip=clips[stroke];
                        int x=tile.left-tile.pad,y=tile.top-tile.pad;
                        clip={clip.l-x,clip.t-y,clip.r-x,clip.b-y};
                        if (!acquire()) return false;
                        return stream_stroke(tile,*scene.scene->strokes[stroke],view,clip,page,
                                             data,info,cancel,masks,mask_cache);
                    }
                    size_t mid=page.first+(page.end-page.first)/2;
                    return self(self,{page.first,mid,page.bank}) && self(self,{mid,page.end,page.bank});
                }
                if (!acquire()) return false;
                tile.partial=page.end!=count;
                ++command_pages;
                return upload(tile,data,filters,info,cancel,view,masks,mask_cache,tasks,page.first!=0,page.bank);
            };
            for (auto page:pages) if (page.bank>extra_fields.size() || !send(send,page)) return false;
            return true;
        }
        if (!dense) return false;
        if (tile.cell<=8) { info.reason=TileFailure::density; return false; }
        tile.cell /= 2;
        filters.clear();
    }
    // Workers share only the upload buffers and GPU scratch planes.
    // Serialize submission so the next tile can safely reuse both.
    std::lock_guard<std::mutex> lock(submission);
    return upload(tile,data,filters,info,cancel,view,masks,mask_cache,tasks,false);
}

SDL_GPUCommandBuffer* copy_commands(const std::vector<Word>& data,TileReport& stats) {
    Word bytes=Word(data.size()*sizeof(Word));
    auto* ptr = SDL_MapGPUTransferBuffer(device,staging,true);
    if (!ptr) { stats.reason=TileFailure::transfer; return nullptr; }
    stats.reason=TileFailure::submission;
    std::memcpy(ptr,data.data(),bytes);
    SDL_UnmapGPUTransferBuffer(device,staging);
    auto* cmd = SDL_AcquireGPUCommandBuffer(device);
    if (!cmd) return nullptr;
    auto* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{staging,0};
    SDL_GPUBufferRegion dst{storage,0,bytes};
    SDL_UploadToGPUBuffer(copy,&src,&dst,true);
    SDL_EndGPUCopyPass(copy);
    return cmd;
}

bool upload(Tile tile,const std::vector<Word>& data,const std::vector<Filter>& filters,
            TileReport& stats,const std::atomic_bool* cancel,const Viewport& view,
            const MaskPage& masks,MaskPage& mask_cache,Word tasks,bool resume,size_t bank=0,bool stroke=false) {
    if (cancel && cancel->load()) return false;
    Word bytes = Word(data.size()*sizeof(Word));
    stats.reason=TileFailure::allocation;
#if defined(TESTING)
    if (tile.left==0 && tile.top==0 && !building && fail_allocations) {
        --fail_allocations;
        return false;
    }
#endif
    if (!allocate(width,height,bytes)) return false;
    Word pair=Word(tile.w*tile.h)*32;
    if (tile.expanded) {
        if (pair>121*1024*1024) { stats.reason=TileFailure::workspace; return false; }
        if (tile.levels>4 && !reserve_fields(pair)) return false;
    }
    // Keep the captured backdrop intact while expanded tiles spill.
    if (tile.expanded && tile.levels>2 && spill_bytes<pair) {
        SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,pair};
        auto* next=SDL_CreateGPUBuffer(device,&info);
        if (!next) return false;
        SDL_ReleaseGPUBuffer(device,spill);
        spill=next;
        spill_bytes=pair;
    }
    Word required = (building || resume || tile.partial || !filters.empty() || tile.levels>9)
        ? (tile.expanded ? pair : Word(tile.w*tile.h*(tile.levels+2)*16)) : 16;
    // The layer stack persists across command pages. Pigment planes
    // only live between the three passes for a single filter.
    Word footprint=tile.expanded ? pair : 16;
    for (const auto& f:filters) if (f.spectral) {
        Word size=Word(f.rect.w*f.rect.h)*5*16;
        if (size>footprint) footprint=size;
    }
    if (required>121*1024*1024 || footprint>121*1024*1024) { stats.reason=TileFailure::workspace; return false; }
    if (pigment_bytes<footprint) {
        SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,footprint};
        auto* next=SDL_CreateGPUBuffer(device,&b);
        if (!next) return false;
        if (pigments) SDL_ReleaseGPUBuffer(device,pigments);
        pigments=next;
        pigment_bytes=footprint;
    }
    if (scratch_bytes<required) {
        if (scratch) SDL_ReleaseGPUBuffer(device,scratch);
        SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,required};
        scratch = SDL_CreateGPUBuffer(device,&b);
        scratch_bytes = scratch ? required : 0;
        if (!scratch) return false;
    }
    // Use the space after the tile's mask bits. If growth fails, use
    // whatever fits and let the main pass handle the other jobs inline.
    Word area=Word(tile.w*tile.h)*4;
    auto reserve_coverage=[&](Word need) {
        if (coverage_bytes>=need) return true;
        SDL_GPUBufferCreateInfo b{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,need};
        auto* next=SDL_CreateGPUBuffer(device,&b);
        if (!next) return false;
        if (coverage) SDL_ReleaseGPUBuffer(device,coverage);
        coverage=next;
        coverage_bytes=need;
        mask_cache.clear();
        return true;
    };
#if defined(TESTING)
    if (tasks>strand_limit) tasks=strand_limit;
#endif
    if (tasks && !reserve_coverage(area+tasks*32768))
        tasks=coverage_bytes>area ? (coverage_bytes-area)/32768 : 0;
    if (!reserve_coverage(masks.empty() ? 4 : area)) return false;
    strand_jobs+=tasks;
    tile.strand_jobs=int(tasks);
    if (!raster_masks(tile,view,data,masks,mask_cache,stats,cancel)) return false;
    auto* cmd=copy_commands(data,stats);
    if (!cmd) return false;
    SDL_GPUStorageTextureReadWriteBinding binding{resolve ? precise : output,0,0,false};
    auto* field_buffer=bank ? extra_fields[bank-1].buffer : fields;
    SDL_GPUStorageBufferReadWriteBinding work[]={{scratch,false},{field_buffer,false},{pigments,false},{paint,false},{coverage,false},{spill,false}};
    tile.checkpoint=building ? 0 : save_paint ? 2 : skip_strokes ? 1 : 0;
    if (tile.checkpoint && layered_paint) tile.checkpoint+=2;
    tile.pitch=int(width);
    tile.building=building;
    tile.grid=field_grid;
    tile.spacing=spacing;
    // Each filter suspends the stream, gathers horizontal sums, then
    // applies the vertical pass before continuing the remaining commands.
    // Keep the stream cursor and layer stack in scratch across submissions.
    // Split only between complete filters so presentation can interleave.
    auto pass=[&](int phase) {
        tile.phase=phase;
        SDL_PushGPUComputeUniformData(cmd,0,&tile,sizeof(tile));
        // Coverage pages use only the dimensions of the RGBA8 surface.
        // The normal precision-specific pipeline still handles filters.
        bool accumulate=stroke && (phase==0 || phase==4);
        SDL_GPUStorageTextureReadWriteBinding size_binding{output,0,0,false};
        auto* compute=SDL_BeginGPUComputePass(cmd,accumulate ? &size_binding : &binding,1,work,6);
        SDL_BindGPUComputePipeline(compute,accumulate ? stroke_pipeline : pipeline);
        SDL_BindGPUComputeStorageBuffers(compute,0,&storage,1);
        int w=tile.range.w,h=tile.range.h;
        if (phase==6 || phase==7) w=(w-2)/tile.stride+2;
        if (phase==7) h=(h-2)/tile.stride+2;
        SDL_DispatchGPUCompute(compute,(w+7)/8,(h+7)/8,1);
        SDL_EndGPUComputePass(compute);
    };
    if (tasks) {
        tile.range={0,0,512,int(tasks)*8};
        pass(9);
    }
    constexpr Word batch = 64;
    for (Word i=0;i<=filters.size()*2;++i) {
        if (i>1 && (i-1)%(2*batch)==0) {
            if (!submit(cmd,true) || (cancel && cancel->load())) return false;
            cmd=SDL_AcquireGPUCommandBuffer(device);
            if (!cmd) return false;
        }
        if (!i) {
            tile.range={0,0,tile.w,tile.h};
            pass(resume ? 4 : 0);
            continue;
        }
        const auto& filter=filters[(i-1)/2];
        tile.range=filter.rect;
        tile.stride=filter.stride;
        if (tile.range.w<0) {
            if (i%2) continue;
            tile.range.w=-tile.range.w;
            pass(3);
        } else if (i%2) {
            // Deferred conversion keeps unrelated pending brushes from
            // overwriting one another in the compact workspace.
            if (filter.spectral) pass(5);
            if (filter.stride>1) { pass(6); pass(7); }
            else pass(1);
        } else pass(2);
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
