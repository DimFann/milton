static bool
test_preset_preview()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) { return false; }
#if USE_GL_3_2
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    const int width = 230, height = 180;
    SDL_Window* window = SDL_CreateWindow("Preset preview", 0, 0, width, height,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize preset preview OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }

    ImGui::CreateContext();
    ImGui_ImplOpenGL3_Init();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(width, height);
    ImGuiStyle& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0, 0, 0, 1);
    style.Colors[ImGuiCol_Text] = ImVec4(1, 1, 1, 1);
    Milton milton = {};
    milton_init(&milton, width, height, 1, nullptr, MiltonInit_FOR_TEST);
    BrushLibrary library;
    milton.brush_library = &library;
    milton.settings->enable_bitmap_brushes = 1;
    milton.current_mode = MiltonMode::PEN;
    NamedBrushPreset p = {};
    strcpy(p.name, "Ink");
    p.kind = BrushEnum_PEN;
    p.shape = BrushShape_ROUND;
    p.alpha = 1;
    p.size = 37;
    p.hardness = k_max_hardness;
    library.presets.push_back(p);
    p.kind = BrushEnum_ERASER;
    p.shape = BrushShape_RECTANGLE;
    p.shape_aspect = 0.25f;
    p.shape_angle = 90;
    p.tilt_angle = 1;
    library.presets.push_back(p);

    EasyTabInfo tablet = {};
    EasyTabInfo* previous = EasyTab;
    EasyTab = &tablet;
    ImVec2 center;
    auto frame = [&]() {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Presets", nullptr, ImGuiWindowFlags_NoDecoration);
        gui_presets_section(&milton);
        const ImVec2 end = ImGui::GetCursorScreenPos();
        center = end + ImVec2(27, -27 - style.ItemSpacing.y);
        ImGui::PushItemWidth(164);
        gui_brush_preview_slider(milton.settings);
        ImGui::PopItemWidth();
        ImGui::End();
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        return end.y;
    };
    auto sample = [&](int x, int y) {
        u8 pixel[4] = {};
        glReadPixels((int)center.x + x, height - 1 - (int)center.y - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        return pixel[0];
    };
    frame();
    const f32 bottom = frame();
    bool ok = true;
    auto check = [&](bool passed, const char* description) {
        if ( !passed ) { fprintf(stderr, "Preset preview failed: %s\n", description); }
        ok &= passed;
    };
    check(sample(0, 0) > 240 && sample(14, 0) > 240 && sample(16, 16) < 10 && sample(-24, 0) > 70,
          "48px bordered round tip");
    check(sample(70, -15) < 10, "contrasting name field");
    library.presets[0].hardness = 1;
    frame();
    check(sample(0, 0) > 240 && sample(14, 0) < 60, "softer tip after a preset change");
    io.MousePos = center;
    io.MouseDown[0] = true;
    frame();
    io.MouseDown[0] = false;
    frame();
    check(milton.brush_sizes[BrushEnum_PEN] == 37, "clicking the stamp applies the preset");
    library.presets[0].bitmap_pattern = -1;
    check(frame() < bottom - 15, "bitmap row stays compact");

    milton.current_mode = MiltonMode::ERASER;
    frame();
    check(sample(12, 0) < 10 && sample(0, 12) > 240, "aspect and saved rotation without tilt data");
    tablet.PenInProximity = tablet.TiltValid = true;
    tablet.TiltAngleDeg = 0;
    frame();
    check(sample(12, 0) < 10 && sample(0, 12) > 240, "preview keeps its saved angle during pen tilt");
    library.presets[1].shape_aspect = 1;
    library.presets[1].alpha = 0.5f;
    frame();
    check(abs(sample(12, 12) - 128) < 5, "square corner at half opacity");
    library.presets[1].corner_radius = 1;
    frame();
    check(sample(12, 12) < 10, "rounded corner");
    io.MousePos = center + ImVec2(40, -15);
    io.MouseDown[0] = true;
    frame();
    io.MouseDown[0] = false;
    frame();
    check(milton.brushes[BrushEnum_ERASER].corner_radius == 1, "name beside the preview applies the eraser");
    io.MousePos = ImVec2(-1, -1);
    for (bool light : {false, true}) {
        milton.settings->light_theme = light;
        style.Colors[ImGuiCol_WindowBg] = light ? ImVec4(.929f, .949f, .957f, 1) : ImVec4(.145f, .145f, .149f, 1);
        const f32 bg = light ? .863f : .235f;
        const f32 text = light ? .2f : .8f;
        style.Colors[ImGuiCol_FrameBg] = ImVec4(bg, bg, bg, 1);
        style.Colors[ImGuiCol_Text] = ImVec4(text, text, text, 1);
        frame();
        const int border = sample(-27, 0), panel = sample(-26, 0);
        check(light ? (border > 100 && border < panel - 75) : border < panel - 20,
              light ? "muted dark border on light panel" : "dark border on dark panel");
        check(abs(sample(-24, 0) - sample(-22, 0)) > 50, "distinct stamp outline");
    }
    f32 previous_bottom = 0;
    int notch = 0;
    for (int size : {0, BRUSH_PREVIEW_FIT, 48, 64}) {
        const f32 slider_y = frame();
        io.MousePos = ImVec2(style.WindowPadding.x + 22 + 40 * notch++, slider_y + 8);
        io.MouseDown[0] = true;
        frame();
        io.MouseDown[0] = false;
        const f32 row_bottom = frame();
        check(milton.settings->brush_preview_size == size && row_bottom > previous_bottom,
              "each slider notch selects its corresponding preview layout");
        if ( size == BRUSH_PREVIEW_FIT ) {
            const int fit = 2 * (int)ImGui::GetFrameHeight() + 3;
            check(sample(-10, 24 - fit) < 180 && sample(-10, 23) < 180,
                  "fit stamp spans both rows of controls");
        }
        previous_bottom = row_bottom;
    }
    io.MousePos = ImVec2(110, 25);
    io.MouseDown[0] = true;
    frame();
    io.MouseDown[0] = false;
    frame();
    check(milton.settings->brush_preview_size == 0, "preset header slider updates the shared size");
    check(test_spkl_picker(window, &milton), "SPKL controls and library");
    EasyTab = previous;
    arena_free(&milton.canvas->arena);
    arena_free(&milton.root_arena);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("Brush and eraser preset previews: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}
