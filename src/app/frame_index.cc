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

    // Build lazily on the first spatial edit. Keep one tree per native
    // grid so that even coincident overview pixels remain distinguishable.
    struct Entry {
        Rect box;
        i64 radius, order;
        friend void swap(Entry& a,Entry& b) { std::swap(a,b); }
    };
    struct Node { Rect box; i64 radius; size_t right; };
    struct Tree {
        std::vector<Entry> entries;
        std::vector<Node> nodes;
        size_t split(size_t begin,size_t end) {
            size_t index=nodes.size();
            Node n{rect_without_size(),0,0};
            for (size_t i=begin;i<end;++i) {
                n.box=rect_union(n.box,entries[i].box);
                n.radius=max(n.radius,entries[i].radius);
            }
            nodes.push_back(n);
            if (end-begin>8) {
                bool x=double(n.box.right)-n.box.left>double(n.box.bottom)-n.box.top;
                size_t mid=begin+(end-begin)/2;
                std::nth_element(entries.begin()+begin,entries.begin()+mid,entries.begin()+end,
                    [x](const Entry& a,const Entry& b) {
                        return x ? a.box.left<b.box.left : a.box.top<b.box.top;
                    });
                split(begin,mid);
                auto right=split(mid,end);
                nodes[index].right=right;
            }
            return index;
        }
    };
    std::map<u32,Tree> trees;
    std::vector<i64> always;

    std::vector<i64> query(const InfiniteCanvas& world,u32 frame,const std::vector<Rect>& regions) {
        if (trees.empty() && always.empty()) {
            for (auto& block:blocks) for (int i=0;i<block.count;++i) {
                auto& stroke=block.bucket->data[block.start+i];
                i64 order=block.first+i;
                if (!block.simple || stroke.brush.shape!=BrushShape_ROUND ||
                    stroke.large_dab || (stroke.flags & StrokeFlag_FILL)) {
                    always.push_back(order);
                    continue;
                }
                auto& s=*buffers[order];
                auto box=bounding_rect_for_points(s.original.data(),int(s.original.size()));
                trees[s.frame].entries.push_back({box,s.radius,order});
            }
            for (auto& pair:trees) pair.second.split(0,pair.second.entries.size());
        }
        auto result=always;
        for (auto& pair:trees) {
            auto& tree=pair.second;
            auto& a=world.frames[pair.first];
            auto& b=world.frames[frame];
            InfiniteCanvas::Projection projection(a,b);
            auto project=[&](v2l p) {
                if (pair.first==frame) return p;
                return projection.ready ? projection.apply(p) : InfiniteCanvas::convert(p,a,b);
            };
            auto hits=[&](Rect box,i64 radius) {
                auto lo=project({box.left,box.top}),hi=project({box.right,box.bottom});
                double reach=double(radius)*InfiniteCanvas::factor(a.level,b.level)+4;
                for (auto r:regions)
                    if (double(lo.x)-reach<=r.right && double(hi.x)+reach>=r.left &&
                        double(lo.y)-reach<=r.bottom && double(hi.y)+reach>=r.top) return true;
                return false;
            };
            auto visit=[&](auto&& self,size_t index,size_t begin,size_t end)->void {
                auto& node=tree.nodes[index];
                if (!hits(node.box,node.radius)) return;
                if (node.right) {
                    size_t mid=begin+(end-begin)/2;
                    self(self,index+1,begin,mid);
                    self(self,node.right,mid,end);
                } else for (size_t i=begin;i<end;++i) {
                    auto& item=tree.entries[i];
                    if (hits(item.box,item.radius)) result.push_back(item.order);
                }
            };
            visit(visit,0,0,tree.entries.size());
        }
        std::sort(result.begin(),result.end());
        return result;
    }

    void build(InfiniteCanvas& world,StrokeList& list) {
        trees.clear();
        always.clear();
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
