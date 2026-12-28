// SPDX-License-Identifier: GPL-3.0-or-later
// MLT 21. Only shared origins need sparse digits. All samples retain their
// original point layout, regardless of how far away the camera has moved.
static constexpr u32 max_canvas_frames = 1<<20;
static constexpr u32 max_frame_digits = 1<<22;

// Do not serialize navigation history, temporary flight positions or deleted artwork.
struct SavedFrames {
    std::vector<u32> ids;
    bool guide_frames=false;
    bool write_id(FILE* file,u32 id) const {
        return ids.empty() || (id<ids.size() && ids[id]!=UINT32_MAX && write_data(&ids[id],4,1,file));
    }

    bool bookmarks(FILE* file,ViewBookmark* data,int n) const {
        if (ids.empty()) return write_data(data,sizeof(ViewBookmark),n,file);
        for (int i=0; i<n; ++i) {
            ViewBookmark b = data[i];
            u32 id = bookmark_frame(b);
            if (id>=ids.size() || ids[id]==UINT32_MAX) return false;
            for (int j=0; j<3; ++j) b.reserved[j] = u8(ids[id]>>(8*j));
            if (!write_data(&b,sizeof(b),1,file)) return false;
        }
        return true;
    }
};

static bool write_frames(FILE* file, CanvasState* canvas, SavedFrames& saved)
{
    auto* world = canvas->infinite;
    if (!world) return true;
    auto& ids = saved.ids;
    ids.assign(world->frames.size(),UINT32_MAX);
    ids[0] = ids[world->current] = 0;
    auto retain=[&](const PerspectiveState& state) {
        if (InfiniteCanvas::guide_unchanged(state) && state.source_frame!=world->current) {
            ids[state.source_frame]=0;
            saved.guide_frames=true;
        }
    };
    retain(canvas->perspective);
    for (auto& mode : canvas->perspective_mode_states) retain(mode);
    for (auto& guide : canvas->perspective_guides) retain(guide.state);
    for (auto& b : canvas->bookmarks) {
        if (bookmark_frame(b)>=ids.size()) return false;
        ids[bookmark_frame(b)] = 0;
    }
    for (auto& k : canvas->flight_path) {
        if (k.frame_id>=ids.size()) return false;
        ids[k.frame_id] = 0;
    }
    for (auto* l=canvas->root_layer; l; l=l->next) {
        StrokeIterator it{};
        for (auto* st=stroke_iter_init(&l->strokes,&it); st; st=stroke_iter_next(&it)) {
            if (auto* s=world->lookup(st->points,st->num_points,st->brush.radius)) ids[s->frame]=0;
            for (auto* mask=st->mask; mask; mask=mask->parent)
                if (auto* m=world->lookup(mask->points,mask->count,0)) ids[m->frame]=0;
        }
    }
    u32 count = 0;
    for (auto& id : ids) if (id!=UINT32_MAX) id=count++;
    if (count>max_canvas_frames || !write_data(&count,4,1,file) || !saved.write_id(file,world->current)) return false;
    size_t left = max_frame_digits;
    for (size_t i=0; i<ids.size(); ++i) {
        if (ids[i]==UINT32_MAX) continue;
        auto& f=world->frames[i];
        if (!write_data(&f.level,4,1,file)) return false;
        for (auto* axis : {&f.origin.x,&f.origin.y}) {
            auto& digits = axis->components();
            if (digits.size()>left) return false;
            left -= digits.size();
            u32 n = u32(digits.size());
            if (!write_data(&n,4,1,file)) return false;
            for (auto [power,digit] : digits) {
                if (power<INT32_MIN || power>INT32_MAX) return false;
                i32 pair[] = {i32(power),digit};
                if (!write_data(pair,4,2,file)) return false;
            }
        }
    }
    return true;
}

static bool read_frames(FILE* file, CanvasState* canvas)
{
    u32 count, current;
    if (!fread_checked(&count,4,1,file) || !count || count>max_canvas_frames ||
        !fread_checked(&current,4,1,file) || current>=count) return false;
    InfiniteCanvas world;
    world.frames.clear();
    world.current = current;
    u32 left = max_frame_digits;
    for (u32 i=0; i<count; ++i) {
        InfiniteCanvas::Frame frame{};
        if (!fread_checked(&frame.level,4,1,file)) return false;
        for (auto* axis : {&frame.origin.x,&frame.origin.y}) {
            u32 n;
            if (!fread_checked(&n,4,1,file) || n>left) return false;
            left -= n;
            i64 last = INT64_MIN;
            for (u32 j=0; j<n; ++j) {
                i32 pair[2];
                if (!fread_checked(pair,4,2,file) || pair[0]<=last || !pair[1]
                    || pair[1]<-2048 || pair[1]>2047) return false;
                axis->add(pair[0],pair[1]);
                last = pair[0];
            }
        }
        if (!i && (frame.level || frame.origin.x.occupied() || frame.origin.y.occupied())) return false;
        world.frames.push_back(std::move(frame));
    }
    canvas->infinite = new InfiniteCanvas;
    canvas->infinite->current = current;
    canvas->infinite->frames = std::move(world.frames);
    return true;
}

static bool read_frame_id(FILE* file, CanvasState* c, u32& id)
{
    return !c->infinite || (fread_checked(&id,4,1,file) && id<c->infinite->frames.size());
}
