// Portions from upstream src/gui.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

color_button_as_rect(const ColorButton* button)
{
    Rect rect = {};
    rect.left = button->x;
    rect.right = button->x + button->w;
    rect.top = button->y;
    rect.bottom = button->y + button->h;
    return rect;
}

static void
picker_update_points(ColorPicker* picker, float angle)
{
    picker->data.hsv.h = radians_to_degrees(angle);
    if ( picker->fixed_triangle ) { angle = 0; }
    // Update the triangle
    float radius = 0.9f * (picker->wheel_radius - picker->wheel_half_width);
    v2f center = v2l_to_v2f(VEC2L(picker->center));
    {
        v2f point = polar_to_cartesian(-angle, radius);
        point = point + center;
        picker->data.c = point;
    }
    {
        v2f point = polar_to_cartesian(-angle + 2 * kPi / 3.0f, radius);
        point = point + center;
        picker->data.b = point;
    }
    {
        v2f point = polar_to_cartesian(-angle + 4 * kPi / 3.0f, radius);
        point = point + center;
        picker->data.a = point;
    }
}


void
picker_set_fixed_triangle(ColorPicker* picker, int fixed)
{
    if ( picker->fixed_triangle != fixed ) {
        picker->fixed_triangle = fixed;
        picker_update_points(picker, picker->data.hsv.h * kPi / 180.0f);
    }
}

static void
picker_update_wheel(ColorPicker* picker, v2f polar_point)
{
    float angle = picker_wheel_get_angle(picker, polar_point);
    picker_update_points(picker, angle);
}

static b32
picker_hits_triangle(ColorPicker* picker, v2f fpoint)
{
    b32 result = is_inside_triangle(fpoint, picker->data.a, picker->data.b, picker->data.c);
    return result;
}

static void
picker_deactivate(ColorPicker* picker)
{
    picker->flags = ColorPickerFlags_NOTHING;
}

static Rect
picker_color_buttons_bounds(const ColorPicker* picker)
{
    Rect bounds = {};
    bounds.right = INT_MIN;
    bounds.left = INT_MAX;
    bounds.top = INT_MAX;
    bounds.bottom = INT_MIN;
    const ColorButton* button = picker->color_buttons;
    while ( button ) {
        bounds = rect_union(bounds, color_button_as_rect(button));
        button = button->next;
    }
    return bounds;
}

b32
gui_picker_shown(MiltonGui* gui)
{
    return gui->visible && !gui->picker_collapsed;
}

b32
gui_point_hovers(MiltonGui* gui, v2i point)
{
    if ( gui->hud_visible ) { return true; }  // The HUD takes all pointer input while it is up.
    return gui_picker_shown(gui) && is_inside_rect(get_bounds_for_picker_and_colors(&gui->picker), point);
}

void
gui_hud_picker_open(MiltonGui* gui, v2i point, v2i screen_size)
{
    i32 r = min((i32)(gui->scale * 110), min(screen_size.w, screen_size.h) / 2);
    if ( r < 8 ) { return; }
    ColorPicker* hud = &gui->hud;
    hud->bounds_radius_px = r;
    hud->wheel_half_width = r * 0.15f;
    hud->wheel_radius = r - r*0.0625f - hud->wheel_half_width;
    // Always centred on the cursor; near an edge the off-screen part is simply clipped.
    hud->center = point;
    hud->bounds = Rect{};
    hud->bounds.left = hud->center.x - r;
    hud->bounds.right = hud->center.x + r;
    hud->bounds.top = hud->center.y - r;
    hud->bounds.bottom = hud->center.y + r;
    hud->panel_left = hud->panel_right = 0;
    hud->color_buttons = NULL;
    hud->flags = ColorPickerFlags_NOTHING;
    hud->fixed_triangle = gui->picker.fixed_triangle;
    hud->data.hsv = gui->picker.data.hsv;
    picker_update_points(hud, hud->data.hsv.h * kPi / 180.0f);
    gui->hud_visible = true;
}

void
gui_hud_picker_close(MiltonGui* gui)
{
    gui->hud_visible = false;
    gui->hud.flags = ColorPickerFlags_NOTHING;
}

void
gui_picker_from_rgb(ColorPicker* picker, v3f rgb)
{
    v3f hsv = rgb_to_hsv(rgb);
    picker->data.hsv = hsv;
    float angle = hsv.h * 2*kPi;
    picker_update_points(picker, angle);
}

static void
update_button_bounds(ColorPicker* picker, f32 ui_scale)
{
    const bool has_panel = picker->panel_right > picker->panel_left;
    const i32 left = has_panel ? picker->panel_left : picker->bounds.left;
    i32 width = (has_panel ? picker->panel_right : picker->bounds.right) - left;
    i32 spacing = clamp((i32)(2 * ui_scale), 0, width / (2 * PICKER_HISTORY_COUNT));
    i32 button_size = (width - (PICKER_HISTORY_COUNT - 1) * spacing) / PICKER_HISTORY_COUNT;
    i32 row_width = PICKER_HISTORY_COUNT * button_size + (PICKER_HISTORY_COUNT - 1) * spacing;
    i32 current_x = left + (width - row_width) / 2;

    for ( ColorButton* cur_button = picker->color_buttons;
          cur_button != NULL;
          cur_button = cur_button->next ) {
        cur_button->x = current_x;
        cur_button->y = picker->bounds.bottom + picker->controls_height + spacing;
        cur_button->w = button_size;
        cur_button->h = button_size;

        current_x += spacing + button_size;
    }
}

static b32
picker_hit_history_buttons(ColorPicker* picker, f32 ui_scale, v2i point)
{
    b32 hits = false;
    ColorButton* first = picker->color_buttons;
    ColorButton* button = first;
    ColorButton* prev = NULL;
    while ( button ) {
        if ( button->rgba.a != 0 &&
             is_inside_rect(color_button_as_rect(button), point) ) {
            hits = true;

            gui_picker_from_rgb(picker, button->rgba.rgb);

            if ( prev ) {
                prev->next = button->next;
            }
            if ( button != picker->color_buttons ) {
                button->next = picker->color_buttons;
            }
            picker->color_buttons = button;

            update_button_bounds(picker, ui_scale);
            break;
        }
        prev = button;
        button = button->next;
    }
    return hits;
}

static ColorPickResult
picker_update(ColorPicker* picker, v2i point)
{
    ColorPickResult result = ColorPickResult_NOTHING;
    v2f fpoint = v2i_to_v2f(point);
    if ( picker->flags == ColorPickerFlags_NOTHING ) {
        if ( picker_hits_wheel(picker, fpoint) ) {
            picker->flags |= ColorPickerFlags_WHEEL_ACTIVE;
        }
        else if ( picker_hits_triangle(picker, fpoint) ) {
            picker->flags |= ColorPickerFlags_TRIANGLE_ACTIVE;
        }
    }
    if (( picker->flags & ColorPickerFlags_WHEEL_ACTIVE )) {
        if (!(picker->flags & ColorPickerFlags_TRIANGLE_ACTIVE))
        {
            picker_update_wheel(picker, fpoint);
            result = ColorPickResult_CHANGE_COLOR;
        }
    }
    if (( picker->flags & ColorPickerFlags_TRIANGLE_ACTIVE )) {
        PickerData& d = picker->data;  // Just shortening the identifier.

        // We don't want the chooser to "stick" if it goes outside the triangle
        // (i.e. picking black should be easy)
        f32 abp = orientation(d.a, d.b, fpoint);
        f32 bcp = orientation(d.b, d.c, fpoint);
        f32 cap = orientation(d.c, d.a, fpoint);
        int insideness = (abp < 0.0f) + (bcp < 0.0f) + (cap < 0.0f);

        // inside the triangle
        if ( insideness == 3 ) {
            float inv_area = 1.0f / orientation(d.a, d.b, d.c);
            d.hsv.v = 1.0f - (cap * inv_area);

            d.hsv.s = abp * inv_area / d.hsv.v;
            d.hsv.s = abp  / (orientation(d.a, d.b, d.c) - cap);
            d.hsv.s = 1 - (bcp * inv_area) / d.hsv.v;
        }
        // near a corner
        else if ( insideness < 2 ) {
            if (abp < 0.0f) {
                d.hsv.s = 1.0f;
                d.hsv.v = 1.0f;
            }
            else if (bcp < 0.0f) {
                d.hsv.s = 0.0f;
                d.hsv.v = 1.0f;
            }
            else {
                d.hsv.s = 0.5f;
                d.hsv.v = 0.0f;
            }
        }
        // near an edge
        else {
#define GET_T(A, B, C)                            \
    v2f perp = perpendicular(fpoint - C); \
    f32 t = DOT(C - A, perp) / DOT(B - A, perp);
            if (abp >= 0.0f) {
                GET_T(d.b, d.a, d.c)
                d.hsv.s = 0.0f;
                d.hsv.v = t;
            }
            else if (bcp >= 0.0f) {
                GET_T(d.b, d.c, d.a)
                d.hsv.s = 1.0f;
                d.hsv.v = t;
            }
            else {
                GET_T(d.a, d.c, d.b)
                d.hsv.s = t;
                d.hsv.v = 1.0f;
            }
        }
#undef GET_T
        result = ColorPickResult_CHANGE_COLOR;
    }

    return result;
}


b32
picker_hits_wheel(ColorPicker* picker, v2f point)
{
    v2f center = v2i_to_v2f(picker->center);
    v2f arrow = point - center;
    float dist = magnitude(arrow);

    b32 hits = (dist <= picker->wheel_radius + picker->wheel_half_width ) &&
               (dist >= picker->wheel_radius - picker->wheel_half_width );

    return hits;
}

b32
picker_hits_canvas_swatch(ColorPicker* picker, v2f point)
{
    // Matches the swatch drawn at (-0.80, 0.80), radius 0.17, in picker.f.glsl.
    float r = (float)picker->bounds_radius_px;
    v2f center = v2i_to_v2f(picker->center) + v2f{ -0.80f * r, 0.80f * r };
    return magnitude(point - center) <= 0.17f * r;
}

float
picker_wheel_get_angle(ColorPicker* picker, v2f point)
{
    v2f direction = point - v2i_to_v2f(picker->center);
    f32 angle = atan2f(direction.y, -direction.x) + kPi;
    return angle;
}

void
picker_init(ColorPicker* picker)
{
    v2f fpoint = {
        (f32)picker->center.x + (int)(picker->wheel_radius),
        (f32)picker->center.y
    };
    picker_update_wheel(picker, fpoint);
    picker->data.hsv = v3f{ 0, 1, 0 };
}

Rect
picker_get_bounds(ColorPicker* picker)
{
    Rect picker_rect;
    {
        picker_rect.left   = picker->center.x - picker->bounds_radius_px;
        picker_rect.right  = picker->center.x + picker->bounds_radius_px;
        picker_rect.bottom = picker->center.y + picker->bounds_radius_px;
        picker_rect.top    = picker->center.y - picker->bounds_radius_px;
    }
    mlt_assert (picker_rect.left >= 0);
    mlt_assert (picker_rect.top >= 0);

    return picker_rect;
}

void
exporter_init(Exporter* exporter)
{
    *exporter = Exporter{};
}

b32
exporter_input(Exporter* exporter, MiltonInput const* input)
{
    b32 changed = false;
    if ( input->input_count > 0 ) {
        changed = true;
        v2i point = VEC2I(input->points[input->input_count - 1]);
        if ( exporter->state == ExporterState_EMPTY ||
             exporter->state == ExporterState_SELECTED ) {
            exporter->resolution = {};
            exporter->pivot = point;
            exporter->needle = point;
            exporter->state = ExporterState_GROWING_RECT;
        }
        else if ( exporter->state == ExporterState_GROWING_RECT ) {
            exporter->needle = point;
        }
    }
    if ( (input->flags & MiltonInputFlags_END_STROKE) && exporter->state != ExporterState_EMPTY ) {
        exporter->state = ExporterState_SELECTED;
        changed = true;
    }
    return changed;
}

void
gui_imgui_set_ungrabbed(MiltonGui* gui)
{
    gui->flags &= ~MiltonGuiFlags_SHOWING_PREVIEW;
}

Rect
get_bounds_for_picker_and_colors(ColorPicker* picker)
{
    Rect result = rect_union(picker_get_bounds(picker), picker_color_buttons_bounds(picker));
    if ( picker->panel_right > picker->panel_left ) {
        result.left = min(result.left, picker->panel_left);
        result.right = max(result.right, picker->panel_right);
    }
    return result;
}

static b32
picker_is_active(ColorPicker* picker)
{
    b32 active = (picker->flags & ColorPickerFlags_TRIANGLE_ACTIVE) ||
            (picker->flags & ColorPickerFlags_WHEEL_ACTIVE);
    return active;
}

v3f
picker_hsv_from_point(ColorPicker* picker, v2f point)
{
    float area = orientation(picker->data.a, picker->data.b, picker->data.c);
    v3f hsv = {};
    if ( area != 0 ) {
        float inv_area = 1.0f / area;
        float v = 1 - (orientation(point, picker->data.c, picker->data.a) * inv_area);
        float s = orientation(picker->data.b, point, picker->data.a) * inv_area / v;

        hsv = v3f
        {
            picker->data.hsv.h,
            s,
            v,
        };
    }
    return hsv;
}

v3f
gui_get_picker_rgb(MiltonGui* gui)
{
    v3f rgb = hsv_to_rgb(gui->picker.data.hsv);
    return rgb;
}

// Returns true if the Picker consumed input. False if the GUI wasn't affected
b32
gui_consume_input(MiltonGui* gui, MiltonInput const* input)
{
    b32 accepts = false;
    v2i point = VEC2I(input->points[0]);
    if ( gui->hud_visible || gui->hud_owns_input ) {
        gui->hud_owns_input = true;
        gui->owns_user_input = true;
        if ( gui->hud_visible && input->input_count > 0
             && picker_update(&gui->hud, VEC2I(input->points[input->input_count - 1])) == ColorPickResult_CHANGE_COLOR ) {
            gui->picker.data.hsv = gui->hud.data.hsv;
            picker_update_points(&gui->picker, gui->picker.data.hsv.h * kPi / 180.0f);
        }
        return true;
    }
    if ( gui_picker_shown(gui) ) {
        accepts = gui_point_hovers(gui, point);
        if ( !picker_is_active(&gui->picker) &&
             !gui->did_hit_button &&
             picker_hits_canvas_swatch(&gui->picker, v2i_to_v2f(point)) ) {
            accepts = true;
            gui->did_hit_button = true;
            gui->owns_user_input = true;
        }
        if ( !picker_is_active(&gui->picker) &&
             !gui->did_hit_button &&
             picker_hit_history_buttons(&gui->picker, gui->scale, point) ) {
            accepts = true;
            gui->did_hit_button = true;
            gui->owns_user_input = true;
        }
        if ( accepts ) {
            gui->owns_user_input = true;
            picker_update(&gui->picker, point);
        }
    }
    return accepts;
}

// The wheel and history use Milton's sampled pointer input. The title and HSV controls use ImGui.
static bool
gui_picker_pointer_passthrough(MiltonGui* gui, v2i point)
{
    if ( !gui_picker_shown(gui) || gui->hud_visible ) { return false; }
    if ( picker_is_active(&gui->picker) ) { return true; }
    ImGuiWindow* window = ImGui::FindWindowByName("###color_picker");
    if ( !window || GImGui->HoveredWindow != window ) { return false; }
    if ( GImGui->ActiveId != 0 && GImGui->ActiveId != window->MoveId ) { return false; }

    const ColorPicker& picker = gui->picker;
    return gui_point_hovers(gui, point)
           && (point.y < picker.bounds.bottom || point.y >= picker.bounds.bottom + picker.controls_height);
}

b32
gui_background_picker_press(MiltonGui* gui, v2i point, b32 can_open)
{
    // Runs at event time: a quick click's points can be dropped before gui_consume_input sees them.
    ImGuiContext& g = *GImGui;
    if ( !gui || gui->hud_visible || !gui_picker_shown(gui) || !gui_point_hovers(gui, point) ) { return false; }
    if ( g.OpenPopupStack.Size > 0 ) {
        // ImGui would otherwise spend the whole press closing the popup.
        const ImGuiPopupData& top = g.OpenPopupStack.back();
        if ( top.PopupId != gui->background_picker_popup_id ) { return false; }
        if ( top.Window && top.Window->Rect().Contains(ImVec2((f32)point.x, (f32)point.y)) ) { return false; }
        ImGui::ClosePopupToLevel(g.OpenPopupStack.Size - 1, false);
        return true;
    }
    if ( can_open && !picker_is_active(&gui->picker)
         && picker_hits_canvas_swatch(&gui->picker, v2i_to_v2f(point)) ) {
        gui->background_picker_requested = true;
    }
    return false;
}

void
gui_toggle_menu_visibility(MiltonGui* gui)
{
    gui->menu_visible = !gui->menu_visible;
}

void
gui_toggle_help(MiltonGui* gui)
{
    gui->show_help_widget = !gui->show_help_widget;
}

void
gui_init(Arena* root_arena, MiltonGui* gui, f32 ui_scale)
{
    gui->scale = ui_scale;
    gui->perspective_dragging = -1;
    gui->perspective_dragging_fixture = false;
    gui->pending_background_color = {};
    gui->background_picker_source = BackgroundPickerSource_NONE;
    gui->background_picker_active = false;
    gui->panes[GuiPane_TOOL_OPTIONS].side = GuiDock_TOOLBAR;
    gui->panes[GuiPane_PERSPECTIVE].side = GuiDock_TOOLBAR;
    gui->membrane_tension = 0;
    gui->membrane_outside_pressure = 10;
    gui->membrane_step = 1;
    gui->membrane_smoothness = 50;
    gui->panel_width = ui_scale*240;
    gui->picker_size = 0;
    gui->bookmarks_height = 0;
    gui->panel_screen_w = (i32)gui->panel_width;
    gui->picker.data.hsv = v3f{ 0.0f, 1.0f, 0.7f };
    // The pixels buffer is not used for rendering. Size it for the largest panel.
    i32 max_radius = (i32)(ui_scale*GUI_PANEL_MAX_WIDTH/2);
    gui->picker.pixels = arena_alloc_array(root_arena, (4 * max_radius * max_radius), u32);
    gui->visible = true;
    gui->picker.color_buttons = arena_alloc_elem(root_arena, ColorButton);
    gui->original_settings = arena_alloc_elem(root_arena, MiltonSettings);

    auto* cur_button = gui->picker.color_buttons;
    for ( int i = 1; i < PICKER_HISTORY_COUNT; ++i ) {
        cur_button->next = arena_alloc_elem(root_arena, ColorButton);
        cur_button = cur_button->next;
    }
    gui_anchor_picker_top_right(gui, gui->panel_screen_w);
    picker_init(&gui->picker);

    gui->preview_pos      = v2i{-1, -1};
    gui->preview_pos_prev = v2i{-1, -1};


    exporter_init(&gui->exporter);
}

// Lays out the picker (and its color buttons) so that it spans the panel width at its current position.
void
gui_anchor_picker_top_right(MiltonGui* gui, i32 screen_width)
{
    ColorPicker* picker = &gui->picker;
    f32 ui_scale = gui->scale;

    gui->panel_screen_w = screen_width;
    gui->panel_width = gui_panel_width_limit(gui, (f32)screen_width);

    i32 half = (i32)(gui->panel_width / 2);
    if ( half > screen_width/2 ) { half = screen_width/2; }
    i32 r = half;
    if ( gui->picker_size > 0 ) { r = min(r, (i32)(gui->picker_size / 2)); }
    if ( gui->picker_max_size > 0 ) { r = min(r, (i32)(gui->picker_max_size / 2)); }
    r = clamp(r, min(half, gui_picker_min_radius(ui_scale)), half);
    // Sit flush under the menu bar and the picker's title bar so the canvas doesn't show through.
    const GuiPanePlacement& placement = gui->panes[GuiPane_COLOR];
    const i32 menu_top = gui_menu_bar_height(ui_scale);
    const i32 title_h = gui_panel_title_height(ui_scale);
    gui->picker_title_y = placement.side == GuiDock_FLOATING ? max(menu_top, (i32)placement.position.y)
        : (i32)ceilf(gui_dock_contents_top(gui, gui_dock_column(gui, placement.side), (f32)menu_top));
    const i32 top = gui->picker_title_y + title_h;
    const f32 left = placement.side == GuiDock_FLOATING
                     ? clamp(placement.position.x, 0.0f, (f32)(screen_width - 2*half))
                     : gui_dock_pane_x(gui, placement.side, (f32)screen_width, (f32)(2*half));
    picker->panel_left = (i32)left;
    picker->panel_right = picker->panel_left + 2*half;
    v2i new_center = { picker->panel_left + half, r + top };

    picker->bounds_radius_px = r;
    picker->wheel_half_width = r * 0.15f;
    picker->wheel_radius = r - r*0.0625f - picker->wheel_half_width;
    picker->center = new_center;
    picker->bounds.left   = new_center.x - r;
    picker->bounds.right  = new_center.x + r;
    picker->bounds.top    = new_center.y - r;
    picker->bounds.bottom = new_center.y + r;

    // The triangle follows the wheel and the new size.
    picker_update_points(picker, picker->data.hsv.h * kPi / 180.0f);
    update_button_bounds(picker, ui_scale);
}// When a selected color is used in a stroke, call this to update the color
// button list.
b32
gui_mark_color_used(MiltonGui* gui)
{
    b32 changed = false;
    ColorButton* start = gui->picker.color_buttons;
    v3f picker_color  = hsv_to_rgb(gui->picker.data.hsv);
    // Search for a color that is already in the list
    ColorButton* button = start;
    while ( button ) {
        if ( button->rgba.a != 0 ) {
            v3f diff =
            {
                fabsf(button->rgba.r - picker_color.r),
                fabsf(button->rgba.g - picker_color.g),
                fabsf(button->rgba.b - picker_color.b),
            };
            float epsilon = 0.000001f;
            if ( diff.r < epsilon && diff.g < epsilon && diff.b < epsilon ) {
                // Move this button to the start and return.
                changed = true;
                v4f tmp_color = button->rgba;
                button->rgba = start->rgba;
                start->rgba = tmp_color;
            }
        }
        button = button->next;
    }
    button = start;

    // If not found, add to list.
    if ( !changed ) {
        changed = true;
        v4f button_color = color_rgb_to_rgba(picker_color,1);
        // Pass data to the next one.
        while ( button ) {
            v4f tmp_color = button->rgba;
            button->rgba = button_color;
            button_color = tmp_color;
            button = button->next;
        }
    }

    return changed;
}

void
gui_deactivate(MiltonGui* gui)
{
    picker_deactivate(&gui->picker);
    picker_deactivate(&gui->hud);

    // Reset transient values
    gui->owns_user_input = false;
    gui->hud_owns_input = false;
    gui->did_hit_button = false;
}
