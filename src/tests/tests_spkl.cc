// Reuse the preset test's hidden OpenGL window and ImGui context.
static bool
test_spkl_picker(SDL_Window* window, Milton* m)
{
    const auto& defaults = app_speckle_maps();
    NamedSpeckleMap imported = {};
    if ( defaults.size() != 2 || !brush_library_import_map(TO_PATH_STR("patterns/bristle.spkl"), &imported)
         || strcmp(imported.name, "bristle.spkl") || !speckle_map_equal(imported.map, defaults[0].map)
         || !speckle_map_equal(defaults[1].map, DEFAULT_BRISTLES) ) { return false; }
    BrushLibrary library;
    bool ok = library.user_maps.empty() && gui_spkl_picker(m->canvas, library).document.empty();
    ok &= brush_library_add_map(&library, imported) == 0 && brush_library_add_map(&library, imported) == 0
          && library.user_maps.size() == 1;
    library.bristles = imported.map;
    auto* layer = arena_alloc_elem(&m->canvas->arena, Layer);
    Layer* previous = m->canvas->root_layer;
    m->canvas->root_layer = layer;
    SpeckleMap custom = {3, {{-440, -300, 225}, {375, -290, 270, 125, 35}, {0, 460, 240}}};
    Stroke stroke = {};
    stroke.bristles = &custom;
    push(&layer->strokes, stroke);
    push(&layer->strokes, stroke);
    SpklPicker picker = gui_spkl_picker(m->canvas, library);
    ok &= picker.document.size() == 1 && !picker.document_selected();
    picker.source = SpklSource::Document;
    picker.selected = 0;
    ok &= picker.document_selected();
    picker.source = SpklSource::Default;
    ok &= !picker.document_selected();

    constexpr int width = 940, height = 560;
    SDL_SetWindowSize(window, width, height);
    ImGui::StyleColorsDark();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(width, height);
    auto frame = [&](float x, float y, bool down) {
        io.MousePos = ImVec2(x, y);
        io.MouseDown[0] = down;
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(8, 32));
        ImGui::SetNextWindowSize(ImVec2(230, 116));
        ImGui::Begin("Bristle", nullptr, ImGuiWindowFlags_NoResize);
        gui_spkl_controls(m, library, 1);
        ImGui::End();
        ImGui::Render();
        glClearColor(0.15f, 0.15f, 0.15f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    };
    auto click = [&](float x, float y) {
        frame(x, y, false);
        frame(x, y, true);
        frame(x, y, false);
        frame(0, 0, false);
    };
    frame(0, 0, false);
    click(154, 114);
    ImGuiWindow* popup = ImGui::FindWindowByName("SPKL Library###spkl_picker");
    ok &= popup && popup->Active && !(popup->Flags & ImGuiWindowFlags_NoResize);
    if ( popup && popup->Active ) {
        const ImVec2 pos = popup->Pos;
        click(pos.x + 150, pos.y + 35);
        ok &= library.user_maps.size() == 1;
        click(pos.x + 105, pos.y + 212);
        ok &= speckle_map_equal(library.bristles, custom) && library.user_maps.size() == 1;
        if ( const char* output = getenv("MILTON_SPKL_SCREENSHOT") ) {
            std::vector<u8> pixels(width * height * 4);
            for ( int y = 0; y < height; ++y ) {
                glReadPixels(0, height-1-y, width, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixels[y*width*4]);
            }
            ok &= stbi_write_png(output, width, height, 4, pixels.data(), width*4) != 0;
        }
        click(pos.x + 150, pos.y + 35);
        ok &= library.user_maps.size() == 2 && speckle_map_equal(library.user_maps.back().map, custom);
        ImGui::SetWindowSize("SPKL Library###spkl_picker", ImVec2(350, 240));
        frame(pos.x + 110, pos.y + 115, false);
        frame(pos.x + 110, pos.y + 115, false);
        ok &= popup->Size.y == 240 && popup->DC.ChildWindows.Size == 1;
        if ( popup->DC.ChildWindows.Size == 1 ) {
            ImGuiWindow* list = popup->DC.ChildWindows[0];
            float before = list->Scroll.y;
            io.MouseWheel = -1;
            frame(pos.x + 110, pos.y + 115, false);
            frame(pos.x + 110, pos.y + 115, false);
            ok &= list->Scroll.y > before;
        }
    }
    m->canvas->root_layer = previous;
    FILE* file = tmpfile();
    if ( !file ) { return false; }
    ok &= brush_library_write(file, library);
    rewind(file);
    BrushLibrary restored;
    ok &= brush_library_read(file, &restored) && restored.user_maps.size() == 2
          && !strcmp(restored.user_maps[0].name, "bristle.spkl")
          && speckle_map_equal(restored.user_maps[1].map, custom);
    fclose(file);
    // Version 6 ended immediately after the overlap settings. Recreate
    // that layout to check recovery of custom maps without seeding defaults.
    BrushLibrary legacy;
    legacy.bristles = custom;
    legacy.presets.emplace_back();
    legacy.presets.back().shape = BrushShape_BRISTLE;
    legacy.presets.back().kind = BrushEnum_PEN;
    legacy.presets.back().bristles = defaults[0].map;
    file = tmpfile();
    if ( !file ) { return false; }
    ok &= brush_library_write(file, legacy);
    const long size = ftell(file);
    if ( size < 16 ) { fclose(file); return false; }
    std::vector<u8> bytes(size - sizeof(u32));
    rewind(file);
    ok &= fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
    fclose(file);
    // v6 also had an empty pattern table, three indices and three spacings.
    const size_t start = 4*sizeof(u32)+sizeof(BrushPreset);
    bytes.insert(bytes.begin()+start,7*sizeof(u32),0);
    float spacing[] = {20,20,20};
    memcpy(bytes.data()+start+4*sizeof(u32),spacing,sizeof(spacing));
    const u32 version = 6;
    memcpy(bytes.data() + sizeof(u32), &version, sizeof(version));
    file = tmpfile();
    if ( !file ) { return false; }
    ok &= fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    rewind(file);
    BrushLibrary recovered;
    ok &= brush_library_read(file, &recovered) && recovered.user_maps.size() == 1
          && speckle_map_equal(recovered.user_maps[0].map, custom);
    fclose(file);
    return ok;
}
