// SPDX-License-Identifier: GPL-3.0-or-later

#include "animation.h"
#include <algorithm>

static void
animation_clear_selection(AnimationRow& row)
{
    for (auto& b : row) { b.selected = b.anchor = false; }
}

static void
animation_select(AnimationRow& row, int index, bool ctrl, bool shift)
{
    if (shift) {
        for (int i = 0; i < (int)row.size(); ++i) {
            if (!row[i].anchor) { continue; }
            for (int j = 0; j < (int)row.size(); ++j) {
                row[j].selected = (ctrl && row[j].selected) || (j >= min(i,index) && j <= max(i,index));
            }
            return;
        }
    }
    if (!ctrl) { animation_clear_selection(row); }
    row[index].selected = !row[index].selected;
    if (row[index].selected) {
        for (auto& b : row) { b.anchor = false; }
        row[index].anchor = true;
    } else if (row[index].anchor) {
        row[index].anchor = false;
        for (auto& b : row) {
            if (b.selected) { b.anchor = true; break; }
        }
    }
}

static int
animation_selection_count(const AnimationRow& row)
{
    int n = 0;
    for (const auto& b : row) { n += b.selected; }
    return n;
}

static int
animation_block_at(const AnimationRow& row, int cell)
{
    for (int i = 0; i < (int)row.size(); ++i) {
        if (cell >= row[i].start && cell < row[i].end) { return i; }
    }
    return -1;
}

// Positions are measured in cells horizontally and row heights vertically.
struct AnimationMotion
{
    ImVec2 from;
    float target = 0;
    double began = 0;
    double duration = 0;
    bool arc = false;

    ImVec2 sample(double now) const
    {
        if (duration == 0 || now >= began+duration) { return ImVec2(target,0); }
        const float u = (float)((now-began)/duration);
        const float ease = u*u*(3-2*u);
        return ImVec2(from.x+(target-from.x)*ease, from.y*(1-ease)+(arc ? 0.18f*4*u*(1-u) : 0.0f));
    }
};

// Interaction state is never serialized.
struct AnimationTimeline : AnimationDocument
{
    int next_cel = 1;
    bool restore_scroll = true;
    bool dirty = false;
    enum Handle { NoDrag, Start, Body, End, Group, RangeStart, RangeEnd };
    Handle handle = NoDrag;
    AnimationRow original;
    AnimationRows undo_rows, redo_rows;
    std::vector<AnimationMotion> motion;
    bool held_preview = false;
    bool swapping = false;
    double snap_until = 0;
    double animate_until = 0;

    int original_length = 120;
    int source = 0;
    int press = 0;
    int range_at_press = 0;
    float press_x = 0;
    bool range_on_release = false;
    bool toggle_on_release = false;
    bool collapse_on_release = false;
    bool playing = false;
    bool shortcut_pending = false;
    double fraction = 0;
    int last_draw = -1;

    // Coalesce preview updates into one save request on release.
    bool take_edit()
    {
        if (!dirty || handle != NoDrag || ImGui::IsMouseDown(0) || ImGui::GetIO().WantTextInput) {
            return false;
        }
        dirty = false;
        return true;
    }

    void begin_motion(AnimationRow& row)
    {
        motion.assign(row.size(),AnimationMotion{});
        for (int i = 0; i < (int)row.size(); ++i) {
            row[i].drag_index = i;
            motion[i].target = (float)row[i].start;
        }
        held_preview = swapping = false;
        snap_until = animate_until = 0;
    }

    void update_motion(double now, bool moving, bool active, float offset)
    {
        for (const auto& b : keys[layer]) {
            AnimationMotion& m = motion[b.drag_index];
            if (moving && b.selected) {
                if (!active && held_preview) {
                    m = {ImVec2(original[b.drag_index].start+offset,0), (float)b.start, now, 0.200};
                    snap_until = now+m.duration;
                    animate_until = max(animate_until,snap_until);
                } else {
                    m = {ImVec2(), (float)b.start, now, 0};
                }
            } else if (m.target != b.start) {
                // Retarget from the displayed position when the pointer reverses mid-swap.
                const bool arc = swapping || m.arc;
                m = {m.sample(now), (float)b.start, now, arc ? 0.150 : 0.0, arc};
                animate_until = max(animate_until,now+m.duration);
            }
        }
    }

    void seek(int index)
    {
        playing = false;
        fraction = 0;
        frame = clamp(index,playback_start,playback_end-1);
        edit_cell = frame;
    }

    void toggle_playback()
    {
        if (!playing && frame >= playback_end-1) seek(playback_start);
        playing = !playing;
    }

    void set_range_start(int start)
    {
        playback_start = clamp(start,0,playback_end-1);
        seek(frame);
    }

    void set_range_end(int end)
    {
        playback_end = clamp(end,playback_start+1,9999);
        length = max(length,playback_end+1);
        seek(frame);
    }

    static void shift_following(AnimationRow& row, int index, int shift)
    {
        for (int i = index; i < (int)row.size(); ++i) {
            row[i].start += shift;
            row[i].end += shift;
        }
    }

    static void make_room(AnimationRow& row, int index, int end)
    {
        if (index < (int)row.size() && row[index].start < end) {
            shift_following(row,index,end-row[index].start);
        }
    }

    int current_block() const
    {
        auto it = keys.find(layer);
        if (it == keys.end()) { return -1; }
        const auto& row = it->second;
        const int index = animation_block_at(row,edit_cell);
        if (index >= 0 && row[index].selected) { return index; }
        for (int i = 0; i < (int)row.size(); ++i) {
            if (row[i].anchor) { return i; }
        }
        return index;
    }

    int insert_frame(bool copy)
    {
        AnimationRow& row = keys[layer];
        const int current = current_block();
        if (copy && current < 0) { return -1; }
        const int source = copy ? row[current].cel : -1;
        const int start = current < 0 ? edit_cell : row[current].end;
        const int duration = copy ? row[current].end-row[current].start : new_length;
        const bool filled = copy && row[current].filled;
        int index = current+1;
        while (index < (int)row.size() && row[index].start < start) { ++index; }
        animation_clear_selection(row);
        make_room(row,index,start+duration);
        row.insert(row.begin()+index, {start,start+duration,filled,true,true});
        row[index].cel = next_cel++;
        snap_until = animate_until = 0;
        length = max(length,row.back().end);
        seek(start);
        edit_cell = start;
        return source;
    }

    bool can_split()
    {
        const auto& row = keys[layer];
        const int index = animation_block_at(row,frame);
        return edit_cell == frame && index >= 0 && row[index].start < frame;
    }

    int split_frame(bool blank)
    {
        if (!can_split()) { return -1; }
        AnimationRow& row = keys[layer];
        const int index = animation_block_at(row,frame);
        animation_clear_selection(row);
        AnimationBlock second = row[index];
        second.start = frame;
        second.cel = next_cel++;
        second.selected = second.anchor = true;
        if (blank) { second.filled = false; }
        row[index].end = frame;
        row.insert(row.begin()+index+1,second);
        snap_until = animate_until = 0;
        seek(frame);
        return blank ? -1 : row[index].cel;
    }

    // Only occupied cells collide. A stationary block can sit in a selection gap.
    int move_group(AnimationRow& row, int delta)
    {
        std::vector<unsigned char> occupied(length);
        for (const auto& b : row) {
            if (!b.selected) {
                for (int i = b.start; i < b.end; ++i) { occupied[i] = true; }
            }
        }
        auto fits = [&](int offset) {
            for (const auto& b : row) {
                if (!b.selected) { continue; }
                if (b.start+offset < 0 || b.end+offset > length) { return false; }
                for (int i = b.start; i < b.end; ++i) {
                    if (occupied[i+offset]) { return false; }
                }
            }
            return true;
        };
        while (delta && !fits(delta)) { delta += delta > 0 ? -1 : 1; }
        for (auto& b : row) {
            if (b.selected) { b.start += delta; b.end += delta; }
        }
        std::sort(row.begin(), row.end(), [](const AnimationBlock& a, const AnimationBlock& b) {
            return a.start < b.start;
        });
        seek(press+delta);
        return delta;
    }

    static void translate(AnimationBlock& block, int delta)
    {
        block.start += delta;
        block.end += delta;
    }

    // Push only the neighbors reached by the moving block, consuming gaps first.
    bool push_block(AnimationRow& row, int delta)
    {
        int limit = 0;
        for (int i = 0; i < source; ++i) { limit += row[i].end-row[i].start; }
        const int change = max(delta,limit-row[source].start);
        translate(row[source],change);
        if (change > 0) {
            for (int i = source+1; i < (int)row.size(); ++i) {
                const int overlap = row[i-1].end-row[i].start;
                if (overlap <= 0) { break; }
                translate(row[i],overlap);
            }
            length = max(length,row.back().end);
        } else {
            for (int i = source-1; i >= 0; --i) {
                const int overlap = row[i].end-row[i+1].start;
                if (overlap <= 0) { break; }
                translate(row[i],-overlap);
            }
        }
        seek(press+change);
        return change == delta;
    }

    // Insert the whole floating span in the stationary sequence. Only the leading
    // edge determines which keys have been crossed, independent of the grab point.
    bool swap_selection(AnimationRow& row, int delta)
    {
        AnimationRow stationary, held;
        for (const auto& b : original) {
            (b.selected ? held : stationary).push_back(b);
        }
        if (held.empty() || stationary.empty()) { return false; }
        const int start = held.front().start, end = held.back().end;
        const int span = end-start;
        // Sweep from the original selection toward the pointer. Each crossed
        // key trades places with the same span, even after the pointer reaches
        // a gap. Packing back from the pointer would retarget earlier swaps.
        int destination = clamp(start+delta,0,length-span);
        int slot;
        bool crossed = false;
        if (delta > 0) {
            int edge = start;
            for (slot = 0; slot < (int)stationary.size(); ++slot) {
                auto& b = stationary[slot];
                if (b.start >= end+delta) { break; }
                if (b.end <= start) { continue; }
                crossed = true;
                const bool overlap = b.end > start+delta;
                // A disjoint selection can already straddle unselected keys.
                translate(b,max(edge-b.start,-span));
                edge = b.end;
                if (overlap) { destination = edge; }
            }
            destination = max(destination,edge);
            const int limit = slot < (int)stationary.size() ? stationary[slot].start : length;
            if (destination+span > limit) { return false; }
        } else {
            int edge = end;
            for (slot = (int)stationary.size(); slot > 0; --slot) {
                auto& b = stationary[slot-1];
                if (b.end <= start+delta) { break; }
                if (b.start >= end) { continue; }
                crossed = true;
                const bool overlap = b.start < end+delta;
                translate(b,min(edge-b.end,span));
                edge = b.start;
                if (overlap) { destination = edge-span; }
            }
            destination = min(destination,edge-span);
            const int limit = slot > 0 ? stationary[slot-1].end : 0;
            if (destination < limit) { return false; }
        }
        if (!crossed) { return false; }
        for (auto& b : held) { translate(b,destination-start); }
        stationary.insert(stationary.begin()+slot,held.begin(),held.end());
        row.swap(stationary);
        seek(press+destination-start);
        return true;
    }

    // Rebuild from the press position so reversing a drag undoes its preview.
    // Return whether the requested drop fits exactly, before any collision correction.
    bool drag(int delta, bool ctrl, bool shift = false)
    {
        AnimationRow& row = keys[layer];
        row = original;
        swapping = false;
        if (handle != Group) { length = original_length; }
        if (!delta) { seek(press); edit_cell = press; return true; }
        if (ctrl && (handle == Body || handle == End)) { return push_block(row,delta); }
        if (handle == Group || handle == Body) {
            if (shift && swap_selection(row,delta)) { swapping = true; return true; }
            return move_group(row, delta) == delta;
        }
        AnimationBlock& b = row[source];
        const int next = source+1 < (int)row.size() ? row[source+1].start : length;
        if (handle == End) {
            if (!shift) {
                b.end = max(b.start+1,b.end+delta);
                shift_following(row,source+1,b.end-original[source].end);
                length = max(length,row.back().end);
            } else {
                b.end = clamp(b.end+delta, b.start+1, next);
            }
            seek(b.end-1);
        } else if (handle == Start) {
            const int duration = b.end-b.start;
            AnimationBlock* prev = source > 0 ? &row[source-1] : nullptr;
            const bool joined = prev && !ctrl && prev->end == b.start;
            const int first = !prev ? 0 : joined ? prev->start+1 : prev->end;
            b.start = max(first,b.start+delta);
            if (!shift && !ctrl) {
                b.end = b.start+duration;
                shift_following(row,source+1,b.start-original[source].start);
                length = max(length,row.back().end);
            } else {
                b.start = min(b.start,b.end-1);
            }
            if (joined) { prev->end = b.start; }
            seek(b.start);
        }
        return true;
    }

    void advance(double seconds)
    {
        fraction += seconds * fps;
        int steps = (int)fraction;
        fraction -= steps;
        frame += steps;
        if (frame >= playback_end && !loop) { seek(playback_end - 1); }
        else { frame = playback_start+(frame-playback_start)%(playback_end-playback_start); }
        edit_cell = frame;
    }
};

static bool animation_shortcuts_active(Milton* m)
{
    return m->gui && m->gui->show_animation && m->canvas && m->canvas->animation;
}

static void animation_shortcut(Milton* m, BindableAction action)
{
    if (!animation_shortcuts_active(m)) return;
    auto& t = *m->canvas->animation;
    if (t.handle != AnimationTimeline::NoDrag) return;
    if (action == Action_ANIMATION_PLAY) {
        t.toggle_playback();
    } else {
        auto& row = t.keys[t.layer];
        auto target = std::upper_bound(row.begin(),row.end(),t.frame,
            [](int cell, const AnimationBlock& block) { return cell < block.start; });
        if (action == Action_ANIMATION_PREVIOUS) {
            // In a gap the last block is the destination. Inside a hold skip
            // that entire block, including when the playhead is on its start.
            if (target == row.begin()) return;
            --target;
            if (t.frame < target->end) {
                if (target == row.begin()) return;
                --target;
            }
        }
        if (target == row.end() || target->start < t.playback_start || target->start >= t.playback_end) return;
        animation_clear_selection(row);
        t.seek(target->start);
    }
    t.shortcut_pending = true;
    t.dirty = true;
}

static void gui_layer_type_icon(ImVec2 p, float side, bool animated)
{
    auto* draw = ImGui::GetWindowDrawList();
    const float u = side/16;
    const ImU32 color = animated ? IM_COL32(49,181,255,255) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    if (animated) {
        draw->AddRectFilled(p+ImVec2(0,u),p+ImVec2(side,15*u),color,2*u);
        const ImU32 dark = IM_COL32(24,48,66,255);
        for (int i = 1; i < 16; i+=4) {
            for (int j : {2,12}) {
                draw->AddRectFilled(p+ImVec2(i*u,j*u),p+ImVec2((i+2)*u,(j+2)*u),dark);
            }
        }
        draw->AddTriangleFilled(p+ImVec2(6*u,5*u),p+ImVec2(11*u,8*u),p+ImVec2(6*u,11*u),dark);
    } else {
        draw->AddRect(p+ImVec2(3*u,u),p+ImVec2(15*u,12*u),color,u);
        draw->AddLine(p+ImVec2(u,4*u),p+ImVec2(u,15*u),color);
        draw->AddLine(p+ImVec2(u,15*u),p+ImVec2(13*u,15*u),color);
    }
}

#include "gui_animation_grid.cc"
#include "gui_onion.cc"

static bool canvas_has_animation(const CanvasState* canvas)
{
    for (auto* l = canvas->root_layer; l; l = l->next) {
        if (l->animated()) { return true; }
    }
    const auto* t = canvas->animation;
    if (!t) { return false; }
    if (t->layer >= 0 && canvas->working_layer && t->layer != canvas->working_layer->id) { return true; }
    if (!t->same_controls(AnimationSettings{}) || t->frame || t->edit_cell ||
        t->scroll_x || t->scroll_y || t->length != AnimationSettings{}.length) { return true; }
    // Returning the range to its defaults can still leave undoable changes.
    for (const auto& h : canvas->history) {
        if (h.type == HistoryElement_ANIMATION_RANGE || animation_row_history(h.type)) { return true; }
    }
    return false;
}

struct AnimationDock
{
    bool floating = false;
    bool dragging = false;
    ImVec2 offset;
    ImVec2 position;
    ImVec2 size;
};

static ImRect
gui_animation_dock_rect(const MiltonGui* gui, ImVec2 screen)
{
    float left, right;
    const float height = min(240*gui->scale, screen.y*0.45f);
    const float top = floorf(screen.y-height);
    gui_canvas_side_bounds(gui, screen.x, &left, &right, top);
    return ImRect(left, top, right, screen.y);
}

static bool
gui_begin_animation_panel(const char* title, MiltonGui* gui, AnimationDock& dock, PlatformState* platform)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    const ImRect area = gui_animation_dock_rect(gui,screen);
    const float s = gui->scale;
    const float title_h = ImGui::GetFrameHeight();
    const bool can_dock = area.GetWidth() >= 2*title_h;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse;
    if (!dock.floating && can_dock) {
        ImGui::SetNextWindowPos(area.Min);
        ImGui::SetNextWindowSize(area.GetSize());
        flags |= ImGuiWindowFlags_NoResize;
    } else {
        if (dock.size.x <= 0) {
            dock.size = ImVec2(min(screen.x,720*s),area.GetHeight());
            dock.position = (screen-dock.size)*0.5f;
        }
        // Even when the side columns leave no usable dock, keep the toolbar accessible.
        const float toolbar = gui_toolbar_x(gui,screen.x);
        const float left = gui->toolbar_on_right ? 0.0f : toolbar+s*kToolsPanelWidth;
        const float right = gui->toolbar_on_right ? toolbar : screen.x;
        const ImVec2 available(max(1.0f,right-left),screen.y);
        const ImVec2 minimum = ImMin(available,ImVec2(340*s,190*s));
        dock.size = ImClamp(dock.size,minimum,available);
        dock.position = ImClamp(dock.position,ImVec2(left,0),ImVec2(right,screen.y)-dock.size);
        ImGui::SetNextWindowPos(dock.position);
        ImGui::SetNextWindowSize(dock.size);
        ImGui::SetNextWindowSizeConstraints(minimum,available);
    }
    const bool open = ImGui::Begin(title,&gui->show_animation,flags);
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (dock.floating || !can_dock) { dock.size = window->Size; }
    ImRect bar = window->TitleBarRect();
    bar.Max.x -= title_h; // Leave the close button to ImGui.
    const ImGuiID id = window->GetID("##move_timeline");
    ImGui::KeepAliveID(id);
    bool hovered = false, held = false;
    ImGui::PushClipRect(bar.Min,bar.Max,false);
    ImGui::ButtonBehavior(bar,id,&hovered,&held);
    ImGui::PopClipRect();
    const ImVec2 mouse = ImGui::GetMousePos();
    if (held && ImGui::IsMouseClicked(0)) {
        dock.offset = mouse-window->Pos;
        dock.dragging = false;
    }
    if (held && !dock.dragging && ImGui::IsMouseDragging(0)) {
        dock.dragging = dock.floating = true;
        dock.size = window->Size;
    }
    if (dock.dragging) {
        if (ImGui::IsMousePosValid(&mouse)) { dock.position = mouse-dock.offset; }
        const bool snap = can_dock && mouse.x >= area.Min.x && mouse.x < area.Max.x &&
                          dock.position.y + dock.size.y >= screen.y-24*s;
        if (!ImGui::IsMouseDown(0)) {
            dock.floating = !snap;
            dock.dragging = false;
        } else if (snap) {
            ImDrawList* preview = ImGui::GetForegroundDrawList();
            preview->AddRectFilled(area.Min,area.Max,ImGui::GetColorU32(ImGuiCol_HeaderActive,0.28f));
            preview->AddRect(area.Min,area.Max,ImGui::GetColorU32(ImGuiCol_NavHighlight),0,2.0f);
        }
        if (platform) { platform->force_next_frame = true; }
    }
    if (hovered || held) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll); }
    return open;
}

static float
gui_animation_zoom(float zoom, float slider, float field)
{
    int percent = (int)roundf(zoom*100);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Zoom");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(slider);
    bool changed = ImGui::SliderInt("##animation_zoom",&percent,AnimationTimeline::MinZoomPercent,
                                    AnimationTimeline::MaxZoomPercent,"",ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(field);
    if (ImGui::InputInt("##animation_zoom_percent",&percent,0,0)) { changed = true; }
    ImGui::SameLine();
    ImGui::TextUnformatted("%");
    if (!changed) { return zoom; }
    return clamp(percent,(int)AnimationTimeline::MinZoomPercent,(int)AnimationTimeline::MaxZoomPercent)/100.f;
}

static void milton_commit_animation_range(Milton* milton, int previous);
static void milton_commit_animation_row(Milton* milton, const AnimationRow& previous, bool conversion = false);

static AnimationTimeline& animation_focus_layer(CanvasState* canvas, Layer* layer)
{
    if (!canvas->animation) { canvas->animation = new AnimationTimeline; }
    auto& t = *canvas->animation;
    if (t.layer != layer->id) { animation_clear_selection(t.keys[t.layer]); }
    t.layer = layer->id;
    t.handle = AnimationTimeline::NoDrag;
    t.snap_until = t.animate_until = 0;
    return t;
}

static void animation_copy_artwork(Milton*, Layer*, int source, int target);

static void animation_convert_layer(Milton* milton, Layer* layer)
{
    auto& t = animation_focus_layer(milton->canvas,layer);
    auto& row = t.keys[layer->id];
    AnimationRow previous;
    previous.swap(row);
    layer->flags ^= LayerFlags_ANIMATION;
    if (layer->animated()) {
        bool filled = false;
        for (i64 i=0; i<layer->strokes.count && !filled; ++i) {
            filled = layer->strokes[i]->cel == layer->static_cel;
        }
        row.push_back({t.playback_start,t.playback_end,filled,true,true});
        row.back().cel = layer->static_cel;
    } else {
        int index = animation_block_at(previous,t.frame);
        layer->static_cel = index < 0 ? t.next_cel++ : previous[index].cel;
    }
    milton_commit_animation_row(milton,previous,true);
}

static void
gui_animation_window(Milton* milton, MiltonInput* input, bool reset)
{
    auto& timeline = milton->canvas->animation;
    if (!timeline) { timeline = new AnimationTimeline; }
    AnimationTimeline& t = *timeline;
    static AnimationDock dock;
    MiltonGui* gui = milton->gui;
    if (reset) { dock = {}; }
    Layer* top = milton->canvas->root_layer;
    if (!top) { return; }
    Layer* active_layer = nullptr;
    for (Layer* l = top; l; l = l->next) {
        top = l;
        if (l->id == t.layer) { active_layer = l; }
    }
    if (!active_layer) {
        active_layer = milton->canvas->working_layer;
        animation_focus_layer(milton->canvas,active_layer);
    }

    const float s = gui->scale;
    if (gui_begin_animation_panel(loc_window(TXT_ui_animation),gui,dock,milton->platform)) {
        const int tick = ImGui::GetFrameCount();
        if (tick != t.last_draw+1) { t.playing = false; t.handle = AnimationTimeline::NoDrag; }
        t.last_draw = tick;
        const AnimationSettings before = t;
        const bool was_playing = t.playing;
        int previous = t.frame;
        // The time before a keyboard start may include a long idle wait.
        if (t.playing && !t.shortcut_pending) { t.advance(ImGui::GetIO().DeltaTime); }
        auto& keys = t.keys[t.layer];
        const ImGuiStyle& style = ImGui::GetStyle();
        const float gap = style.ItemSpacing.x;
        const float left = ImGui::GetCursorPosX();
        const float width = ImGui::GetContentRegionAvail().x;
        const float right = left+width;
        auto text_width = [](const char* label) { return ImGui::CalcTextSize(label).x; };
        auto button_width = [&](const char* label) { return text_width(label)+2*style.FramePadding.x; };
        auto next_left = [&](float item_width) {
            const float end = ImGui::GetItemRectMax().x-ImGui::GetWindowPos().x;
            if (end+gap+item_width <= right) { ImGui::SameLine(); }
        };

        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(loc(TXT_ui_animation_frame));
        ImGui::BeginDisabled(!active_layer->animated());
        AnimationRow previous_row;
        bool editing_row = false;
        auto frame_button = [&](const char* label) {
            next_left(button_width(label));
            const bool clicked = ImGui::Button(label);
            if (clicked) {
                previous_row = keys;
                editing_row = true;
            }
            return clicked;
        };
        int source_cel = -1;
        if (frame_button(loc(TXT_ui_animation_add))) { t.insert_frame(false); }
        ImGui::BeginDisabled(t.current_block() < 0);
        if (frame_button(loc(TXT_ui_animation_copy))) { source_cel = t.insert_frame(true); }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!t.can_split());
        if (frame_button(loc(TXT_ui_animation_split))) { source_cel = t.split_frame(false); }
        if (frame_button(loc(TXT_ui_animation_split_blank))) { t.split_frame(true); }
        ImGui::EndDisabled();
        const bool del = active_layer->animated() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)
                      && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false);
        const int current = animation_block_at(keys,t.edit_cell);
        const bool has_selection = animation_selection_count(keys) > 0;
        ImGui::BeginDisabled(!has_selection && current < 0);
        if ((frame_button(loc(TXT_ui_animation_delete)) || del) && t.handle == AnimationTimeline::NoDrag &&
            (has_selection || current >= 0)) {
            if (!editing_row) { previous_row = keys; editing_row = true; }
            t.seek(t.frame);
            t.snap_until = t.animate_until = 0;
            if (has_selection) {
                keys.erase(std::remove_if(keys.begin(),keys.end(),[](const AnimationBlock& b) {
                    return b.selected;
                }),keys.end());
            } else if (current >= 0) { keys.erase(keys.begin()+current); }
        }
        ImGui::EndDisabled();
        if (editing_row) {
            milton_commit_animation_row(milton,previous_row);
            if (source_cel >= 0) {
                animation_copy_artwork(milton,active_layer,source_cel,keys[t.current_block()].cel);
            }
        }
        ImGui::EndDisabled();
        const float field = 54*s;
        const char* new_label = loc(TXT_ui_animation_length);
        next_left(text_width(new_label)+gap+field);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(new_label);
        next_left(field);
        ImGui::SetNextItemWidth(field);
        if (ImGui::InputInt("##new_length",&t.new_length,0,0)) {
            t.new_length = clamp(t.new_length,1,9999);
        }
        ImGui::EndGroup();

        // Center the transport itself. Loop sits outside it and never shifts Play.
        const float edit_end = left+ImGui::GetItemRectSize().x;
        const float play_width = max(84*s,max(button_width(loc(TXT_ui_play)),button_width(loc(TXT_ui_pause))));
        const float controls = button_width(loc(TXT_ui_animation_start))+gap+play_width+gap
                             + button_width(loc(TXT_ui_animation_end));
        const float loop_width = ImGui::GetFrameHeight()+style.ItemInnerSpacing.x+text_width(loc(TXT_ui_loop));
        const float center = left+(width-controls)*0.5f;
        const char* start_label = loc(TXT_ui_animation_start);
        const char* end_label = loc(TXT_ui_animation_end);
        const float fixed = text_width("Zoom")+field+text_width("%")+3*gap;
        const float slider = clamp(width-fixed,48*s,112*s);
        const float zoom_width = fixed+slider;
        const float fps_width = text_width("FPS")+gap+field;
        const float end_width = text_width(end_label)+gap+field+gap+fps_width;
        const float timing = text_width(start_label)+gap+field+gap+end_width;
        const float extra = timing+gap+zoom_width <= width ? gap+zoom_width : 0;
        const float counter_space = text_width("9999/9999")+gap;
        const bool one_line = edit_end+gap+counter_space <= center
                           && center+controls+gap+loop_width+gap <= right-timing-extra && extra > 0;

        // Keep each label with its field, wrapping the right-hand controls as needed.
        auto number = [&](const char* label, const char* id, int& value, int limit, float remaining) {
            const float pair = text_width(label)+gap+field;
            const float start = right-(remaining <= width ? remaining : pair);
            if (ImGui::GetItemRectMax().x-ImGui::GetWindowPos().x+gap <= start) { ImGui::SameLine(start); }
            else { ImGui::SetCursorPosX(max(left,start)); }
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            if (pair <= width) { ImGui::SameLine(); }
            else { ImGui::SetCursorPosX(max(left,right-field)); }
            ImGui::SetNextItemWidth(field);
            if (ImGui::InputInt(id,&value,0,0)) { value = clamp(value,1,limit); }
        };
        int start_frame = t.playback_start+1;
        number(start_label,"##animation_start",start_frame,9999,timing+extra);
        if (start_frame != t.playback_start+1) { t.set_range_start(start_frame-1); }
        int end_frame = t.playback_end;
        number(end_label,"##animation_end",end_frame,9999,end_width+extra);
        if (end_frame != t.playback_end) { t.set_range_end(end_frame); }
        if (before.range_value() != t.range_value()) {
            milton_commit_animation_range(milton,before.range_value());
        }
        number("FPS","##fps",t.fps,240,fps_width+extra);
        if (extra > 0) { ImGui::SameLine(right-zoom_width); }
        else { ImGui::SetCursorPosX(max(left,right-zoom_width)); }
        const float zoom = gui_animation_zoom(t.zoom,slider,field);

        char counter[32];
        snprintf(counter,sizeof(counter),"%d/%d",t.frame+1,t.playback_end);
        const float counter_x = center-gap-text_width(counter);
        if (one_line) { ImGui::SameLine(counter_x); }
        else { ImGui::SetCursorPosX(max(left,counter_x)); }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(counter);
        if (counter_x >= left) { ImGui::SameLine(center); }
        else { ImGui::SetCursorPosX(max(left,center)); }
        if (ImGui::Button(loc(TXT_ui_animation_start))) { t.seek(t.playback_start); }
        ImGui::SameLine();
        if (ImGui::Button(loc(t.playing ? TXT_ui_pause : TXT_ui_play), ImVec2(play_width,0))) {
            t.toggle_playback();
        }
        ImGui::SameLine();
        if (ImGui::Button(loc(TXT_ui_animation_end))) { t.seek(t.playback_end-1); }
        if (max(left,center)+controls+gap+loop_width <= right) { ImGui::SameLine(); }
        else { ImGui::SetCursorPosX(max(left,left+(width-loop_width)*0.5f)); }
        ImGui::Checkbox(loc(TXT_ui_loop), &t.loop);
        const auto drag = t.handle;
        const bool scrolled = gui_animation_grid(t, top, t.shortcut_pending || previous != t.frame || t.playing,zoom,gui_onion_height());
        t.shortcut_pending = false;
        gui_onion_controls(t.onions);
        if (t.handle == AnimationTimeline::NoDrag &&
            (drag == AnimationTimeline::RangeStart || drag == AnimationTimeline::RangeEnd)) {
            milton_commit_animation_range(milton,t.range_at_press);
        } else if (drag != AnimationTimeline::NoDrag && t.handle == AnimationTimeline::NoDrag) {
            milton_commit_animation_row(milton,t.original);
        }
        if (before.layer != t.layer && milton->view) {
            milton_set_working_layer(milton,layer::get_by_id(milton->canvas->root_layer,t.layer));
        }
        t.dirty |= !t.same_controls(before) || (!t.playing && (was_playing || previous != t.frame));
        if (t.take_edit()) { input->flags |= MiltonInputFlags_ANIMATION_CHANGED; }
        if (scrolled || t.playing || previous != t.frame || ImGui::GetTime() < t.animate_until) { milton->platform->force_next_frame = true; }
    }
    ImGui::End();
}
