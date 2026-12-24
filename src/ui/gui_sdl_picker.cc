// Use the same screen coordinates as picker hit testing.
static void draw_sdl_picker(ImDrawList* draw, const ColorPicker& p, bool hud)
{
    auto rgb = [](v3f c) { return ImGui::ColorConvertFloat4ToU32({c.r,c.g,c.b,1}); };
    auto pos = [](v2f v) { return ImVec2(v.x,v.y); };
    const auto& d = p.data;
    const float r = float(p.bounds_radius_px);
    ImVec2 center(float(p.center.x),float(p.center.y));
    auto ring = [&](float degrees, float radius) {
        float a = degrees*kPi/180;
        return ImVec2(center.x+cosf(a)*radius,center.y-sinf(a)*radius);
    };
    if (hud) draw->AddCircleFilled(center,r,IM_COL32(32,32,32,190));
    for (int i=0; i<180; ++i) {
        float angle = float(i*2);
        draw->AddLine(ring(angle,p.wheel_radius-p.wheel_half_width),
                      ring(angle,p.wheel_radius+p.wheel_half_width),
                      rgb(hsv_to_rgb({angle,1,1})),p.wheel_radius*0.045f+1);
    }
    const auto uv = ImGui::GetFontTexUvWhitePixel();
    draw->PrimReserve(3,3);
    draw->PrimVtx(pos(d.a),uv,IM_COL32_WHITE);
    draw->PrimVtx(pos(d.b),uv,IM_COL32_BLACK);
    draw->PrimVtx(pos(d.c),uv,rgb(hsv_to_rgb({d.hsv.h,1,1})));
    for (auto point : {ring(d.hsv.h,p.wheel_radius),pos(lerp(d.b,lerp(d.a,d.c,d.hsv.s),d.hsv.v))}) {
        draw->AddCircle(point,5,IM_COL32_BLACK,0,3);
        draw->AddCircle(point,5,IM_COL32_WHITE);
    }
    if (hud) return;
    draw->AddCircleFilled({center.x-0.8f*r,center.y+0.8f*r},0.17f*r,rgb(p.canvas_color));
    draw->AddCircleFilled({center.x+0.8f*r,center.y+0.8f*r},0.17f*r,rgb(hsv_to_rgb(d.hsv)));
    auto* b = p.color_buttons;
    for (int i=0; b && i<PICKER_HISTORY_COUNT; ++i,b=b->next) {
        auto c = b->rgba;
        draw->AddRectFilled({float(b->x),float(b->y)},{float(b->x+b->w),float(b->y+b->h)},
                            ImGui::ColorConvertFloat4ToU32({c.r,c.g,c.b,c.a}));
    }
}
