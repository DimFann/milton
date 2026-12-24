#include <unordered_set>

static bool gui_save_brush_library(const BrushLibrary& library);

enum class SpklSource { User, Document, Default };

struct SpklPicker
{
    SpklSource source = SpklSource::User;
    int selected = -1;
    std::vector<NamedSpeckleMap> document;

    bool document_selected() const
    {
        return source == SpklSource::Document && selected >= 0 && selected < (int)document.size();
    }
};

// Match the document footer. The canvas map pool also includes undone and
// cancelled strokes, so use the maps actually referenced by the layer stack.
static SpklPicker
gui_spkl_picker(CanvasState* canvas, const BrushLibrary& library)
{
    SpklPicker picker;
    std::unordered_set<const SpeckleMap*> seen;
    for ( Layer* layer = canvas->root_layer; layer; layer = layer->next ) {
        for ( i64 i = 0; i < layer->strokes.count; ++i ) {
            const SpeckleMap* map = get(&layer->strokes, i)->bristles;
            if ( !map || !seen.insert(map).second ) { continue; }
            NamedSpeckleMap entry = {};
            entry.map = *map;
            snprintf(entry.name, sizeof(entry.name), loc(TXT_ui_document_spkl_d), (int)picker.document.size() + 1);
            picker.document.push_back(entry);
        }
    }
    auto match = [&](SpklSource source, const std::vector<NamedSpeckleMap>& maps) {
        for ( int i = 0; i < (int)maps.size(); ++i ) {
            if ( speckle_map_equal(maps[i].map, library.bristles) ) {
                picker.source = source;
                picker.selected = i;
                return true;
            }
        }
        return false;
    };
    if ( !match(SpklSource::User, library.user_maps) && !match(SpklSource::Default, app_speckle_maps()) ) {
        match(SpklSource::Document, picker.document);
    }
    return picker;
}

static int
gui_spkl_add(BrushLibrary& library, const NamedSpeckleMap& entry)
{
    size_t count = library.user_maps.size();
    int index = brush_library_add_map(&library, entry);
    if ( index < 0 ) {
        platform_dialog(loc(TXT_dialog_the_spkl_library_is_full), loc(TXT_ui_spkl_library));
        return -1;
    }
    SpeckleMap previous = library.bristles;
    library.bristles = entry.map;
    if ( !gui_save_brush_library(library) ) {
        library.user_maps.resize(count);
        library.bristles = previous;
        return -1;
    }
    return index;
}

static int
gui_spkl_import(BrushLibrary& library)
{
    PATH_CHAR* path = platform_open_dialog(FileKind_SPECKLE_MAP);
    if ( !path ) { return -1; }
    NamedSpeckleMap entry = {};
    bool ok = brush_library_import_map(path, &entry);
    mlt_free(path, "Strings");
    if ( !ok ) {
        platform_dialog(loc(TXT_dialog_invalid_spkl_map_use_1_64_circles_or), loc(TXT_dialog_bristle_brush));
        return -1;
    }
    return gui_spkl_add(library, entry);
}

// Show the raw map, independent of the brush's current rotation and aspect.
static void
gui_spkl_preview(const SpeckleMap& map, ImVec2 origin, float side)
{
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec2 end = origin + ImVec2(side, side);
    draw->AddRectFilled(origin, end, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const float unit = side * 0.00046f;
    const ImVec2 center = (origin + end) * 0.5f;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    for ( int i = 0; i < map.count; ++i ) {
        const Speckle& tip = map.tips[i];
        const ImVec2 point = center + ImVec2(tip.x * unit, tip.y * unit);
        const float a = max(0.65f, tip.radius * unit);
        const float b = tip.minor ? max(0.65f, tip.minor * unit) : a;
        const float c = cosf(tip.radians()), s = sinf(tip.radians());
        ImVec2 vertices[20];
        for ( int k = 0; k < array_count(vertices); ++k ) {
            float t = k * (6.2831853f / array_count(vertices));
            float x = a * cosf(t), y = b * sinf(t);
            vertices[k] = point + ImVec2(x*c - y*s, x*s + y*c);
        }
        draw->AddConvexPolyFilled(vertices, array_count(vertices), ink);
    }
    draw->AddRect(origin, end, ImGui::GetColorU32(ImGuiCol_Border));
}

static void
gui_spkl_list(BrushLibrary& library, SpklPicker& picker, SpklSource source,
              const char* label, const std::vector<NamedSpeckleMap>& maps, float scale, bool reveal = false)
{
    char header[64];
    snprintf(header, sizeof(header), "%s (%d)###%s", label, (int)maps.size(), label);
    if ( reveal ) { ImGui::SetNextItemOpen(true); }
    if ( !ImGui::CollapsingHeader(header, ImGuiTreeNodeFlags_DefaultOpen) ) { return; }
    if ( maps.empty() ) { ImGui::TextDisabled("%s", loc(TXT_ui_no_spkls)); return; }

    ImGui::PushID(label);
    const float side = floorf(56 * scale);
    const float pad = floorf(4 * scale);
    const float height = side + 2 * pad;
    const float stride = height + ImGui::GetStyle().ItemSpacing.y;
    if ( reveal ) { ImGui::SetScrollFromPosY(ImGui::GetCursorPosY() + picker.selected * stride + height * 0.5f); }
    ImGuiListClipper clipper;
    clipper.Begin((int)maps.size(), stride);
    while ( clipper.Step() ) {
        for ( int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i ) {
            const auto& entry = maps[i];
            ImGui::PushID(i);
            ImVec2 origin = ImGui::GetCursorScreenPos();
            bool selected = picker.source == source && picker.selected == i;
            if ( ImGui::Selectable("##map", selected, ImGuiSelectableFlags_NoAutoClosePopups, ImVec2(0, height)) ) {
                const SpeckleMap previous = library.bristles;
                library.bristles = entry.map;
                if ( speckle_map_equal(previous, entry.map) || gui_save_brush_library(library) ) {
                    picker.source = source;
                    picker.selected = i;
                } else {
                    library.bristles = previous;
                }
            }
            gui_spkl_preview(entry.map, origin + ImVec2(pad, pad), side);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            if ( selected ) {
                draw->AddRectFilled(origin, origin + ImVec2(2*scale, height), ImGui::GetColorU32(ImGuiCol_SliderGrab));
            }
            float line = ImGui::GetTextLineHeightWithSpacing();
            ImVec2 text = origin + ImVec2(side + 4 * pad, height * 0.5f - line);
            draw->AddText(text, ImGui::GetColorU32(ImGuiCol_Text), entry.name);
            char count[32];
            snprintf(count, sizeof(count), entry.map.count == 1 ? loc(TXT_one_tip) : loc(TXT_tips), entry.map.count);
            draw->AddText(text + ImVec2(0, line), ImGui::GetColorU32(ImGuiCol_Text, 0.75f), count);
            if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", entry.name); }
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}

static void
gui_spkl_controls(Milton* milton, BrushLibrary& library, float scale)
{
    static SpklPicker picker;
    const char* title = loc(TXT_ui_spkl_library_spkl_picker);
    const auto& style = ImGui::GetStyle();
    float width = ImGui::GetContentRegionAvail().x;
    float height = ImGui::GetFrameHeight();
    float side = min(3 * height + 2 * style.ItemSpacing.y,
                     max(1.0f, width - style.ItemSpacing.x - ImGui::CalcTextSize(loc(TXT_ui_import_spkl)).x - 2 * style.FramePadding.x));
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(side, side));
    if ( ImGui::IsItemVisible() ) { gui_spkl_preview(library.bristles, origin, side); }
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip(library.bristles.count == 1 ? loc(TXT_one_tip) : loc(TXT_tips), library.bristles.count); }
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImVec2 button(width - side - style.ItemSpacing.x, height);
    if ( ImGui::Button(loc(TXT_ui_import_spkl), button) ) { gui_spkl_import(library); }
    ImGui::Button(loc(TXT_ui_edit_spkl), button); // Reserved for the editor.
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_editor_coming_soon)); }
    if ( ImGui::Button(loc(TXT_ui_spkl_library), button) ) {
        picker = gui_spkl_picker(milton->canvas, library);
        ImGui::OpenPopup(title);
    }
    ImGui::EndGroup();

    if ( !ImGui::IsPopupOpen(title) ) { return; }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(min(display.x, scale*420), min(display.y, scale*490)), ImGuiCond_Once);
    ImGui::SetNextWindowSizeConstraints(ImVec2(min(display.x, scale*320), min(display.y, scale*225)),
                                        ImVec2(display.x, min(display.y, 960*scale)));
    bool open = true;
    if ( !ImGui::BeginPopupModal(title, &open) ) { return; }
    int added = -1;
    if ( ImGui::Button(loc(TXT_ui_import_spkl)) ) { added = gui_spkl_import(library); }
    ImGui::SameLine();
    const bool can_add = picker.document_selected();
    if ( !can_add ) {
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.4f);
    }
    if ( ImGui::Button(loc(TXT_ui_add_to_library)) && can_add ) { added = gui_spkl_add(library, picker.document[picker.selected]); }
    if ( !can_add ) {
        ImGui::PopStyleVar();
        ImGui::PopItemFlag();
    }
    ImGui::SameLine();
    if ( ImGui::Button(loc(TXT_ui_done)) ) { ImGui::CloseCurrentPopup(); }
    if ( added >= 0 ) {
        picker.source = SpklSource::User;
        picker.selected = added;
    }
    if ( ImGui::BeginChild("spkl_lists", ImVec2(0, 0), true) ) {
        gui_spkl_list(library, picker, SpklSource::User, loc(TXT_ui_user), library.user_maps, scale, added >= 0);
        gui_spkl_list(library, picker, SpklSource::Document, loc(TXT_ui_document), picker.document, scale);
        gui_spkl_list(library, picker, SpklSource::Default, loc(TXT_ui_app_default), app_speckle_maps(), scale);
    }
    ImGui::EndChild();
    ImGui::EndPopup();
}
