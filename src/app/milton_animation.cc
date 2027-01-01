// SPDX-License-Identifier: GPL-3.0-or-later
// Strokes retain their layer-wide history order. A block chooses which cel to
// expose, so moving a hold never reorders strokes or changes selection indices.
static bool animation_sync_artwork(CanvasState* canvas, int frame = -1)
{
    auto* t = canvas->animation;
    if (!t) return false;
    if (frame < 0) frame = t->frame;
    bool changed = false;
    for (auto* l=canvas->root_layer; l; l=l->next) {
        int cel = l->static_cel;
        if (l->animated()) {
            const auto& row = t->keys[l->id];
            int i = animation_block_at(row,frame);
            cel = i < 0 ? -1 : row[i].cel;
        }
        if (l->active_cel != cel) {
            l->active_cel = cel;
            changed = true;
        }
    }
    return changed;
}

static void animation_restore_artwork(CanvasState* canvas)
{
    auto* t = canvas->animation;
    if (!t) return;
    auto reserve = [&](int id) { t->next_cel = max(t->next_cel,id+1); };
    for (auto& row : t->undo_rows) for (auto& block : *row) reserve(block.cel);
    for (auto* l=canvas->root_layer; l; l=l->next) {
        reserve(l->static_cel);
        for (i64 i=0; i<l->strokes.count; ++i) reserve(l->strokes[i]->cel);
        for (auto& block : t->keys[l->id]) reserve(block.cel);
    }
    // Prototype rows had only filled markers. Keep their layer artwork on
    // the first hold and give subsequent holds independent empty cels.
    for (auto& entry : t->keys) {
        bool seen_zero = false;
        for (auto& block : entry.second) {
            if (block.cel) continue;
            if (seen_zero) block.cel = t->next_cel++;
            seen_zero = true;
        }
    }
    animation_sync_artwork(canvas);
}

static void animation_copy_artwork(Milton* milton, Layer* layer, int source, int target)
{
    auto* canvas = milton->canvas;
    if (canvas->infinite) milton_flush_save(milton);
    const i64 count = layer->strokes.count;
    for (i64 i=0; i<count; ++i) {
        Stroke* original = layer->strokes[i];
        if (original->cel != source) continue;
        Stroke copy{};
        copy_stroke(&canvas->arena,milton->view,original,&copy);
        if (canvas->infinite) {
            canvas->infinite->restore_transform(copy.points,original->points,copy.num_points,copy.brush.radius);
        }
        copy.id = canvas->stroke_id_count++;
        copy.cel = target;
        layer::layer_push_stroke(layer,copy);
        push(&canvas->history,HistoryElement{HistoryElement_STROKE_ADD_JOINED,layer->id});
    }
}

// A first mark in a gap creates a hold without pushing existing drawings.
// The caller joins that mark to the row edit for a single undo.
static bool animation_assign_stroke(Milton* milton, Layer* layer, Stroke& stroke)
{
    stroke.cel = layer->static_cel;
    if (!layer->animated()) return false;
    auto& t = *milton->canvas->animation;
    t.playing = false;
    auto& row = t.keys[layer->id];
    int i = animation_block_at(row,t.frame);
    if (i < 0) {
        animation_focus_layer(milton->canvas,layer);
        AnimationRow previous = row;
        animation_clear_selection(row);
        auto pos = std::lower_bound(row.begin(),row.end(),t.frame,
            [](const AnimationBlock& b,int frame) { return b.start < frame; });
        int end = t.frame+t.new_length;
        if (pos != row.end()) end = min(end,pos->start);
        t.length = max(t.length,end);
        auto block = row.insert(pos,{t.frame,end,true,true,true});
        block->cel = t.next_cel++;
        t.edit_cell = t.frame;
        stroke.cel = layer->active_cel = block->cel;
        milton_commit_animation_row(milton,previous);
        return true;
    }
    stroke.cel = row[i].cel;
    row[i].filled = true;
    return false;
}

static void animation_refresh_marker(CanvasState* canvas, Layer* layer, int cel)
{
    if (!layer->animated()) return;
    for (auto& block : canvas->animation->keys[layer->id]) {
        if (block.cel != cel) continue;
        block.filled = false;
        for (i64 i=layer->strokes.count; i>0; --i) {
            if (layer->strokes[i-1]->cel == cel) { block.filled = true; break; }
        }
        break;
    }
}
