// Project only the raster request. Document coordinates stay intact.
bool project_mask(const Mask& mask,const Viewport& view,int w,int h,
                  std::vector<ClipVertex>& poly,const std::atomic_bool* cancel) {
    poly.clear();
    double extent=std::abs(double(view.anchor.x))+std::abs(double(view.anchor.y))+w+h+4;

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
    return true;
}

static void mask_record(std::vector<Word>& data,const Mask& mask,
                        const std::vector<ClipVertex>& poly,size_t first,size_t count) {
    // Axis-aligned selections use the same half-open test as the
    // winding loop. Keep the comparison in canvas coordinates.
    if (poly.size()==4) {
        auto a=poly[0],b=poly[1],c=poly[2],d=poly[3];
        if ((a.x==b.x && b.y==c.y && c.x==d.x && d.y==a.y)
            || (a.y==b.y && b.x==c.x && c.y==d.y && d.x==a.x)) {
            data.insert(data.end(),{0xffffffffu,Word(mask.inverted),
                bits(float(std::fmin(a.x,c.x))),bits(float(std::fmin(a.y,c.y))),
                bits(float(std::fmax(a.x,c.x))),bits(float(std::fmax(a.y,c.y)))});
            return;
        }
    }
    // Bit 1 continues parity from the previous batch. Bit 2 defers
    // intersection with the chain until this contour is complete.
    data.push_back(Word(count));
    data.push_back(Word(mask.inverted) | (first ? 2u : 0u) | (first+count<poly.size() ? 4u : 0u));
    if (!count) return;
    auto prior=poly[first ? first-1 : poly.size()-1];
    data.insert(data.end(),{bits(float(prior.x)),bits(float(prior.y))});
    float previous_y=float(prior.y);
    for (size_t start=first;start<first+count;start+=16) {
        size_t block=data.size();
        data.resize(block+2);
        float low=previous_y, high=previous_y;
        for (size_t j=start;j<start+16 && j<first+count;++j) {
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

struct MaskKey {
    const std::vector<Mask>* chain;
    bool centered;
    bool operator==(const MaskKey& other) const {
        if (centered!=other.centered || chain->size()!=other.chain->size()) return false;
        for (size_t i=0;i<chain->size();++i) {
            auto& a=(*chain)[i];
            auto& b=(*other.chain)[i];
            if (a.inverted!=b.inverted || a.points.size()!=b.points.size()
                || std::memcmp(a.points.data(),b.points.data(),a.points.size()*sizeof(Point))) return false;
        }
        return true;
    }
};
using MaskPage=std::vector<MaskKey>;
SDL_GPUBuffer* coverage=nullptr;
Word coverage_bytes=0;

// The submission lock protects these bits through every filter, continuation
// and command page of one tile. Never carry keys across view or tile changes.
bool raster_masks(Tile tile,const Viewport& view,const std::vector<Word>& commands,
                  const MaskPage& masks,MaskPage& mask_cache,TileReport& stats,
                  const std::atomic_bool* cancel) {
    tile.phase=8;
    tile.range={0,0,tile.w,tile.h};
    std::vector<ClipVertex> poly;
    for (size_t slot=0;slot<masks.size();++slot) {
        auto key=masks[slot];
        if (mask_cache.size()>slot && mask_cache[slot]==key) continue;
        ++mask_chains;
        std::vector<Word> batch(commands.begin(),commands.begin()+7);
        batch.insert(batch.end(),{Word(1u<<slot),mask_cache.empty() ? 2u : 0u,0});
        auto flush=[&] {
            if (cancel && cancel->load()) return false;
            stats.reason=TileFailure::allocation;
            if (!allocate(width,height,Word(batch.size()*4))) return false;
            auto* cmd=copy_commands(batch,stats);
            if (!cmd) return false;
            SDL_GPUStorageTextureReadWriteBinding target{resolve ? precise : output,0,0,false};
            SDL_GPUStorageBufferReadWriteBinding work[]={{scratch,false},{fields,false},
                {pigments,false},{paint,false},{coverage,false},{spill,false}};
            SDL_PushGPUComputeUniformData(cmd,0,&tile,sizeof(tile));
            auto* pass=SDL_BeginGPUComputePass(cmd,&target,1,work,6);
            SDL_BindGPUComputePipeline(pass,pipeline);
            SDL_BindGPUComputeStorageBuffers(pass,0,&storage,1);
            SDL_DispatchGPUCompute(pass,(tile.w+7)/8,(tile.h+7)/8,1);
            SDL_EndGPUComputePass(pass);
            ++mask_batches;
            batch.resize(10);
            batch[8]=1;
            batch[9]=0;
            return submit(cmd,true);
        };
        // Cap shader loop length independently of the transfer budget.
        // Ten header words, four contour words and 512 blocks
        // containing 16 xy pairs and two vertical bounds each.
        constexpr size_t block_words=34, limit_words=10+4+512*block_words;
        size_t limit=command_words<limit_words ? command_words : limit_words;
        if (limit<10+4+block_words) { stats.reason=TileFailure::commands; return false; }
        for (auto& mask:*key.chain) {
            if (!project_mask(mask,view,tile.w,tile.h,poly,cancel)) return false;
            size_t first=0;
            do {
                if (batch.size()+4+block_words>limit && !flush()) return false;
                size_t room=((limit-batch.size()-4)/block_words)*16;
                size_t count=poly.size()-first;
                if (count>room) count=room;
                ++batch[9];
                if (key.centered) batch[9]|=0x80000000u;
                mask_record(batch,mask,poly,first,count);
                first+=count;
            } while (first<poly.size());
        }
        if (!flush()) return false;
        if (slot==mask_cache.size()) mask_cache.push_back(key);
        else mask_cache[slot]=key;
    }
    return true;
}
