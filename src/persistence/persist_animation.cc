// SPDX-License-Identifier: GPL-3.0-or-later
// MLT 23 wraps the existing drawing version (including optional compact encoding).
// Settings follow the layer count and GUID. Each layer owns its row on disk.
// Optional MLT 23 layer extension. Earlier timeline prototypes stored no artwork IDs.
static constexpr i32 mlt_layer_cels = 1 << 2;
static constexpr u32 max_animation_blocks = 1u << 22;

static void snapshot_animation(AnimationSave& save, CanvasState* canvas)
{
    const auto* t = canvas->animation;
    if (t) { static_cast<AnimationDocument&>(save) = *t; }
    // Snapshot types alongside rows so a conversion during an async save
    // cannot combine a new type with an old row.
    for (auto* l = canvas->root_layer; l; l = l->next) {
        save.static_cels[l->id] = l->static_cel;
        if (l->animated()) { save.keys.try_emplace(l->id); }
        else { save.keys.erase(l->id); }
    }
    // Work backwards so a cleared history, removed layer or large old edit
    // cannot displace a more recent undo. Live rows have a separate budget.
    size_t index = t ? t->undo_rows.size() : 0;
    save.history.resize(canvas->history.count);
    size_t first = save.history.size();
    u32 remaining = max_animation_blocks;
    for (i64 i = canvas->history.count; i > 0; --i) {
        const auto h = canvas->history[i-1];
        if (animation_row_history(h.type)) {
            if (!index) { continue; }
            const auto& row = t->undo_rows[--index];
            if (!layer::get_by_id(canvas->root_layer,h.layer_id)) { continue; }
            if (row->size() > remaining) { index = 0; continue; }
            remaining -= (u32)row->size();
            save.undo_rows.push_back(row);
        }
        save.history[--first] = h;
    }
    save.history.erase(save.history.begin(),save.history.begin()+first);
    std::reverse(save.undo_rows.begin(),save.undo_rows.end());
}

static bool valid_animation_settings(const AnimationSettings& t)
{
    return t.length > 0 && t.length <= (1<<24) &&
           t.playback_start >= 0 && t.playback_start < t.playback_end &&
           t.playback_end <= 9999 && t.playback_end <= t.length &&
           t.frame >= t.playback_start && t.frame < t.playback_end &&
           t.edit_cell >= 0 && t.edit_cell < t.length &&
           t.new_length >= 1 && t.new_length <= 9999 && t.fps >= 1 && t.fps <= 240 &&
           t.zoom >= t.MinZoomPercent/100.f && t.zoom <= t.MaxZoomPercent/100.f &&
           t.scroll_x >= 0 && t.scroll_x <= t.length+1 &&
           t.scroll_y >= 0 && t.scroll_y <= (1<<24);
}

static bool write_animation_settings(FILE* fd, const AnimationSettings& t)
{
    // Bit 1 adds the optional guide controls to the MLT 23 timeline.
    const auto& o = t.onions;
    const bool guides = !(o == OnionSettings{});
    const i32 settings[] = {t.length,t.playback_start,t.playback_end,t.new_length,
                            t.layer,t.frame,t.edit_cell,t.fps,int(t.loop) | (guides ? 2 : 0)};
    const f32 view[] = {t.zoom,t.scroll_x,t.scroll_y};
    if (!valid_animation_settings(t) || !write_data(settings,sizeof(settings),1,fd) ||
        !write_data(view,sizeof(view),1,fd)) return false;
    if (!guides) return true;
    const i32 counts[] = {o.enabled,o.previous,o.next};
    return write_data(counts,sizeof(counts),1,fd) && write_data(o.previous_color.d,sizeof(f32),3,fd)
        && write_data(o.next_color.d,sizeof(f32),3,fd);
}

static bool read_animation_settings(FILE* fd, AnimationSettings& t)
{
    i32 settings[9];
    f32 view[3];
    if (!fread_checked(settings,sizeof(settings),1,fd) ||
        !fread_checked(view,sizeof(view),1,fd) || (settings[8] & ~3)) {
        return false;
    }
    t.length = settings[0];
    t.playback_start = settings[1];
    t.playback_end = settings[2];
    t.new_length = settings[3];
    t.layer = settings[4];
    t.frame = settings[5];
    t.edit_cell = settings[6];
    t.fps = settings[7];
    t.loop = (settings[8] & 1) != 0;
    t.onions = {};
    if (settings[8] & 2) {
        auto& o = t.onions;
        i32 counts[3];
        if (!fread_checked(counts,sizeof(counts),1,fd) || (counts[0] & ~1) ||
            counts[1]<0 || counts[1]>o.limit || counts[2]<0 || counts[2]>o.limit ||
            !fread_checked(o.previous_color.d,sizeof(f32),3,fd) || !fread_checked(o.next_color.d,sizeof(f32),3,fd)) return false;
        for (int i=0; i<3; ++i) {
            if (!(o.previous_color.d[i]>=0 && o.previous_color.d[i]<=1 && o.next_color.d[i]>=0 && o.next_color.d[i]<=1)) return false;
        }
        o.enabled = counts[0] != 0;
        o.previous = counts[1];
        o.next = counts[2];
    }
    t.zoom = view[0];
    t.scroll_x = view[1];
    t.scroll_y = view[2];
    return valid_animation_settings(t);
}

static bool write_animation_blocks(FILE* fd, const AnimationRow& row, int length, u32& remaining)
{
    if (row.size() > remaining) { return false; }
    const u32 count = (u32)row.size();
    remaining -= count;
    if (!write_data(&count,4,1,fd)) { return false; }
    int end = 0;
    for (const auto& b : row) {
        if (b.cel < 0 || b.cel > (INT_MAX >> 3)) { return false; }
        const i32 block[] = {b.start,b.end,i32(b.filled) | (b.selected<<1) | (b.anchor<<2) | (b.cel<<3)};
        if (b.start < end || b.end <= b.start || b.end > length ||
            !write_data(block,sizeof(block),1,fd)) { return false; }
        end = b.end;
    }
    return true;
}

static bool write_animation_row(FILE* fd, const AnimationDocument& t, int id, u32& remaining)
{
    const auto it = t.keys.find(id);
    const AnimationRow empty;
    return write_animation_blocks(fd,it == t.keys.end() ? empty : it->second,t.length,remaining);
}

static bool write_animation_history(FILE* fd, const AnimationSave& save)
{
    u32 remaining = max_animation_blocks;
    for (const auto& row : save.undo_rows) {
        if (!write_animation_blocks(fd,*row,save.length,remaining)) { return false; }
    }
    return true;
}

static bool read_animation_blocks(FILE* fd, AnimationRow& row, int length, u32& remaining)
{
    u32 count;
    if (!fread_checked(&count,4,1,fd) || count > remaining || count > (u32)length) { return false; }
    remaining -= count;
    int end = 0;
    bool anchored = false;
    for (u32 i = 0; i < count; ++i) {
        i32 block[3];
        if (!fread_checked(block,sizeof(block),1,fd) || block[0] < end ||
            block[1] <= block[0] || block[1] > length || block[2] < 0) { return false; }
        AnimationBlock b{block[0],block[1],bool(block[2]&1),bool(block[2]&2),bool(block[2]&4)};
        b.cel = block[2] >> 3;
        if (b.anchor && (anchored || !b.selected)) { return false; }
        anchored |= b.anchor;
        row.push_back(b);
        end = b.end;
    }
    return true;
}

static bool read_animation_row(FILE* fd, AnimationDocument& t, int id, u32& remaining)
{
    return !t.keys.count(id) && read_animation_blocks(fd,t.keys[id],t.length,remaining);
}
