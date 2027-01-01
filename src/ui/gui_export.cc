// The main loop starts the job after the current ImGui frame is presented.
struct PendingExport {
    PATH_CHAR* path;
    Rect bounds;
    v2i size;
    float alpha;
    const StrokeMask* selection;
    FileKind kind;
    int loop_count;
};
static PendingExport pending_export;

static bool animation_export_available(const CanvasState* canvas)
{
    for (auto* layer=canvas->root_layer; layer; layer=layer->next) {
        if (layer->animated()) return true;
    }
    return false;
}

static v2i export_limits(FileKind kind)
{
    return kind==FileKind_GIF ? v2i{1024,1024} : v2i{65535,65535};
}

static FileKind gui_export_format(Milton* m, Exporter* exporter)
{
    const char* names[] = {loc(TXT_export_image),"WebM (VP9)","MP4 (H.264)","GIF"};
    const FileKind kinds[] = {FileKind_IMAGE,FileKind_VIDEO_WEBM,FileKind_VIDEO_MP4,FileKind_GIF};
    ImGui::Combo(loc(TXT_ui_format),&exporter->format_index,names,array_count(names));
    FileKind kind=kinds[exporter->format_index];
    if (kind!=FileKind_IMAGE) {
        const auto& t=*m->canvas->animation;
        ImGui::Text(loc(TXT_export_range),t.playback_start+1,t.playback_end,t.fps);
        if (kind==FileKind_VIDEO_WEBM || kind==FileKind_VIDEO_MP4) {
            ImGui::SetNextItemWidth(90*m->gui->scale);
            if (ImGui::InputInt(loc(TXT_export_loop_count),&exporter->loop_count,1,10))
                exporter->loop_count=max(0,exporter->loop_count);
        }
        if (kind==FileKind_GIF) ImGui::TextDisabled("%s",loc(TXT_export_gif_limit));
        if (!m->flight_video->ffmpeg_verified)
            ImGui::TextWrapped("%s",loc(TXT_dialog_verify_the_ffmpeg_executable_in_settings_before_exporting));
    }
    return kind;
}

static v2i
export_linked_resolution(v2l extent, v2i limits, i32 axis, i64 requested)
{
    if ( extent.w <= 0 || extent.h <= 0 || limits.w <= 0 || limits.h <= 0 ) { return {}; }
    i32 other = 1 - axis;
    i64 primary_extent = extent.d[axis];
    i64 other_extent = extent.d[other];
    // The smaller dimension must reach a full pixel before rounding.
    i64 minimum = max((i64)1, (primary_extent + other_extent - 1) / other_extent);
    // Largest input whose rounded partner still fits.
    i64 maximum = min((i64)limits.d[axis],
                      (((i64)limits.d[other] * 2 + 1) * primary_extent - 1) / (2 * other_extent));
    if ( minimum > maximum ) { return {}; }

    v2i result;
    i64 primary = max(minimum, min(requested, maximum));
    result.d[axis] = (i32)primary;
    result.d[other] = (i32)((primary * other_extent + primary_extent / 2) / primary_extent);
    return result;
}

static bool
gui_export_resolution(Exporter* exporter, v2l extent, v2i limits)
{
    i32 axis = exporter->resolution_axis;
    if ( exporter->resolution.w == 0 ) {
        axis = extent.w >= extent.h ? 0 : 1;
        exporter->resolution_axis = axis;
    }
    i64 requested = exporter->resolution.w ? exporter->resolution.d[axis] : extent.d[axis];
    exporter->resolution = export_linked_resolution(extent, limits, axis, requested);
    if ( exporter->resolution.w == 0 ) { return false; }

    ImGui::TextUnformatted(loc(TXT_final_image_resolution));
    const char* labels[] = {loc(TXT_ui_width_px), loc(TXT_ui_height_px)};
    for ( i32 i = 0; i < 2; ++i ) {
        char* value = exporter->resolution_text[i];
        size_t capacity = sizeof(exporter->resolution_text[i]);
        if ( !exporter->editing_resolution[i] ) {
            snprintf(value, capacity, "%d", exporter->resolution.d[i]);
        }
        bool enter = ImGui::InputText(labels[i], value, capacity,
                                     ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll
                                     | ImGuiInputTextFlags_EnterReturnsTrue);
        exporter->editing_resolution[i] = ImGui::IsItemActive();
        if ( enter || ImGui::IsItemDeactivatedAfterEdit() ) {
            v2i edited = export_linked_resolution(extent, limits, i, strtoll(value, NULL, 10));
            if ( edited.w > 0 ) {
                exporter->resolution = edited;
                exporter->resolution_axis = i;
            }
        }
    }

    bool halve = ImGui::Button("-##export_resolution");
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_half_resolution)); }
    ImGui::SameLine();
    bool double_size = ImGui::Button("+##export_resolution");
    if ( ImGui::IsItemHovered() ) { ImGui::SetTooltip("%s", loc(TXT_ui_double_resolution)); }
    if ( halve || double_size ) {
        axis = exporter->resolution_axis;
        i64 value = exporter->resolution.d[axis];
        exporter->resolution = export_linked_resolution(extent, limits, axis, halve ? (value + 1) / 2 : value * 2);
    }
    return true;
}
