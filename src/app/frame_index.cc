// SPDX-License-Identifier: GPL-3.0-or-later
// Index consecutive samples of the same drawing grid without reordering
// layer replay. Only a proven identical point and radius can bypass edits
// to the local stroke buffers. Conservative bounds also cover long paths.
struct FrameIndex {
    struct Block {
        StrokeBucket* bucket;
        int start, count;
        u32 frame;
        Rect native, displayed;
        i64 radius;
        bool simple;
        size_t first;
    };
    std::vector<Block> blocks;
    std::vector<InfiniteCanvas::Source*> buffers;
    u64 revision=0, pass=0;
    i64 skipped=0;

    void build(InfiniteCanvas& world,StrokeList& list) {
        blocks.clear();
        buffers.clear();
        revision=list.revision;
        i64 left=list.count;
        for (auto* bucket=&list.root;left>0;bucket=bucket->next) {
            int count=int(min(left,i64(STROKELIST_BUCKET_COUNT)));
            left-=count;
            for (int i=0;i<count;++i) {
                auto& stroke=bucket->data[i];
                auto& source=world.sources[stroke.points];
                bool simple=stroke.num_points>0 && !stroke.mask && !stroke.bristles &&
                            !stroke.large_dab && source.radius>0;
                if (!i || blocks.back().count>=64 || blocks.back().frame!=source.frame ||
                    blocks.back().simple!=simple) {
                    blocks.push_back({bucket,i,0,source.frame,rect_without_size(),rect_without_size(),
                                      0,simple,buffers.size()});
                }
                auto& block=blocks.back();
                ++block.count;
                buffers.push_back(&source);
                block.displayed=rect_union(block.displayed,stroke.bounding_rect);
                if (simple) {
                    auto bounds=bounding_rect_for_points(source.original.data(),stroke.num_points);
                    block.native=rect_union(block.native,bounds);
                    block.radius=max(block.radius,source.radius);
                }
            }
        }
    }

    static bool collapsed(const InfiniteCanvas::Frame& source,const InfiniteCanvas::Frame& target,
                          const Block& block,v2l& point) {
        if (i64(target.level)-source.level<1 ||
            block.radius*InfiniteCanvas::factor(source.level,target.level)>=1.5) return false;
        auto& box=block.native;
        point=InfiniteCanvas::convert({box.left,box.top},source,target);
        return point==InfiniteCanvas::convert({box.right,box.bottom},source,target);
    }

    void project(InfiniteCanvas& world,StrokeList& list,u32 from,u32 to) {
        bool rebuild=pass+1!=world.pass || revision!=list.revision || blocks.empty();
        pass=world.pass;
        skipped=0;
        if (rebuild) {
            i64 left=list.count;
            for (auto* bucket=&list.root;left>0;bucket=bucket->next) {
                bucket->bounding_rect=rect_without_size();
                int count=int(min(left,i64(STROKELIST_BUCKET_COUNT)));
                left-=count;
                for (int i=0;i<count;++i) {
                    auto& stroke=bucket->data[i];
                    world.stroke(stroke,from,to);
                    bucket->bounding_rect=rect_union(bucket->bounding_rect,stroke.bounding_rect);
                }
            }
            build(world,list);
            return;
        }
        for (auto& block : blocks) {
            auto& grid=world.frames[block.frame];
            v2l before{}, after{};
            if (!block.start) block.bucket->bounding_rect=rect_without_size();
            if (block.simple && block.count>=4 && collapsed(grid,world.frames[from],block,before)
                && collapsed(grid,world.frames[to],block,after) && before==after) {
                for (int i=0;i<block.count;++i) buffers[block.first+i]->pass=pass;
                skipped+=block.count;
            } else {
                block.displayed=rect_without_size();
                for (int i=0;i<block.count;++i) {
                    auto& stroke=block.bucket->data[block.start+i];
                    world.stroke(stroke,from,to);
                    block.displayed=rect_union(block.displayed,stroke.bounding_rect);
                }
            }
            block.bucket->bounding_rect=rect_union(block.bucket->bounding_rect,block.displayed);
        }
    }
};
