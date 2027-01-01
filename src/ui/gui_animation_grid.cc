// SPDX-License-Identifier: GPL-3.0-or-later

static void
gui_animation_phantom(ImDrawList* draw, const AnimationTimeline& t, float x, float y,
                      float w, float h, bool fits)
{
    const ImU32 outline = fits ? IM_COL32(255,225,68,255) : IM_COL32(255,88,88,255);
    const ImU32 fill = fits ? IM_COL32(255,205,24,128) : IM_COL32(241,50,50,145);
    float left = x + t.length*w, right = x;
    for (int i = 0; i < (int)t.original.size(); ++i) {
        const auto& b = t.original[i];
        if (!b.selected) { continue; }
        const float start = x+b.start*w, end = x+b.end*w;
        left = min(left,start);
        right = max(right,end);
        const ImVec2 p(start+1,y+3), q(end-1,y+h-3);
        draw->AddRectFilled(p,q,fill,2);
        draw->AddRect(p,q,outline,2,1.5f);
        ImVec2 a(start+w*0.24f,y+h*0.25f), tip(start+w*0.76f,y+h*0.5f), c(a.x,y+h*0.75f);
        if (b.filled) { draw->AddTriangleFilled(a,tip,c,outline); }
        else { draw->AddTriangle(a,tip,c,outline,1.5f); }
    }
    draw->AddRect(ImVec2(left,y+1),ImVec2(right,y+h-1),outline,2,2.0f);
}

static bool
gui_animation_grid(AnimationTimeline& t, Layer* top, bool follow, float requested_zoom = 0, float footer = 0)
{
    const float base_height = ImGui::GetFrameHeight();
    const float base_width = ImGui::GetFontSize() * 1.45f;
    const float names = min(7*base_width, ImGui::GetContentRegionAvail().x * 0.32f);
    const int count = t.length;
    bool scrolled = false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (ImGui::BeginChild("Frames", ImVec2(0, -footer), 0, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        const float left = pos.x + names;
        const float right = pos.x + size.x;
        const float bottom = pos.y + size.y;
        const float y = origin.y + base_height;
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2 mouse = io.MousePos;
        float scroll = ImGui::GetScrollX();
        if (t.restore_scroll) {
            scroll = t.scroll_x*base_width*t.zoom;
            ImGui::SetScrollX(scroll);
            ImGui::SetScrollY(t.scroll_y*base_height);
            t.restore_scroll = false;
            scrolled = true;
        } else {
            t.scroll_y = ImGui::GetScrollY()/base_height;
        }
        // Toolbar zoom keeps a visible playhead fixed, otherwise use the center.
        const float head_offset = (t.frame+1)*base_width*t.zoom-scroll;
        float offset = head_offset >= 0 && head_offset < right-left ? head_offset : (right-left)*0.5f;
        if (ImGui::IsWindowHovered() && !io.MouseDown[0] && (io.MouseWheel || io.MouseWheelH)) {
            scrolled = true;
            if (io.MouseWheelH || io.KeyShift) {
                ImGui::SetScrollX(scroll-(io.MouseWheelH ? io.MouseWheelH : io.MouseWheel)*base_width*4);
            } else if (mouse.x < left) {
                ImGui::SetScrollY(ImGui::GetScrollY()-io.MouseWheel*base_height*3);
            } else {
                offset = mouse.x-left;
                requested_zoom = t.zoom*powf(1.2f,io.MouseWheel);
            }
        }
        if (requested_zoom > 0 && requested_zoom != t.zoom) {
            // ImGui applies SetScrollX next frame. Draw at the new offset now.
            const float zoom = clamp(requested_zoom,t.MinZoomPercent/100.f,t.MaxZoomPercent/100.f);
            scroll = max(0.f,roundf((scroll+offset)*zoom/t.zoom-offset));
            t.zoom = zoom;
            ImGui::SetScrollX(scroll);
            scrolled = true;
        }
        const float w = base_width*t.zoom;
        t.scroll_x = scroll/w;
        const float x = left-scroll+w; // One shaded cell before frame 1.
        const bool ruler = mouse.y >= pos.y && mouse.y < pos.y+base_height;
        // The ruler snaps to boundaries. Inside a layer, the whole cell selects its frame.
        const int hit = clamp((int)((mouse.x-x)/w + (ruler ? 0.5f : 0.0f)), 0, count-1);
        const ImU32 line = ImGui::GetColorU32(ImGuiCol_Border);
        const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
        const ImU32 accent = IM_COL32(245, 92, 49, 255);
        int rows = 0;
        for (Layer* l = top; l; l = l->prev) { ++rows; }
        ImGui::InvisibleButton("##grid", ImVec2(names + (count+1)*w, max((rows+1.5f)*base_height, size.y - ImGui::GetStyle().ScrollbarSize)));
        const bool clicked = ImGui::IsItemActivated();
        if (ImGui::IsItemDeactivated()) { t.dirty = true; }
        const bool active = ImGui::IsItemActive();
        const float radius = base_height*0.47f;
        const float start_x = x+t.playback_start*w;
        const float end_x = x+t.playback_end*w;
        const bool on_ruler = ruler && mouse.x >= left && ImGui::IsItemHovered();
        const bool on_start = on_ruler && mouse.x >= start_x-radius && mouse.x <= start_x;
        const bool on_end = on_ruler && mouse.x >= end_x && mouse.x <= end_x+radius;
        const double now = ImGui::GetTime();
        bool show_phantom = false, fits = false;
        if (clicked) {
            t.snap_until = t.animate_until = 0;
            t.handle = AnimationTimeline::NoDrag;
            t.range_on_release = t.toggle_on_release = t.collapse_on_release = false;
            if (on_start || on_end) {
                t.handle = on_start ? AnimationTimeline::RangeStart : AnimationTimeline::RangeEnd;
                t.range_at_press = t.range_value();
                t.press = on_start ? t.playback_start : t.playback_end;
                t.press_x = mouse.x;
            } else if (ruler) { animation_clear_selection(t.keys[t.layer]); }
        }
        if (t.handle == AnimationTimeline::RangeStart || t.handle == AnimationTimeline::RangeEnd) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (active || ImGui::IsItemDeactivated()) {
                const int boundary = t.press+(int)roundf((mouse.x-t.press_x)/w);
                if (t.handle == AnimationTimeline::RangeStart) {
                    t.set_range_start(boundary);
                } else { t.set_range_end(boundary); }
            }
            if (!active) { t.handle = AnimationTimeline::NoDrag; }
        } else if (t.handle != AnimationTimeline::NoDrag) {
            if (active || ImGui::IsItemDeactivated()) {
                int delta = (int)roundf((mouse.x-t.press_x)/w);
                const bool dragging = delta || ImGui::IsMouseDragging(0) || t.held_preview;
                if (dragging && (t.toggle_on_release || t.range_on_release) && !t.original[t.source].selected) {
                    animation_select(t.original,t.source,false,false);
                }
                if (dragging) { t.range_on_release = t.toggle_on_release = t.collapse_on_release = false; }
                const bool ctrl = ImGui::GetIO().KeyCtrl, shift = ImGui::GetIO().KeyShift;
                const bool push = (t.handle == AnimationTimeline::Start && !shift && !ctrl)
                               || (t.handle == AnimationTimeline::End && (!shift || ctrl))
                               || (t.handle == AnimationTimeline::Body && ctrl);
                const int bounded = push ? max(delta,-t.press) : clamp(delta, -t.press, count-1-t.press);
                fits = t.drag(bounded,ctrl,shift) && bounded == delta;
                const bool moving = t.handle == AnimationTimeline::Body || t.handle == AnimationTimeline::Group
                                 || (t.handle == AnimationTimeline::End && ctrl);
                show_phantom = active && moving && dragging;
                t.update_motion(now,moving,active,(mouse.x-t.press_x)/w);
                t.held_preview = show_phantom;
                if (!active && (t.range_on_release || t.toggle_on_release || t.collapse_on_release)) {
                    animation_select(t.keys[t.layer], t.source, t.toggle_on_release, t.range_on_release);
                }
                ImGui::SetMouseCursor(moving ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_ResizeEW);
            }
            if (!active) { t.handle = AnimationTimeline::NoDrag; }
        } else if (active && mouse.x >= left) {
            t.seek(hit);
            if (!ruler) { t.edit_cell = hit; }
        } else if (on_start || on_end) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW); }
        if (follow && !scrolled && !ImGui::IsItemActive()) {
            const float head = x + t.frame*w;
            if (head < left || head+w > right-ImGui::GetStyle().ScrollbarSize) {
                ImGui::SetScrollX(max(0.f, (t.frame+1)*w - (right-left)*0.35f));
            }
        }

        float phantom_offset = mouse.x-t.press_x;
        if (now < t.snap_until) {
            // The phantom and its bounding box travel together until the solid keys take over.
            show_phantom = fits = true;
            phantom_offset = (t.motion[t.source].sample(now).x-t.original[t.source].start)*w;
        }
        const bool hover = !show_phantom && t.handle == AnimationTimeline::NoDrag && ImGui::IsItemHovered();
        int row = 0;
        float row_top = y;
        const int expanded = t.layer;
        std::vector<ImVec2> static_rows;
        for (Layer* l = top; l; l = l->prev, ++row) {
            const float h = l->id == expanded ? 1.5f*base_height : base_height;
            const float a = row_top;
            row_top += h;
            if (row_top <= pos.y+base_height || a >= bottom) { continue; }
            const bool over = hover && mouse.y >= max(a, pos.y+base_height) && mouse.y < row_top;
            if (over && clicked) {
                if (t.layer != l->id) { animation_clear_selection(t.keys[t.layer]); }
                t.layer = l->id;
                if (mouse.x < left || animation_block_at(t.keys[t.layer],hit) < 0) {
                    animation_clear_selection(t.keys[t.layer]);
                }
            }
            const bool selected = t.layer == l->id;
            if (selected || over || row%2) {
                draw->AddRectFilled(ImVec2(pos.x,a), ImVec2(right,a+h),
                    ImGui::GetColorU32(selected ? ImGuiCol_Header : ImGuiCol_Text, selected ? 0.85f : over ? 0.10f : 0.035f));
            }
            draw->PushClipRect(ImVec2(pos.x,a), ImVec2(left-3,a+h), true);
            draw->AddText(ImVec2(pos.x+6,a+(h-ImGui::GetFontSize())*0.5f), ink, l->name);
            draw->PopClipRect();
            if (!l->animated()) {
                static_rows.emplace_back(a,a+h);
                draw->AddLine(ImVec2(pos.x,a+h),ImVec2(right,a+h),line);
                continue;
            }
            draw->PushClipRect(ImVec2(left,a), ImVec2(right,a+h), true);
            if (over && mouse.x >= left && mouse.x < x+count*w) {
                draw->AddRectFilled(ImVec2(x+hit*w,a), ImVec2(x+(hit+1)*w,a+h), ImGui::GetColorU32(ImGuiCol_HeaderHovered));
            }
            if (selected && !show_phantom) {
                draw->AddRectFilled(ImVec2(x+t.edit_cell*w,a), ImVec2(x+(t.edit_cell+1)*w,a+h), ImGui::GetColorU32(ImGuiCol_HeaderActive));
            }
            AnimationRow& blocks = t.keys[l->id];
            const bool ctrl = ImGui::GetIO().KeyCtrl, shift = ImGui::GetIO().KeyShift;
            if (clicked && over && mouse.x >= left) {
                int index = animation_block_at(blocks, hit);
                if (index >= 0) {
                    if (shift) { t.range_on_release = true; t.toggle_on_release = ctrl; }
                    else if (ctrl) { t.toggle_on_release = true; }
                    else if (blocks[index].selected) { t.collapse_on_release = true; }
                    else { animation_select(blocks,index,false,false); }
                }
            }
            const int n = animation_selection_count(blocks);
            float box_left = x+count*w, box_right = x, box_y = a;
            const bool animating = selected && now < t.animate_until && t.motion.size() == blocks.size();
            if (animating) {
                draw->PopClipRect();
                draw->PushClipRect(ImVec2(left,a),ImVec2(right,a+h*1.3f),true);
            }
            for (int i = 0; i < (int)blocks.size(); ++i) {
                const AnimationBlock& block = blocks[i];
                if (selected && show_phantom && block.selected) { continue; }
                ImVec2 visual((float)block.start,0);
                if (animating && block.drag_index >= 0) { visual = t.motion[block.drag_index].sample(now); }
                const float top = a+visual.y*h;
                const float start = x+visual.x*w, end = start+(block.end-block.start)*w;
                const bool inside = over && mouse.x >= max(left,start) && mouse.x < end;
                if (inside && (!active || clicked)) {
                    const int duration = block.end-block.start;
                    const float edge = duration >= 3 ? w : duration*w*0.24f;
                    auto part = mouse.x < start+edge ? AnimationTimeline::Start :
                                mouse.x >= end-edge ? AnimationTimeline::End : AnimationTimeline::Body;
                    if (block.selected && n > 1) { part = AnimationTimeline::Group; }
                    ImGui::SetMouseCursor(part == AnimationTimeline::Body || part == AnimationTimeline::Group
                                          || (ctrl && part == AnimationTimeline::End)
                                          ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_ResizeEW);
                    if (clicked) {
                        t.begin_motion(blocks);
                        t.original = blocks;
                        t.original_length = t.length;
                        t.source = i;
                        t.handle = part;
                        t.press = hit;
                        t.press_x = mouse.x;
                    }
                }
                const bool chosen = block.selected || (!n && selected && t.edit_cell >= block.start && t.edit_cell < block.end);
                ImVec2 p0(start+1,top+2), p1(end-1,top+h-2);
                if (block.selected) {
                    box_y = top;
                    box_left = min(box_left,start);
                    box_right = max(box_right,end);
                    draw->AddRectFilled(p0,p1,IM_COL32(40,155,245,145),2);
                }
                draw->AddRectFilled(p0,p1,ImGui::GetColorU32(ImGuiCol_Text, inside ? 0.29f : 0.16f), 2);
                draw->AddRect(p0,p1,chosen ? accent : ImGui::GetColorU32(ImGuiCol_Text,0.6f), 2);
                draw->AddLine(ImVec2(start+2,top+3), ImVec2(start+2,top+h-3), ink, 2);
                draw->AddLine(ImVec2(end-3,top+h*0.3f), ImVec2(end-3,top+h*0.7f), ink);
                float u = start+0.24f*w;
                ImVec2 p(u,top+h*0.2f), q(u+w*0.52f,top+h*0.5f), r(u,top+h*0.8f);
                if (block.filled) { draw->AddTriangleFilled(p,q,r,ink); }
                else { draw->AddTriangle(p,q,r,ink,1.5f); }
            }
            if (n > 1 && box_right > box_left) {
                draw->AddRect(ImVec2(box_left,box_y+1), ImVec2(box_right,box_y+h-1), IM_COL32(100,205,255,255), 2, 2.0f);
            }
            if (selected && show_phantom) {
                gui_animation_phantom(draw,t,x+phantom_offset,a,w,h,fits);
            }
            draw->PopClipRect();
            draw->AddLine(ImVec2(pos.x,a+h), ImVec2(right,a+h), line);
        }

        draw->AddRectFilled(pos, ImVec2(right,pos.y+base_height), ImGui::GetColorU32(ImGuiCol_TitleBgActive));
        draw->PushClipRect(ImVec2(left,pos.y), ImVec2(right,bottom), true);
        const int first_visible = max(0, (int)((left-x)/w));
        const int last_visible = min(count, (int)((right-x)/w)+1);
        const float head = x + t.frame*w;
        const float half = 0.42f*min(w,base_width);
        for (int i = first_visible; i <= last_visible; ++i) {
            const float u = x + i*w;
            if (u+w < left || u > right) { continue; }
            const bool major = i == 0 || (i+1)%5 == 0;
            draw->AddLine(ImVec2(u,pos.y), ImVec2(u,bottom), ImGui::GetColorU32(ImGuiCol_Text, major ? 0.24f : 0.09f));
            if (major && i < count) {
                char label[12];
                snprintf(label, sizeof(label), "%d", i+1);
                float label_x = u+2;
                if (i == t.frame) { label_x += half; }
                if (i < t.frame) { label_x = min(label_x, head-half-2-ImGui::CalcTextSize(label).x); }
                draw->AddText(ImVec2(label_x,pos.y+ImGui::GetStyle().FramePadding.y), ink, label);
            }
        }
        draw->PushClipRect(ImVec2(left,pos.y+base_height),ImVec2(right,bottom),true);
        for (auto band : static_rows) {
            const float u = max(left,x);
            draw->AddRectFilled(ImVec2(left,band.x),ImVec2(right,band.y-1),
                                ImGui::GetColorU32(ImGuiCol_WindowBg) | IM_COL32_A_MASK);
            draw->AddRectFilled(ImVec2(u,band.x+2),ImVec2(right,band.y-2),
                                ImGui::GetColorU32(ImGuiCol_Text,0.10f),2);
            draw->AddText(ImVec2(u+6,(band.x+band.y-ImGui::GetFontSize())*0.5f),
                          ImGui::GetColorU32(ImGuiCol_Text,0.65f),loc(TXT_static_row));
        }
        draw->PopClipRect();
        const ImU32 shade = IM_COL32(0,0,0,104);
        const float start = x+t.playback_start*w;
        if (start > left) { draw->AddRectFilled(ImVec2(left,pos.y),ImVec2(start,bottom),shade); }
        const float end = x+t.playback_end*w;
        if (end < right) { draw->AddRectFilled(ImVec2(max(left,end),pos.y),ImVec2(right,bottom),shade); }
        const ImU32 blue = IM_COL32(0,171,255,255);
        const float bold = max(4.0f,base_height*0.22f);
        auto range_handle = [&](float u, float angle) {
            const ImVec2 center(u,pos.y+base_height*0.5f);
            draw->AddLine(ImVec2(u,pos.y+1),ImVec2(u,bottom),blue,bold);
            draw->PathArcTo(center,radius,angle,angle+IM_PI,20);
            draw->PathFillConvex(blue);
        };
        range_handle(start,IM_PI*0.5f);
        range_handle(end,-IM_PI*0.5f);
        draw->AddLine(ImVec2(left,pos.y), ImVec2(left,bottom), line);
        if (head >= left && head <= right) {
            // Share the boundary without covering the draggable blue half-circle.
            if (head == start) { draw->PushClipRect(ImVec2(head,pos.y),ImVec2(right,bottom),true); }
            const float top = pos.y+base_height*0.06f;
            const float shoulder = pos.y+base_height*0.65f;
            const float tip = pos.y+base_height;
            const ImVec2 cap[] = {
                {head-half,top}, {head+half,top}, {head+half,shoulder},
                {head,tip}, {head-half,shoulder}
            };
            draw->AddConvexPolyFilled(cap, IM_ARRAYSIZE(cap), accent);
            if (head == start) { draw->PopClipRect(); }
            draw->AddLine(ImVec2(head,tip-1), ImVec2(head,bottom), accent, 2);
        }
        draw->PopClipRect();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    return scrolled;
}
