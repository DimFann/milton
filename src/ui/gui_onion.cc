// SPDX-License-Identifier: GPL-3.0-or-later

static float gui_onion_width(const char* label)
{
    return ImGui::CalcTextSize(label).x + 2*ImGui::GetStyle().ItemSpacing.x +
           4*ImGui::GetFrameHeight();
}

static bool gui_onion_wrap()
{
    return ImGui::GetContentRegionAvail().x < gui_onion_width(loc(TXT_onion_skins)) +
        ImGui::CalcTextSize(loc(TXT_onion_enabled)).x + gui_onion_width(loc(TXT_onion_previous)) +
        gui_onion_width(loc(TXT_onion_next));
}

static float gui_onion_height()
{
    return (gui_onion_wrap() ? 2 : 1)*ImGui::GetFrameHeightWithSpacing() +
           ImGui::GetStyle().ItemSpacing.y + 1;
}

static void gui_onion_side(const char* label, int& count, v3f& color)
{
    ImGui::PushID(label);
    const float h = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(2*h);
    if (ImGui::InputInt("##count",&count,0,0)) count = clamp(count,0,OnionSettings::limit);
    ImGui::SameLine();
    if (ImGui::ColorButton("##swatch",ImVec4(color.r,color.g,color.b,1),
                           ImGuiColorEditFlags_NoTooltip,ImVec2(2*h,h))) {
        ImGui::OpenPopup("picker");
    }
    if (ImGui::IsPopupOpen("picker")) {
        const auto p = ImGui::GetItemRectMin();
        const auto screen = ImGui::GetIO().DisplaySize;
        const float width = min(screen.x,ImGui::GetFontSize()*16);
        const float height = min(screen.y,width+4*h);
        float y = p.y > height ? p.y-height : p.y+h;
        ImGui::SetNextWindowPos(ImVec2(min(p.x,screen.x-width),min(y,screen.y-height)));
        ImGui::SetNextWindowSize(ImVec2(width,0));
        if (ImGui::BeginPopup("picker",ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::SetNextItemWidth(-1);
            ImGui::ColorPicker3("##color",color.d,ImGuiColorEditFlags_NoSidePreview);
            ImGui::EndPopup();
        }
    }
    ImGui::PopID();
}

static void gui_onion_controls(OnionSettings& o)
{
    bool wrap = gui_onion_wrap();
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(loc(TXT_onion_skins));
    ImGui::SameLine();
    ImGui::Checkbox(loc(TXT_onion_enabled),&o.enabled);
    if (!wrap) ImGui::SameLine();
    gui_onion_side(loc(TXT_onion_previous),o.previous,o.previous_color);
    ImGui::SameLine();
    gui_onion_side(loc(TXT_onion_next),o.next,o.next_color);
}
