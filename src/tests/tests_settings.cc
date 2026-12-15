static bool
test_brush_library()
{
    const u8 grayscale[] = {0, 169};
    const u8 rgba[] = {255, 255, 255, 24, 0, 0, 0, 213};
    PATH_CHAR png_path[MAX_PATH] = TO_PATH_STR("brush_library_test.png");
    platform_fname_at_config(png_path, MAX_PATH);

    BrushLibrary source;
    for (int channels : {1, 4}) {
        FILE* png = platform_fopen(png_path, TO_PATH_STR("wb"));
        if ( !png ) { perror("Brush PNG fixture"); return false; }
        const bool written = stbi_write_png_to_func(write_func, &png, 2, 1, channels,
                                                    channels == 1 ? grayscale : rgba, 0) != 0;
        const bool closed = png && fclose(png) == 0;
        BrushPattern pattern = {};
        const bool imported = written && closed && brush_pattern_load_png(png_path, &pattern);
        platform_delete_file_at_config(TO_PATH_STR("brush_library_test.png"), DeleteErrorTolerance_OK_NOT_EXIST);
        const std::vector<u8> expected = channels == 1 ? std::vector<u8>{0, 169} : std::vector<u8>{24, 213};
        if ( !imported || pattern.width != 2 || pattern.height != 1 || pattern.coverage != expected
             || strcmp(pattern.name, "brush_library_test.png") != 0
             || !brush_library_add_pattern(&source, std::move(pattern)) ) {
            fprintf(stderr, "Brush PNG import failed for %d channels (imported %d, %u x %u, name %s).\n",
                    channels, imported, pattern.width, pattern.height, pattern.name);
            return false;
        }
    }

    BrushPreset preset = {};
    strcpy(preset.name, "Test rectangle");
    preset.kind = BrushEnum_ERASER;
    preset.size = 80;
    preset.alpha = 0.5f;
    preset.shape = BrushShape_RECTANGLE;
    NamedBrushPreset named = {};
    static_cast<BrushPreset&>(named) = preset;
    named.bitmap_pattern = 2;
    named.bitmap_spacing = 75.0f;
    named.corner_radius = 0.45f;
    source.presets.push_back(named);
    source.bitmap_patterns[BrushEnum_PEN] = 1;
    source.bitmap_spacing[BrushEnum_PEN] = 120.0f;
    source.bitmap_patterns[BrushEnum_ERASER] = -1;

    FILE* legacy = tmpfile();
    if ( !legacy ) { perror("Legacy brush preset fixture"); return false; }
    const u32 legacy_header[] = {sizeof(BrushPreset), 1};
    bool ok = fwrite(legacy_header, sizeof(u32), 2, legacy) == 2
           && fwrite(&preset, sizeof(preset), 1, legacy) == 1;
    rewind(legacy);
    std::vector<NamedBrushPreset> legacy_presets;
    ok = ok && brush_library_read_presets(legacy, &legacy_presets)
         && legacy_presets.size() == 1 && memcmp(&preset, legacy_presets.data(), sizeof(preset)) == 0;
    fclose(legacy);

    FILE* file = tmpfile();
    if ( !file ) { perror("Brush library fixture"); return false; }
    ok = ok && brush_library_write(file, source);
    rewind(file);
    BrushLibrary restored;
    ok = ok && brush_library_read(file, &restored)
         && restored.presets.size() == 1 && memcmp(&preset, restored.presets.data(), sizeof(preset)) == 0
         && restored.patterns.size() == 2 && restored.presets[0].bitmap_pattern == 2
         && restored.bitmap_patterns[BrushEnum_PEN] == 1 && restored.bitmap_patterns[BrushEnum_ERASER] == -1
         && restored.bitmap_spacing[BrushEnum_PEN] == 120.0f
         && restored.bitmap_spacing[BrushEnum_ERASER] == BITMAP_SPACING_DEFAULT
         && restored.presets[0].bitmap_spacing == 75.0f && restored.presets[0].corner_radius == 0.45f;
    for (size_t i = 0; ok && i < source.patterns.size(); ++i) {
        const BrushPattern& pattern = restored.patterns[i];
        ok = pattern.width == 2 && pattern.height == 1
             && strcmp(pattern.name, source.patterns[i].name) == 0
             && pattern.coverage == source.patterns[i].coverage;
    }
    ok = ok && fseek(file, 0, SEEK_END) == 0 && fputc(0, file) != EOF;
    rewind(file);
    BrushLibrary invalid;
    ok = ok && !brush_library_read(file, &invalid);
    fclose(file);
    BrushLibrary defaults;
    brush_library_seed_patterns(&defaults);
    ok = ok && defaults.patterns.size() == 3
         && strcmp(defaults.patterns[0].name, "Block") == 0
         && strcmp(defaults.patterns[1].name, "Bristle") == 0
         && strcmp(defaults.patterns[2].name, "Soft") == 0;
    for (const BrushPattern& pattern : defaults.patterns) {
        bool has_light = false, has_dark = false;
        for (u8 pixel : pattern.coverage) {
            has_light |= pixel > 128;
            has_dark |= pixel < 128;
        }
        ok = ok && pattern.width == 256 && pattern.height == 256 && has_light && has_dark;
    }
    brush_library_seed_patterns(&defaults);
    ok = ok && defaults.patterns.size() == 3;
    printf("Brush library persistence: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

static bool
test_tool_pressure_persistence()
{
    Milton source = {}, restored = {};
    milton_init(&source, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    milton_init(&restored, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    bool passed = true;
    {
        Brush wide = default_brush();
        PersistBrushV13 encoded = {};
        wide.radius = INT32_MAX;
        passed = passed && persist_brush_v13(wide, &encoded) && encoded.radius == INT32_MAX;
        wide.radius = (i64)INT32_MAX + 1;
        passed = passed && !persist_brush_v13(wide, &encoded);
        FILE* file = tmpfile();
        if ( !file ) {
            fprintf(stderr, "Cannot create temporary legacy brush fixture\n");
            passed = false;
        } else {
            PersistBrushV13 saved = {};
            saved.radius = 123456;
            saved.color = {0.1f, 0.2f, 0.3f, 0.5f};
            saved.alpha = 0.5f;
            saved.pressure_opacity_min = 0.25f;
            saved.hardness = 3.0f;
            i32 size = offsetof(PersistBrushV13, shape);
            bool written = fwrite(&size, sizeof(size), 1, file) == 1
                           && fwrite(&saved, size, 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            bool read = read_brushes(&loaded, 1, file);
            passed = passed && written && read && loaded.radius == 123456
                     && loaded.color.r == 0.1f && loaded.alpha == 0.5f
                     && loaded.pressure_opacity_min == 0.25f && loaded.hardness == 3.0f
                     && loaded.pressure_size == 1 && loaded.shape_aspect == 0.4f;
            fclose(file);
        }
    }
    for ( int pen = 0; pen <= 1; ++pen ) {
        for ( int eraser = 0; eraser <= 1; ++eraser ) {
            source.flags_in_eraser_mode = true;
            source.pen_pressure_opacity_stash = pen != 0;
            source.eraser_pressure_opacity = eraser != 0;
            source.working_stroke.flags = StrokeFlag_ERASER | (eraser ? StrokeFlag_PRESSURE_TO_OPACITY : 0);
            BrushPreset saved[2] = {};
            preset_capture(&source, &saved[0], BrushEnum_PEN);
            preset_capture(&source, &saved[1], BrushEnum_ERASER);
            passed = passed && saved[0].pressure_opacity == pen && saved[1].pressure_opacity == eraser;

            restored.flags_in_eraser_mode = false;
            restored.working_stroke.flags = 0;
            preset_apply(&restored, &saved[0]);
            preset_apply(&restored, &saved[1]);
            passed = passed && ((restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0) == (pen != 0)
                     && restored.eraser_pressure_opacity == (eraser != 0);

            // Applying a pen preset while erasing must update the pen stash, not the eraser flag.
            restored.flags_in_eraser_mode = true;
            restored.pen_pressure_opacity_stash = pen == 0;
            restored.working_stroke.flags = StrokeFlag_ERASER | (eraser ? StrokeFlag_PRESSURE_TO_OPACITY : 0);
            preset_apply(&restored, &saved[0]);
            passed = passed && restored.pen_pressure_opacity_stash == (pen != 0)
                     && ((restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0) == (eraser != 0);
        }
    }
    source.flags_in_eraser_mode = false;
    source.flags_in_blur_mode = true;
    source.pen_pressure_opacity_stash = true;
    source.blur_pressure_opacity = false;
    source.working_stroke.flags = StrokeFlag_BLUR;
    source.brush_sizes[BrushEnum_BLUR] = 73;
    source.brushes[BrushEnum_BLUR].alpha = 0.37f;
    BrushPreset pen_options = {}, blur_options = {};
    preset_capture(&source, &pen_options, BrushEnum_PEN);
    preset_capture(&source, &blur_options, BrushEnum_BLUR);
    restored.flags_in_eraser_mode = false;
    restored.flags_in_blur_mode = false;
    preset_apply(&restored, &pen_options);
    preset_apply(&restored, &blur_options);
    passed = passed && pen_options.pressure_opacity && !blur_options.pressure_opacity
             && !restored.blur_pressure_opacity && restored.brush_sizes[BrushEnum_BLUR] == 73
             && restored.brushes[BrushEnum_BLUR].alpha == 0.37f
             && (restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY);
    BrushPreset records[3] = {pen_options, {}, blur_options};
    preset_capture(&source, &records[1], BrushEnum_ERASER);
    for ( int count = 2; count <= 3; ++count ) {
        FILE* file = tmpfile();
        if ( !file ) { passed = false; break; }
        u32 size = sizeof(BrushPreset);
        bool written = fwrite(&size, sizeof(size), 1, file) == 1
                       && fwrite(records, sizeof(BrushPreset), count, file) == count;
        rewind(file);
        restored.brush_sizes[BrushEnum_BLUR] = 19;
        passed = passed && written && read_tool_state(&restored, file)
                 && restored.brush_sizes[BrushEnum_BLUR] == (count == 3 ? 73 : 19)
                 && (restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY);
        fclose(file);
    }

    milton_reset_canvas_and_set_default(&source);
    source.canvas->perspective = {
        true,
        true,
        PerspectiveMode_2_POINT,
        true,
        {{-543210, 987654}, {765432, -123456}, {-111222, 333444}},
        PerspectiveMode_2_POINT,
        true,
        true,
        true,
        0.0f,
        0.0f,
        {123456, -654321},
    };
    source.canvas->perspective_mode_states[PerspectiveMode_2_POINT] =
        source.canvas->perspective;
    source.settings->perspective_upward_bias = 0.37f;
    source.settings->perspective_snap_sample_index = 3;
    PerspectiveGuide saved_guide = {};
    snprintf(saved_guide.name, sizeof(saved_guide.name), "Architectural");
    saved_guide.state = source.canvas->perspective;
    saved_guide.state.points[2] = {-222333, 444555};
    push(&source.canvas->perspective_guides, saved_guide);
    source.persist->mlt_file_path = TO_PATH_STR("TEST_tool_pressure.mlt");
    restored.persist->mlt_file_path = source.persist->mlt_file_path;
    restored.settings->perspective_upward_bias = 0.81f;
    restored.settings->perspective_snap_sample_index = 0;
    Stroke stroke = {};
    stroke.brush = default_brush();
    stroke.brush.radius = source.view->scale * 10;
    stroke.brush.shape = BrushShape_RECTANGLE;
    stroke.brush.shape_aspect = 0.27f;
    stroke.brush.hardness = 3.5f;
    stroke.brush.pressure_size_min = 0.35f;
    stroke.brush.tilt_angle = 1;
    stroke.num_points = 2;
    stroke.points = arena_alloc_array(&source.canvas->arena, 2, v2l);
    stroke.pressures = arena_alloc_array(&source.canvas->arena, 2, f32);
    stroke.angles = arena_alloc_array(&source.canvas->arena, 2, f32);
    stroke.points[0] = {0, 0};
    stroke.points[1] = {1000, 1000};
    stroke.pressures[0] = stroke.pressures[1] = 1.0f;
    stroke.angles[0] = -0.5f;
    stroke.angles[1] = 1.2f;
    stroke.layer_id = source.canvas->working_layer->id;
    stroke.id = source.canvas->stroke_id_count++;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    Stroke* saved_stroke = layer::layer_push_stroke(source.canvas->working_layer, stroke);
    for ( int enabled = 0; enabled <= 1; ++enabled ) {
        saved_stroke->flags = enabled ? StrokeFlag_ERASER : StrokeFlag_PRESSURE_TO_OPACITY;
        milton_save(&source);
        restored.flags_in_eraser_mode = false;
        restored.working_stroke.flags = enabled ? StrokeFlag_PRESSURE_TO_OPACITY : 0;
        milton_load(&restored);
        passed = passed && ((restored.working_stroke.flags & StrokeFlag_PRESSURE_TO_OPACITY) != 0) == (enabled != 0);
        passed = passed && restored.canvas->perspective.enabled
                 && restored.canvas->perspective.snap
                 && restored.canvas->perspective.mode == PerspectiveMode_2_POINT
                 && restored.canvas->perspective.initialized
                 && restored.canvas->perspective.initialized_mode == PerspectiveMode_2_POINT
                 && restored.canvas->perspective.axis_horizon_lock
                 && restored.canvas->perspective.snap_all_tools
                 && restored.canvas->perspective.snap_vertical
                 && restored.canvas->perspective.horizontal_scalar == 0.0f
                 && restored.canvas->perspective.vertical_scalar == 0.0f
                 && restored.settings->perspective_upward_bias == 0.81f
                 && restored.settings->perspective_snap_sample_index == 0
                 && restored.canvas->perspective.five_point_radius
                    == v2l{123456, -654321}
                 && restored.canvas->perspective_mode_states[PerspectiveMode_2_POINT].initialized
                 && restored.canvas->perspective_guides.count == 1
                 && strcmp(restored.canvas->perspective_guides[0].name, "Architectural") == 0
                 && restored.canvas->perspective_guides[0].state.points[2]
                    == v2l{-222333, 444555}
                 && restored.canvas->perspective.points[0] == v2l{-543210, 987654}
                 && restored.canvas->perspective.points[1] == v2l{765432, -123456}
                 && restored.canvas->perspective.points[2] == v2l{-111222, 333444};
        Stroke* loaded = get(&restored.canvas->working_layer->strokes, 0);
        passed = passed && loaded->angles && loaded->angles[0] == -0.5f && loaded->angles[1] == 1.2f
                 && loaded->brush.radius == stroke.brush.radius && loaded->brush.shape == BrushShape_RECTANGLE
                 && loaded->brush.shape_aspect == 0.27f && loaded->brush.hardness == 3.5f
                 && loaded->brush.pressure_size_min == 0.35f && loaded->brush.tilt_angle == 1;
    }
    FILE* unsupported_file =
        platform_fopen(source.persist->mlt_file_path, TO_PATH_STR("r+b"));
    bool unsupported_written = false;
    if ( unsupported_file ) {
        u32 word = 0;
        for ( int byte = fgetc(unsupported_file);
              byte != EOF; byte = fgetc(unsupported_file) ) {
            word = (word >> 8) | ((u32)byte << 24);
            if ( word != PERSPECTIVE_CURRENT_FOOTER_MAGIC ) { continue; }
            const u32 unsupported_version = PERSPECTIVE_CURRENT_FORMAT_VERSION + 1;
            unsupported_written =
                fseek(unsupported_file, 0, SEEK_CUR) == 0
                && fwrite(&unsupported_version, sizeof(unsupported_version), 1,
                          unsupported_file) == 1;
            break;
        }
        fclose(unsupported_file);
    }
    milton_load(&restored, false, false);
    passed = passed && unsupported_written
             && restored.canvas->working_layer->strokes.count == 1
             && !restored.canvas->perspective.enabled
             && restored.canvas->perspective_guides.count == 0
             && restored.settings->perspective_upward_bias == 0.81f
             && restored.settings->perspective_snap_sample_index == 0;
    source.persist->mlt_binary_version = MLT_VERSION_WIDE_BRUSH;
    saved_stroke->brush.radius = (i64)INT32_MAX + 12345;
    source.brushes[BrushEnum_PEN].radius = (i64)INT32_MAX + 300;
    source.brushes[BrushEnum_BLUR].radius = (i64)INT32_MAX + 500;
    source.brushes[BrushEnum_BLUR].hardness = 3.25f;
    source.brush_sizes[BrushEnum_BLUR] = 73;
    push(&source.canvas->history, HistoryElement{HistoryElement_STROKE_ADD, saved_stroke->layer_id});
    milton_save(&source);
    FILE* wide_file = platform_fopen(source.persist->mlt_file_path, TO_PATH_STR("rb"));
    u32 wide_header[3] = {};
    bool wide_header_ok = wide_file && fread(wide_header, sizeof(wide_header), 1, wide_file) == 1;
    if ( wide_file ) { fclose(wide_file); }
    passed = passed && !(source.flags & MiltonStateFlags_LAST_SAVE_FAILED) && wide_header_ok
             && wide_header[0] == MILTON_MAGIC_NUMBER && wide_header[1] == MLT_VERSION_WIDE_BRUSH
             && wide_header[2] == MLT_RESOLUTION_DEEP;
    milton_load(&restored, false);
    Stroke* wide_stroke = get(&restored.canvas->working_layer->strokes, 0);
    passed = passed && restored.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
             && restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
             && wide_stroke->brush.radius == saved_stroke->brush.radius
             && wide_stroke->angles && wide_stroke->angles[0] == -0.5f && wide_stroke->angles[1] == 1.2f
             && restored.canvas->history.count == 1
             && restored.canvas->history[0].type == HistoryElement_STROKE_ADD;
    for ( int i = 0; i < BrushEnum_COUNT; ++i ) {
        passed = passed && brush_equal(source.brushes[i], restored.brushes[i])
                 && source.brush_sizes[i] == restored.brush_sizes[i];
    }
    milton_save(&restored);
    milton_load(&restored, false);
    passed = passed && restored.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
             && get(&restored.canvas->working_layer->strokes, 0)->brush.radius == saved_stroke->brush.radius
             && brush_equal(source.brushes[BrushEnum_BLUR], restored.brushes[BrushEnum_BLUR]);

    {
        FILE* file = tmpfile();
        if ( !file ) {
            passed = false;
        } else {
            i32 size = sizeof(PersistBrushV14);
            PersistBrushV14 invalid = persist_brush_v14(default_brush());
            invalid.radius = -1;
            bool written = fwrite(&size, sizeof(size), 1, file) == 1
                           && fwrite(&invalid, sizeof(invalid), 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            passed = passed && written && !read_brushes(&loaded, 1, file, MLT_VERSION_WIDE_BRUSH);
            fclose(file);
        }
        file = tmpfile();
        if ( !file ) {
            passed = false;
        } else {
            i32 size = sizeof(PersistBrushV14);
            bool written = fwrite(&size, sizeof(size), 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            passed = passed && written && !read_brushes(&loaded, 1, file, MLT_VERSION_WIDE_BRUSH);
            fclose(file);
        }
        file = tmpfile();
        if ( !file ) {
            passed = false;
        } else {
            i32 size = sizeof(PersistBrushV14) - 1;
            bool written = fwrite(&size, sizeof(size), 1, file) == 1;
            rewind(file);
            Brush loaded = {};
            passed = passed && written && !read_brushes(&loaded, 1, file, MLT_VERSION_WIDE_BRUSH);
            fclose(file);
        }
    }
    saved_stroke->angles = NULL;
    saved_stroke->brush.radius = stroke.brush.radius;
    source.brushes[BrushEnum_PEN].radius = 100;
    source.brushes[BrushEnum_BLUR].radius = 100;
    source.persist->mlt_binary_version = 12;
    source.persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;
    milton_save(&source);
    milton_load(&restored, false, false);
    passed = passed && !(source.flags & MiltonStateFlags_LAST_SAVE_FAILED)
             && restored.canvas->working_layer->strokes.count == 1
             && get(&restored.canvas->working_layer->strokes, 0)->angles == NULL;

    saved_stroke->brush.shape = BrushShape_RECTANGLE;
    saved_stroke->brush.corner_radius = 0.35f;
    source.brushes[BrushEnum_PEN].shape = BrushShape_RECTANGLE;
    source.brushes[BrushEnum_PEN].corner_radius = 0.65f;
    milton_save(&source);
    milton_load(&restored, false, false);
    passed = passed && !(source.flags & MiltonStateFlags_LAST_SAVE_FAILED)
             && restored.persist->mlt_binary_version == MLT_VERSION_ROUNDED_RECT
             && restored.canvas->bitmap_tips.count == 0
             && restored.canvas->working_layer->strokes.count == 1
             && get(&restored.canvas->working_layer->strokes, 0)->brush.corner_radius == 0.35f
             && restored.brushes[BrushEnum_PEN].corner_radius == 0.65f;
    arena_free(&source.root_arena);
    arena_free(&restored.root_arena);
    fprintf(passed ? stdout : stderr, "Pen/eraser/blur pressure options, legacy/current tool files, and canvas loading: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_preserve_opacity_settings()
{
    MiltonSettings saved = {};
    settings_init(&saved);
    set_default_bindings(&saved.bindings);
    const bool default_opacity_keys =
        saved.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY].bound_key == 'a'
        && saved.bindings.bindings[Action_TOGGLE_BLUR_OPACITY_SMOOTHING].bound_key == Binding::UNBOUND;
    const bool tablet_defaults = saved.pressure_min == 0.0f
        && fabsf((1.0f - saved.pressure_smoothing) / 0.95f - 0.70f) < 0.0001f
        && fabsf((1.0f - saved.position_smoothing) / 0.95f - 0.65f) < 0.0001f
        && saved.tilt_smoothing_percent == 100;
    constexpr f32 dark = 85.0f / 255.0f;
    bool background_defaults = milton_default_background_color(&saved) == v3f{dark, dark, dark};
    saved.light_theme = 1;
    background_defaults = background_defaults && milton_default_background_color(&saved) == v3f{1, 1, 1};
    saved.light_theme = 0;
    saved.preserve_opacity = 1;
    saved.position_smoothing = 0.73f;
    saved.pressure_smoothing = 0.61f;
    saved.navigation_cache_mb = 768;
    saved.perspective_upward_bias = 0.64f;
    saved.perspective_snap_sample_index = 2;
    saved.perspective_gradient_transparency = 0.71f;
    saved.blur_spectral_mixing = 1;
    saved.brush_preview_size = 64;
    saved.high_precision_canvas = 1;
    saved.enable_bitmap_brushes = 1;
    strcpy(saved.ffmpeg_path, "C:\\Video tools\\ffmpeg.exe");
    binding_with_release(&saved.bindings, Modifier_ALT, 'p', Action_PEEK_OUT, ActionRelease_PEEK_OUT);
    binding(&saved.bindings, Modifier_CTRL, 'k', Action_TOGGLE_PRESERVE_OPACITY);
    binding(&saved.bindings, Modifier_NONE, 'g', Action_MODE_BLUR);

    // missing: how many of the previously newest press actions (PRESERVE_OPACITY, BLUR, FILL)
    // the file predates. Positive counts also omit the contextual blur toggle, Membrane and Liquefy.
    // -1 starts at Membrane, -2 at Liquefy and -3 omits only Invert selection.
    // pre_nav: a fill-era-minus-one file written before navigation_cache_mb existed.
    auto round_trip = [](const MiltonSettings& source, int missing, MiltonSettings* loaded,
                         bool pre_nav = false, bool pre_precision = false, bool pre_bitmap = false) {
        FILE* file = tmpfile();
        if ( !file ) { return false; }
        bool ok = false;
        if ( missing ) {
            const int binding_missing = missing + 4;
            MiltonSettings fixture = source;
            for ( int i = ActionRelease_PEEK_OUT; i < Action_COUNT_WITH_RELEASE; ++i ) {
                fixture.bindings.bindings[i].action = (BindableAction)(i - binding_missing);
            }
            const int first = Action_COUNT - binding_missing;
            const size_t offset = offsetof(MiltonSettings, bindings) + first * sizeof(Binding);
            const size_t end = missing == -3 ? sizeof(source)
                               : missing == -2 ? offsetof(MiltonSettings, liquefy_fast_preview)
                               : missing == -1 ? offsetof(MiltonSettings, high_precision_canvas)
                               : missing == 1 ? (pre_nav ? offsetof(MiltonSettings, navigation_cache_mb)
                                                       : offsetof(MiltonSettings, fill_opacity))
                                            : offsetof(MiltonSettings, navigation_cache_mb);
            const u16 size = (u16)(end - binding_missing * sizeof(Binding));
            const auto* bytes = reinterpret_cast<const u8*>(&fixture);
            ok = fwrite(&size, sizeof(size), 1, file) == 1
                 && fwrite(bytes, 1, offset, file) == offset
                 && fwrite(bytes + offset + binding_missing * sizeof(Binding), 1, size - offset, file) == size - offset;
        } else {
            const u16 size = pre_precision ? offsetof(MiltonSettings, high_precision_canvas)
                           : pre_bitmap ? offsetof(MiltonSettings, enable_bitmap_brushes) : sizeof(source);
            ok = fwrite(&size, sizeof(size), 1, file) == 1 && fwrite(&source, size, 1, file) == 1;
        }
        rewind(file);
        ok = ok && read_milton_settings(loaded, file);
        fclose(file);
        return ok;
    };

    MiltonSettings loaded = {};
    const bool fast_preview_default = saved.liquefy_fast_preview == 1;
    saved.liquefy_fast_preview = 0;
    const bool tile_boundaries_default = saved.show_tile_boundaries == 0;
    saved.show_tile_boundaries = 1;
    const bool rotation_defaults = saved.rotate_key == 'w' && saved.rotate_alt_key == 'r';
    saved.rotate_alt_key = 'x';
    saved.tilt_smoothing_percent = 72;
    MiltonSettings pre_liquefy = {};
    settings_init(&pre_liquefy);
    bool passed = tablet_defaults && background_defaults && rotation_defaults && fast_preview_default
                  && tile_boundaries_default && round_trip(saved, -2, &pre_liquefy)
                  && pre_liquefy.bindings.bindings[Action_MODE_LIQUEFY].bound_key == 'q'
                  && pre_liquefy.bindings.bindings[ActionRelease_PEEK_OUT].action == ActionRelease_PEEK_OUT
                  && pre_liquefy.high_precision_canvas && pre_liquefy.enable_bitmap_brushes
                  && pre_liquefy.liquefy_fast_preview == 1
                  && pre_liquefy.show_tile_boundaries == 0 && pre_liquefy.rotate_alt_key == 'r'
                  && pre_liquefy.tilt_smoothing_percent == 100
                  && !pre_liquefy.custom_background_color;
    MiltonSettings old = saved;
    old.stroke_buffer_mb = 192;
    old.minimum_open_animation = 0;
    const Binding& invert = loaded.bindings.bindings[Action_SELECT_INVERT];
    passed = passed && round_trip(old, -3, &loaded) && invert.action == Action_SELECT_INVERT
             && invert.bound_key == 'i' && invert.modifiers == Modifier_CTRL
             && loaded.stroke_buffer_mb == 192 && !loaded.minimum_open_animation
             && loaded.bindings.bindings[ActionRelease_PEEK_OUT].action == ActionRelease_PEEK_OUT;
    binding(&old.bindings, Modifier_CTRL, 'i', Action_MODE_ERASER);
    passed = passed && round_trip(old, -3, &loaded) && invert.bound_key == Binding::UNBOUND
             && loaded.bindings.bindings[Action_MODE_ERASER].bound_key == 'i';
    MiltonSettings legacy_color = saved;
    legacy_color.background_color = {0.2f, 0.3f, 0.4f};
    passed = passed && round_trip(legacy_color, -2, &pre_liquefy)
             && pre_liquefy.custom_background_color
             && milton_default_background_color(&pre_liquefy) == legacy_color.background_color;
    MiltonSettings r_in_use = saved;
    binding(&r_in_use.bindings, Modifier_NONE, 'r', Action_MODE_ERASER);
    passed = passed && round_trip(r_in_use, -2, &pre_liquefy) && pre_liquefy.rotate_alt_key == 0
             && pre_liquefy.bindings.bindings[Action_MODE_ERASER].bound_key == 'r';
    MiltonSettings q_in_use = saved;
    binding(&q_in_use.bindings, Modifier_NONE, 'q', Action_MODE_ERASER);
    passed = passed && round_trip(q_in_use, -2, &pre_liquefy)
             && pre_liquefy.bindings.bindings[Action_MODE_LIQUEFY].bound_key == Binding::UNBOUND
             && pre_liquefy.bindings.bindings[Action_MODE_ERASER].bound_key == 'q';
    passed = passed && round_trip(saved, 3, &loaded);
    passed = passed && default_opacity_keys;
    const Binding& preserve = loaded.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY];
    const Binding& release = loaded.bindings.bindings[ActionRelease_PEEK_OUT];
    const Binding& fill = loaded.bindings.bindings[Action_MODE_FILL];
    const Binding& blur_smoothing =
        loaded.bindings.bindings[Action_TOGGLE_BLUR_OPACITY_SMOOTHING];
    // Only Preserve opacity gets A in files predating the actions.
    passed = passed && preserve.bound_key == 'a' && preserve.modifiers == Modifier_NONE
             && preserve.action == Action_TOGGLE_PRESERVE_OPACITY
             && blur_smoothing.bound_key == Binding::UNBOUND
             && blur_smoothing.action == Action_TOGGLE_BLUR_OPACITY_SMOOTHING
             && release.action == ActionRelease_PEEK_OUT && release.modifiers == Modifier_ALT
             && release.bound_key == 'p' && release.on_release
             && loaded.position_smoothing == saved.position_smoothing
             && loaded.pressure_smoothing == saved.pressure_smoothing
             && loaded.perspective_upward_bias == 0.5f
             && loaded.perspective_snap_sample_index == 1
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT && fill.action == Action_MODE_FILL;
    MiltonSettings old_keys = saved;
    old_keys.blur_smoothing_unbound_migrated = 0;
    binding(&old_keys.bindings, Modifier_NONE, 'a', Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
    passed = passed && round_trip(old_keys, 0, &loaded) && blur_smoothing.bound_key == Binding::UNBOUND;
    MiltonSettings rebound = loaded;
    binding(&rebound.bindings, Modifier_NONE, 'a', Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
    passed = passed && round_trip(rebound, 0, &loaded) && blur_smoothing.bound_key == 'a';
    binding(&old_keys.bindings, Modifier_CTRL, 'a', Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
    passed = passed && round_trip(old_keys, 0, &loaded) && blur_smoothing.bound_key == 'a'
             && blur_smoothing.modifiers == Modifier_CTRL;
    binding(&saved.bindings, Modifier_NONE, 'a', Action_MODE_PEN);
    passed = passed && round_trip(saved, 3, &loaded) && preserve.bound_key == Binding::UNBOUND
             && loaded.bindings.bindings[Action_MODE_PEN].bound_key == 'a';
    passed = passed && round_trip(saved, 0, &loaded) && preserve.bound_key == 'k' && preserve.modifiers == Modifier_CTRL
             && loaded.preserve_opacity == 1
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g'
             && loaded.perspective_upward_bias == saved.perspective_upward_bias
             && loaded.perspective_snap_sample_index
                == saved.perspective_snap_sample_index
             && loaded.high_precision_canvas == 1
             && loaded.enable_bitmap_brushes == 1 && loaded.liquefy_fast_preview == 0
             && loaded.show_tile_boundaries == 1 && loaded.rotate_alt_key == 'x'
             && loaded.tilt_smoothing_percent == 72
             && loaded.brush_preview_size == 64
             && loaded.perspective_gradient_transparency == saved.perspective_gradient_transparency
             && strcmp(loaded.ffmpeg_path, saved.ffmpeg_path) == 0;
    settings_init(&loaded);
    passed = passed && round_trip(saved, 0, &loaded, false, false, true)
             && !loaded.enable_bitmap_brushes && loaded.high_precision_canvas
             && loaded.brush_preview_size == 48;
    settings_init(&loaded);
    passed = passed && round_trip(saved, 0, &loaded, false, true)
             && !loaded.high_precision_canvas
             && loaded.perspective_snap_sample_index == saved.perspective_snap_sample_index
             && loaded.bindings.bindings[Action_MODE_MEMBRANE].action == Action_MODE_MEMBRANE;
    {
        constexpr u64 four_gib = 4ULL * 1024 * 1024 * 1024;
        MiltonSettings defaults = {};
        settings_init(&defaults, four_gib - 1);
        bool precision_ok = !defaults.high_precision_canvas;
        settings_init(&defaults, four_gib);
        precision_ok = precision_ok && defaults.high_precision_canvas
                    && round_trip(saved, 0, &defaults, false, true) && defaults.high_precision_canvas;
        MiltonSettings off = saved;
        off.high_precision_canvas = 0;
        precision_ok = precision_ok && round_trip(off, 0, &defaults) && !defaults.high_precision_canvas;
        fprintf(precision_ok ? stdout : stderr, "Blur precision VRAM threshold and saved override: %s\n",
                precision_ok ? "passed" : "FAILED");
        passed = passed && precision_ok;
    }
    // Settings saved while the action was retired have a cleared slot; A returns only when free.
    saved.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY] = {};
    passed = passed && round_trip(saved, 0, &loaded) && preserve.bound_key == Binding::UNBOUND
             && preserve.action == Action_TOGGLE_PRESERVE_OPACITY;
    binding(&saved.bindings, Modifier_NONE, 'b', Action_MODE_PEN);
    passed = passed && round_trip(saved, 0, &loaded) && preserve.bound_key == 'a' && preserve.modifiers == Modifier_NONE;
    // An F shortcut on Preserve opacity in a pre-blur file keeps the key; blur starts unbound.
    binding(&saved.bindings, Modifier_NONE, 'f', Action_TOGGLE_PRESERVE_OPACITY);
    passed = passed && round_trip(saved, 2, &loaded)
             && preserve.bound_key == 'f'
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == Binding::UNBOUND
             && release.action == ActionRelease_PEEK_OUT
             && loaded.preserve_opacity == 1
             && loaded.position_smoothing == saved.position_smoothing;
    binding(&saved.bindings, Modifier_NONE, 'p', Action_TOGGLE_PRESERVE_OPACITY);
    binding(&saved.bindings, Modifier_NONE, 'f', Action_MODE_PEN);
    passed = passed && round_trip(saved, 2, &loaded)
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == Binding::UNBOUND
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT;
    passed = passed && round_trip(saved, 0, &loaded)
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g';
    // Files from before the fill tool keep their settings and gain Shift+F, taking it from any older action.
    saved.default_zoom_level = 3.5f;
    settings_init(&loaded);
    loaded.fill_opacity = 0.25f;
    passed = passed && round_trip(saved, 1, &loaded)
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g'
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT
             && release.action == ActionRelease_PEEK_OUT && release.bound_key == 'p'
             && loaded.navigation_cache_mb == 768 && loaded.default_zoom_level == 3.5f
             && loaded.fill_opacity == 0.25f;
    binding(&saved.bindings, Modifier_SHIFT, 'f', Action_MODE_ERASER);
    passed = passed && round_trip(saved, 1, &loaded)
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT
             && loaded.bindings.bindings[Action_MODE_ERASER].bound_key == Binding::UNBOUND;
    binding(&saved.bindings, Modifier_NONE, 'e', Action_MODE_ERASER);
    settings_init(&loaded);
    passed = passed && round_trip(saved, 1, &loaded, true)
             && loaded.navigation_cache_mb == 512
             && loaded.stroke_buffer_mb == 128 && loaded.minimum_open_animation
             && loaded.bindings.bindings[Action_MODE_BLUR].bound_key == 'g'
             && fill.bound_key == 'f' && fill.modifiers == Modifier_SHIFT
             && preserve.bound_key == 'p' && loaded.preserve_opacity == 1;
    saved.navigation_cache_mb = 1536;
    saved.stroke_buffer_mb = 256;
    saved.minimum_open_animation = 0;
    saved.fill_opacity = 0.4f;
    passed = passed && round_trip(saved, 0, &loaded) && loaded.navigation_cache_mb == 1536
             && loaded.stroke_buffer_mb == 256 && !loaded.minimum_open_animation
             && loaded.fill_opacity == 0.4f;
    {
        FILE* gradient_file = tmpfile();
        MiltonSettings gradient_loaded = {};
        settings_init(&gradient_loaded);
        MiltonSettings gradient_fixture = saved;
        constexpr int binding_missing = 4;
        for ( int i = ActionRelease_PEEK_OUT; i < Action_COUNT_WITH_RELEASE; ++i ) {
            gradient_fixture.bindings.bindings[i].action =
                (BindableAction)(i - binding_missing);
        }
        const int first = Action_COUNT - binding_missing;
        const size_t offset = offsetof(MiltonSettings, bindings)
                            + first * sizeof(Binding);
        const u16 size =
            (u16)(offsetof(MiltonSettings, perspective_upward_bias)
                  - binding_missing * sizeof(Binding));
        const auto* bytes = reinterpret_cast<const u8*>(&gradient_fixture);
        bool gradient_ok = gradient_file
                        && fwrite(&size, sizeof(size), 1, gradient_file) == 1
                        && fwrite(bytes, 1, offset, gradient_file) == offset
                        && fwrite(bytes + offset + binding_missing * sizeof(Binding),
                                  1, size - offset, gradient_file)
                           == size - offset;
        if ( gradient_file ) {
            rewind(gradient_file);
            gradient_ok = gradient_ok
                       && read_milton_settings(&gradient_loaded, gradient_file);
            fclose(gradient_file);
        }
        passed = passed && gradient_ok
              && gradient_loaded.perspective_gradient_transparency
                 == saved.perspective_gradient_transparency
              && strcmp(gradient_loaded.ffmpeg_path, saved.ffmpeg_path) == 0;
    }
    {
        FILE* legacy_file = tmpfile();
        MiltonSettings legacy_defaults = {};
        settings_init(&legacy_defaults);
        MiltonSettings legacy_loaded = legacy_defaults;
        const u16 legacy_size =
            (u16)offsetof(MiltonSettings, perspective_gradient_transparency);
        bool legacy_ok = legacy_file
                      && fwrite(&legacy_size, sizeof(legacy_size), 1, legacy_file) == 1
                      && fwrite(&saved, legacy_size, 1, legacy_file) == 1;
        if ( legacy_file ) {
            rewind(legacy_file);
            legacy_ok = legacy_ok && read_milton_settings(&legacy_loaded, legacy_file);
            fclose(legacy_file);
        }
        passed = passed && legacy_ok
              && legacy_loaded.perspective_gradient_transparency
                 == legacy_defaults.perspective_gradient_transparency;
    }
    const Binding& membrane = loaded.bindings.bindings[Action_MODE_MEMBRANE];
    const Binding& menu = loaded.bindings.bindings[Action_TOGGLE_MENU];
    passed = passed && saved.bindings.bindings[Action_MODE_MEMBRANE].bound_key == 'm'
             && saved.bindings.bindings[Action_TOGGLE_MENU].bound_key == Binding::UNBOUND;
    MiltonSettings before_membrane = saved;
    binding(&before_membrane.bindings, Modifier_NONE, 'm', Action_TOGGLE_MENU);
    passed = passed && round_trip(before_membrane, -1, &loaded)
             && menu.bound_key == Binding::UNBOUND && membrane.bound_key == 'm'
             && membrane.action == Action_MODE_MEMBRANE && release.action == ActionRelease_PEEK_OUT
             && loaded.perspective_upward_bias == saved.perspective_upward_bias;
    binding(&before_membrane.bindings, Modifier_CTRL, 'm', Action_TOGGLE_MENU);
    binding(&before_membrane.bindings, Modifier_NONE, 'm', Action_MODE_PEN);
    passed = passed && round_trip(before_membrane, -1, &loaded)
             && membrane.bound_key == Binding::UNBOUND
             && menu.bound_key == 'm' && menu.modifiers == Modifier_CTRL
             && loaded.bindings.bindings[Action_MODE_PEN].bound_key == 'm';
    binding(&before_membrane.bindings, Modifier_NONE, 'j', Action_MODE_MEMBRANE);
    passed = passed && round_trip(before_membrane, 0, &loaded)
             && membrane.bound_key == 'j' && menu.modifiers == Modifier_CTRL;

    MiltonSettings corrupt = saved;
    memset(corrupt.bindings.bindings, 0, sizeof(corrupt.bindings.bindings));
    FILE* corrupt_file = tmpfile();
    if ( corrupt_file ) {
        u16 size = sizeof(corrupt);
        fwrite(&size, sizeof(size), 1, corrupt_file);
        fwrite(&corrupt, sizeof(corrupt), 1, corrupt_file);
        rewind(corrupt_file);
        passed = passed && !read_milton_settings(&loaded, corrupt_file);
        fclose(corrupt_file);
    }
    const u16 invalid_sizes[] = { (u16)(sizeof(saved) + 1), (u16)(sizeof(saved) - 1) };
    for ( u16 size : invalid_sizes ) {
        FILE* invalid_file = tmpfile();
        if ( !invalid_file ) { passed = false; continue; }
        fwrite(&size, sizeof(size), 1, invalid_file);
        fwrite(&saved, sizeof(saved) - 2, 1, invalid_file);
        rewind(invalid_file);
        MiltonSettings unchanged = loaded;
        bool rejected = !read_milton_settings(&loaded, invalid_file);
        passed = passed && rejected && memcmp(&loaded, &unchanged, sizeof(loaded)) == 0;
        fclose(invalid_file);
    }
    MiltonInput input = {};
    input.flags = MiltonInputFlags_SAVE_FILE;
    input.mode_to_set = MiltonMode::PEN;

    binding_dispatch_action(Action_MODE_BLUR, &input, nullptr, {});
    passed = passed && input.mode_to_set == MiltonMode::BLUR && mode_is_for_drawing(input.mode_to_set);
    MiltonSettings contextual = {};
    Milton contextual_milton = {};
    contextual_milton.settings = &contextual;
    contextual_milton.current_mode = MiltonMode::PEN;
    binding_dispatch_action(Action_TOGGLE_PRESERVE_OPACITY, &input, &contextual_milton, {});
    binding_dispatch_action(Action_TOGGLE_BLUR_OPACITY_SMOOTHING, &input, &contextual_milton, {});
    passed = passed && contextual.preserve_opacity && !contextual.blur_opacity_smoothing;
    contextual_milton.current_mode = MiltonMode::BLUR;
    binding_dispatch_action(Action_TOGGLE_PRESERVE_OPACITY, &input, &contextual_milton, {});
    binding_dispatch_action(Action_TOGGLE_BLUR_OPACITY_SMOOTHING, &input, &contextual_milton, {});
    passed = passed && contextual.preserve_opacity && contextual.blur_opacity_smoothing;
    if ( !passed ) { fprintf(stderr, "Preserve opacity settings compatibility or neighboring blur/fill binding failed\n"); }
    return passed;
}

static bool
test_settings_startup_persistence()
{
    MiltonSettings saved = {};
    settings_init(&saved);
    set_default_bindings(&saved.bindings);
    saved.custom_background_color = 1;  // Explicit white must survive in dark mode.
    saved.perspective_gradient_transparency = 0.71f;
    strcpy(saved.ffmpeg_path, "C:\\Video tools\\ffmpeg.exe");
    milton_settings_save(&saved);

    Milton milton = {};
    milton_init(&milton, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    MiltonSettings loaded = {};
    settings_init(&loaded);
    bool passed = milton_settings_load(&loaded)
               && memcmp(&loaded, &saved, sizeof(saved)) == 0
               && milton_default_background_color(&loaded) == v3f{1, 1, 1};
    arena_free(&milton.canvas->arena);
    arena_free(&milton.root_arena);

    PATH_CHAR move_source[MAX_PATH] = TO_PATH_STR("settings_move_test.bin");
    platform_fname_at_config(move_source, MAX_PATH);
    FILE* move_file = platform_fopen(move_source, TO_PATH_STR("wb"));
    if ( move_file ) {
        passed = fwrite(&saved, sizeof(saved), 1, move_file) == 1 && passed;
        fclose(move_file);
        PATH_CHAR directory[MAX_PATH] = {};
        platform_fname_at_config(directory, MAX_PATH);
        passed = !platform_move_file(move_source, directory) && passed;
        move_file = platform_fopen(move_source, TO_PATH_STR("rb"));
        MiltonSettings retained = {};
        if ( move_file ) {
            passed = fread(&retained, sizeof(retained), 1, move_file) == 1
                  && memcmp(&retained, &saved, sizeof(saved)) == 0 && passed;
            fclose(move_file);
        } else { passed = false; }
        passed = platform_delete_file_at_config(TO_PATH_STR("settings_move_test.bin"),
                                                DeleteErrorTolerance_NONE) && passed;
    } else { passed = false; }

    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("saved_path");
    platform_fname_at_config(path, MAX_PATH);
    passed = platform_delete_file_at_config(TO_PATH_STR("saved_path"),
                                            DeleteErrorTolerance_OK_NOT_EXIST) && passed;
    PATH_CHAR* missing = milton_get_last_canvas_fname();
    passed = passed && missing == NULL;
    if ( missing ) { mlt_free(missing, "Strings"); }
    const u64 invalid_lengths[] = { 0, (u64)MAX_PATH + 1, 8 };
    for ( u64 length : invalid_lengths ) {
        FILE* file = platform_fopen(path, TO_PATH_STR("wb"));
        if ( !file ) { passed = false; continue; }
        fwrite(&length, sizeof(length), 1, file);
        fclose(file);
        PATH_CHAR* invalid = milton_get_last_canvas_fname();
        passed = passed && invalid == NULL;
        if ( invalid ) { mlt_free(invalid, "Strings"); }
    }
    passed = platform_delete_file_at_config(TO_PATH_STR("saved_path"),
                                            DeleteErrorTolerance_OK_NOT_EXIST) && passed;
    fprintf(passed ? stdout : stderr, "Settings survive test startup; invalid saved paths rejected: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

#if defined(_WIN32)
static bool
test_vram_stats()
{
    if ( SDL_Init(SDL_INIT_VIDEO) != 0 ) {
        fprintf(stderr, "Cannot initialize VRAM test video: %s\n", SDL_GetError());
        return false;
    }
    SDL_Window* window = SDL_CreateWindow("VRAM stats test", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if ( !context || !gl::load() ) {
        fprintf(stderr, "Cannot initialize VRAM test OpenGL: %s\n", SDL_GetError());
        if ( context ) { SDL_GL_DeleteContext(context); }
        if ( window ) { SDL_DestroyWindow(window); }
        SDL_Quit();
        return false;
    }
    GLuint texture = gl::new_color_texture(2048, 2048);
    GLuint framebuffer = gl::new_fbo(texture, 0, GL_TEXTURE_2D);
    glBindFramebufferEXT(GL_FRAMEBUFFER, framebuffer);
    glClearColor(0.25f, 0.5f, 0.75f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    u8 pixel[4];
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    SystemStats stats = {};
    platform_system_stats(&stats);
    SDL_Delay(1100);
    platform_system_stats(&stats);
    bool passed = stats.vram_total_mb > 0 && stats.vram_system_used_mb >= 0
                  && stats.vram_system_used_mb <= stats.vram_total_mb && stats.vram_used_mb > 0
                  && glGetError() == GL_NO_ERROR;
    fprintf(passed ? stdout : stderr, "VRAM system %.0f / %.0f MB, Milton %.0f MB: %s\n",
            stats.vram_system_used_mb, stats.vram_total_mb, stats.vram_used_mb, passed ? "passed" : "FAILED");
    glDeleteTextures(1, &texture);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return passed;
}
#endif

