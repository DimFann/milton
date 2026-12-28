// Use the same screen coordinates as picker hit testing.
static void draw_sdl_picker(ImDrawList* draw, const ColorPicker& p, bool hud)
{
    const float opacity=hud ? 0.8f : 1.f;
    auto rgb = [opacity](v3f c) { return ImGui::ColorConvertFloat4ToU32({c.r,c.g,c.b,opacity}); };
    auto pos = [](v2f v) { return ImVec2(v.x,v.y); };
    const auto& d = p.data;
    const float r = float(p.bounds_radius_px);
    ImVec2 center(float(p.center.x),float(p.center.y));
    auto ring = [&](float degrees, float radius) {
        float a = degrees*kPi/180;
        return ImVec2(center.x+cosf(a)*radius,center.y-sinf(a)*radius);
    };
    // The floating picker leaves the canvas untouched between shapes.
    // Shared edges avoid dark seams or repeated alpha at sector joins.
    const auto uv = ImGui::GetFontTexUvWhitePixel();
    auto quad=[&](unsigned a,unsigned b) {
        draw->PrimWriteIdx(ImDrawIdx(a));
        draw->PrimWriteIdx(ImDrawIdx(b));
        draw->PrimWriteIdx(ImDrawIdx(b+1));
        draw->PrimWriteIdx(ImDrawIdx(a));
        draw->PrimWriteIdx(ImDrawIdx(b+1));
        draw->PrimWriteIdx(ImDrawIdx(a+1));
    };
    constexpr int sectors=180;
    float inner=p.wheel_radius-p.wheel_half_width,outer=p.wheel_radius+p.wheel_half_width;
    draw->PrimReserve(18*sectors,4*sectors);
    unsigned base=draw->_VtxCurrentIdx;
    for (int i=0;i<sectors;++i) {
        float angle=float(i)*360.f/sectors;
        ImU32 color=rgb(hsv_to_rgb({angle,1,1}));
        ImU32 clear=color & ~IM_COL32_A_MASK;
        draw->PrimWriteVtx(ring(angle,inner-0.5f),uv,clear);
        draw->PrimWriteVtx(ring(angle,inner+0.5f),uv,color);
        draw->PrimWriteVtx(ring(angle,outer-0.5f),uv,color);
        draw->PrimWriteVtx(ring(angle,outer+0.5f),uv,clear);
        for (int j=0;j<3;++j) quad(base+4*i+j,base+4*((i+1)%sectors)+j);
    }

    // On the equilateral picker triangle, moving each corner one pixel
    // radially moves its edges half a pixel along their normals.
    float radius=0.9f*inner;
    if (radius>1) {
        ImVec2 corners[]={pos(d.a),pos(d.b),pos(d.c)};
        v3f hue=hsv_to_rgb({d.hsv.h,1,1});
        v3f colors[]={{1,1,1},{0,0,0},hue};
        draw->PrimReserve(21,6);
        base=draw->_VtxCurrentIdx;
        for (int i=0;i<3;++i) {
            auto v=corners[i];
            float x=(v.x-center.x)/radius,y=(v.y-center.y)/radius;
            // Sample the original gradient at the inset corners so the
            // interior still matches the color selected by hit testing.
            v3f inset=colors[i];
            for (int j=0;j<3;++j)
                inset.d[j]=lerp(inset.d[j],(1.f+hue.d[j])/3.f,1.f/radius);
            draw->PrimWriteVtx({v.x-x,v.y-y},uv,rgb(inset));
            draw->PrimWriteVtx({v.x+x,v.y+y},uv,rgb(colors[i]) & ~IM_COL32_A_MASK);
            quad(base+2*i,base+2*((i+1)%3));
        }
        for (int i=0;i<3;++i) draw->PrimWriteIdx(ImDrawIdx(base+2*i));
    }
    for (auto point : {ring(d.hsv.h,p.wheel_radius),pos(lerp(d.b,lerp(d.a,d.c,d.hsv.s),d.hsv.v))}) {
        draw->AddCircle(point,5,rgb({0,0,0}),0,3);
        draw->AddCircle(point,5,rgb({1,1,1}));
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
