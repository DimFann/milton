// SPDX-License-Identifier: GPL-3.0-or-later
// Project neighboring drawings into the normal GPU replay as isolated layers.
// Only the editor thread sees these borrowed samples. Both backends already
// cache immutable snapshots, tiles and GPU geometry for unchanged strokes.
struct OnionPreview
{
    struct Hold {
        int cel;
        float alpha;
        v3f tint;

        bool operator==(const Hold& b) const
        {
            return cel == b.cel && alpha == b.alpha && tint == b.tint;
        }
    };
    struct Slot {
        Arena arena = arena_init();
        Layer layer{};
        std::vector<Stroke*> sources;
        ~Slot() { arena_free(&arena); }
    };
    std::vector<Hold> previous;
    u64 revision = 0;
    Layer* target = nullptr;
    std::vector<std::unique_ptr<Slot>> slots;

    void trim(RenderBackend* r, size_t count)
    {
        while (slots.size() > count) {
            StrokeIterator it{};
            for (auto* s=stroke_iter_init(&slots.back()->layer.strokes,&it); s; s=stroke_iter_next(&it)) {
                gpu_free_strokes(s,1,r,false);
            }
            slots.pop_back();
        }
    }
};

static void gpu_clear_onions(RenderBackend* r)
{
    if (!r || !r->onions) return;
    r->onions->trim(r,0);
    delete r->onions;
    r->onions = nullptr;
    r->drawing_onions = false;
}

// Insert once, directly below the working layer. Document links stay intact
// for concurrent saves and for exports, picking and history operations.
static Layer* onion_layer(RenderBackend* r, Layer* previous, Layer* next)
{
    if (r && r->drawing_onions && next == r->onions->target && previous == next->prev) {
        return &r->onions->slots.front()->layer;
    }
    return next;
}

static void gpu_end_onions(RenderBackend* r)
{
    if (r) r->drawing_onions = false;
}

static bool onion_update_slot(RenderBackend* r, OnionPreview::Slot& slot, const OnionPreview::Hold& hold)
{
    Layer& layer = slot.layer;
    auto& list = layer.strokes;
    bool changed = layer.alpha != hold.alpha;
    layer.alpha = hold.alpha;
    i64 index = 0;
    for (auto* src : slot.sources) {
        Stroke copy = *src;
        copy.cel = 0;
        copy.layer_id = layer.id;
        copy.render_handle = 0;
        if (!(copy.flags & (StrokeFlag_ERASER | StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH))) {
            copy.brush.color = to_premultiplied(hold.tint,copy.brush.color.a);
        }
        if (index < list.count) {
            auto* old = list[index];
            if (old->id != copy.id || old->content_revision != copy.content_revision ||
                old->points != copy.points || old->mask != copy.mask || old->flags != copy.flags ||
                old->num_points != copy.num_points || !brush_equal(old->brush,copy.brush)) {
                gpu_free_strokes(old,1,r,false);
                copy.render_handle = old->render_handle;
                *old = copy;
                changed = true;
            }
        } else {
            push(&list,copy);
            changed = true;
        }
        ++index;
    }
    while (list.count > index) {
        gpu_free_strokes(peek(&list),1,r,false);
        pop(&list);
        changed = true;
    }
    if (changed) list_refresh_bounds(&layer);
    return changed;
}

static bool gpu_begin_onions(Milton* m)
{
    auto* r = m->renderer;
    if (!r) return false;
    auto* t = m->canvas->animation;
    auto* target = m->canvas->working_layer;
    std::vector<OnionPreview::Hold> holds;
    if (t && t->onions.enabled && !t->playing && m->gui->show_animation &&
        target && target->animated() && (target->flags & LayerFlags_VISIBLE) && target->alpha > 0) {
        const auto& row = t->keys[target->id];
        const auto& o = t->onions;
        int right = int(std::upper_bound(row.begin(),row.end(),t->frame,
            [](int cell,const AnimationBlock& b){ return cell < b.start; }) - row.begin());
        int left = right-1;
        if (left >= 0 && row[left].end > t->frame) --left;
        for (int d=max(o.previous,o.next); d>0; --d) {
            float opacity = target->alpha * 0.42f / d;
            if (d<=o.previous && left-d+1>=0) holds.push_back({row[left-d+1].cel,opacity,o.previous_color});
            if (d<=o.next && right+d-1<int(row.size())) holds.push_back({row[right+d-1].cel,opacity,o.next_color});
        }
    }
    if (holds.empty()) {
        bool changed = r->onions != nullptr;
        gpu_clear_onions(r);
        return changed;
    }
    if (!r->onions) r->onions = new OnionPreview;
    auto& preview = *r->onions;
    // Pointer motion and live pen samples do not change neighboring holds.
    // Structural edits and transforms refresh list bounds. Rebasing clears the preview.
    if (preview.target == target && preview.revision == target->strokes.revision &&
        preview.previous == holds && preview.slots.front()->layer.groups == target->groups &&
        preview.slots.front()->layer.effects == target->effects) {
        r->drawing_onions = true;
        return false;
    }
    preview.previous = holds;
    preview.revision = target->strokes.revision;
    bool changed = preview.target != target || preview.slots.size() != holds.size();
    preview.target = target;
    preview.trim(r,holds.size());
    std::map<int,OnionPreview::Slot*> by_cel;
    for (size_t i=0; i<holds.size(); ++i) {
        if (i == preview.slots.size()) {
            auto slot = std::make_unique<OnionPreview::Slot>();
            slot->layer.id = -2-int(i);
            slot->layer.flags = LayerFlags_VISIBLE;
            slot->layer.strokes.arena = &slot->arena;
            strokelist_init_bucket(&slot->layer.strokes.root);
            preview.slots.push_back(std::move(slot));
        }
        auto* slot = preview.slots[i].get();
        slot->sources.clear();
        by_cel[holds[i].cel] = slot;
    }
    // One pass over the layer regardless of the requested number of holds.
    StrokeIterator it{};
    for (auto* s=stroke_iter_init(&target->strokes,&it); s; s=stroke_iter_next(&it)) {
        auto found = by_cel.find(s->cel);
        if (found != by_cel.end()) found->second->sources.push_back(s);
    }
    for (size_t i=0; i<holds.size(); ++i) {
        auto& slot = *preview.slots[i];
        changed |= slot.layer.groups != target->groups || slot.layer.effects != target->effects;
        slot.layer.next = i+1<holds.size() ? &preview.slots[i+1]->layer : target;
        slot.layer.groups = target->groups;
        slot.layer.effects = target->effects;
        changed |= onion_update_slot(r,slot,holds[i]);
    }
    r->drawing_onions = true;
    return changed;
}
