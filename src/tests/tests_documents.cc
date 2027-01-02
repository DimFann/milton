static bool
test_legacy_resolution_migration()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Legacy resolution migration FAILED: %s\n", message); passed = false; }
    };
    Layer* layer = (Layer*)calloc(1, sizeof(Layer));
    if ( !layer ) {
        fprintf(stderr, "Legacy resolution migration FAILED: cannot allocate layer\n");
        return false;
    }
    CanvasState canvas = {};
    canvas.root_layer = layer;
    strokelist_init_bucket(&layer->strokes.root);
    CanvasView view = {};
    view.scale = 4;
    view.pan_center = {150, -250};
    view.angle = 0.25f;
    Brush brushes[2] = {};
    brushes[0].radius = 10;
    brushes[1].radius = 20;
    LayerEffect effect = {}, group_effect = {};
    effect.type = group_effect.type = LayerEffectType_BLUR;
    effect.blur.original_scale = 512;
    group_effect.blur.original_scale = 1024;
    layer->effects = &effect;
    LayerGroup parent = {}, child = {};
    parent.span = 1; child.next = &parent;
    child.effects = &group_effect;
    layer->groups = &child;
    v2l points[] = {{-100, 200}, {500, -600}};
    f32 pressures[] = {0.25f, 0.75f};
    f32 angles[] = {0.3f, 0.8f};
    Stroke stroke = {};
    stroke.points = points;
    stroke.pressures = pressures;
    stroke.angles = angles;
    stroke.num_points = 2;
    stroke.brush = default_brush();
    stroke.brush.radius = 30;
    stroke.bounding_rect = bounding_box_for_stroke(&stroke);
    push(&layer->strokes, stroke);
    Stroke* saved = get(&layer->strokes, 0);

    auto expect_unchanged_failure = [&](LegacyResolutionResult expected, const char* message) {
        CanvasView before_view = view;
        Brush before_brushes[2] = {brushes[0], brushes[1]};
        Stroke before_stroke = *saved;
        v2l before_points[] = {points[0], points[1]};
        Rect before_bucket = layer->strokes.root.bounding_rect;
        i32 before_effect = effect.blur.original_scale;
        i32 before_group_effect = group_effect.blur.original_scale;
        LegacyResolutionResult result = rescale_loaded_legacy_canvas(&canvas, &view, brushes, 2);
        check(result == expected && memcmp(&view, &before_view, sizeof(view)) == 0
              && brush_equal(brushes[0], before_brushes[0])
              && brush_equal(brushes[1], before_brushes[1])
              && memcmp(saved, &before_stroke, sizeof(*saved)) == 0
              && memcmp(points, before_points, sizeof(points)) == 0
              && memcmp(&layer->strokes.root.bounding_rect, &before_bucket, sizeof(Rect)) == 0
              && effect.blur.original_scale == before_effect
              && group_effect.blur.original_scale == before_group_effect, message);
    };

    points[1].x = INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "point overflow must not partially migrate");
    points[1].x = INT64_MAX / LEGACY_RESOLUTION_FACTOR;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "expanded stroke bounds must fit");
    points[1].x = 500;
    points[1].y = INT64_MIN / LEGACY_RESOLUTION_FACTOR - 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "negative point overflow must not partially migrate");
    points[1].y = -600;
    StrokeBucket* second = (StrokeBucket*)calloc(1, sizeof(StrokeBucket));
    if ( second ) {
        for ( int i = 1; i < STROKELIST_BUCKET_COUNT; ++i ) { layer->strokes.root.data[i] = *saved; }
        v2l distant = {INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1, 0};
        second->data[0] = *saved;
        second->data[0].points = &distant;
        second->data[0].num_points = 1;
        layer->strokes.root.next = second;
        layer->strokes.count = STROKELIST_BUCKET_COUNT + 1;
        expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "later bucket overflow must not partially migrate");
        layer->strokes.root.next = NULL;
        layer->strokes.count = 1;
        free(second);
    } else {
        check(false, "cannot allocate second test bucket");
    }
    view.pan_center.y = INT64_MIN / LEGACY_RESOLUTION_FACTOR - 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "camera overflow must not partially migrate");
    view.pan_center.y = -250;
    view.scale = INT32_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "renderer scale overflow must not partially migrate");
    view.scale = 4;
    brushes[1].radius = INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "tool radius overflow must not partially migrate");
    brushes[1].radius = 20;
    saved->brush.radius = INT64_MAX / LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "stroke radius overflow must not partially migrate");
    saved->brush.radius = 30;
    group_effect.blur.original_scale = INT32_MAX / (i32)LEGACY_RESOLUTION_FACTOR + 1;
    expect_unchanged_failure(LegacyResolution_OUT_OF_RANGE, "nested blur overflow must not partially migrate");
    group_effect.blur.original_scale = 1024;
    canvas.redo_stack.count = 1;
    expect_unchanged_failure(LegacyResolution_NOT_FRESHLY_LOADED, "redo state must prevent migration");
    canvas.redo_stack.count = 0;
    saved->render_handle = 1;
    expect_unchanged_failure(LegacyResolution_NOT_FRESHLY_LOADED, "cooked geometry must prevent migration");
    saved->render_handle = 0;

    check(rescale_loaded_legacy_canvas(&canvas, &view, brushes, 2) == LegacyResolution_OK,
          "representable drawing must migrate");
    check(view.scale == 1024 && view.pan_center.x == 38400 && view.pan_center.y == -64000
          && view.angle == 0.25f && brushes[0].radius == 2560 && brushes[1].radius == 5120,
          "camera and tool brush conversion");
    check(points[0].x == -25600 && points[0].y == 51200
          && points[1].x == 128000 && points[1].y == -153600
          && saved->brush.radius == 7680 && pressures[0] == 0.25f && angles[1] == 0.8f,
          "stroke geometry must scale without changing pressure or tilt");
    Rect bounds = bounding_box_for_stroke(saved);
    check(memcmp(&saved->bounding_rect, &bounds, sizeof(Rect)) == 0
          && memcmp(&layer->strokes.root.bounding_rect, &bounds, sizeof(Rect)) == 0,
          "stroke and bucket bounds must be rebuilt");
    check(effect.blur.original_scale == 131072 && group_effect.blur.original_scale == 262144,
          "layer and nested group blur scales must be converted");

    view.scale = 4;
    view.pan_center = {};
    points[0] = {INT64_MIN / LEGACY_RESOLUTION_FACTOR + 30, 0};
    points[1] = {INT64_MAX / LEGACY_RESOLUTION_FACTOR - 30, 0};
    saved->brush.radius = 30;
    effect.blur.original_scale = 512;
    group_effect.blur.original_scale = 1024;
    check(rescale_loaded_legacy_canvas(&canvas, &view, brushes, 2) == LegacyResolution_OK
          && saved->bounding_rect.left == INT64_MIN
          && saved->bounding_rect.right == INT64_MAX - 255,
          "representable bounds at both signed limits must migrate exactly");
    free(layer);
    fprintf(passed ? stdout : stderr, "Atomic legacy coordinate migration: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_deep_zoom_documents()
{
    bool passed = true;
    auto check = [&](bool condition, const char* message) {
        if ( !condition ) { fprintf(stderr, "Deep zoom documents FAILED: %s\n", message); passed = false; }
    };
    Milton source = {}, restored = {};
    milton_init(&source, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    milton_init(&restored, 320, 320, 1, NULL, MiltonInit_FOR_TEST);
    check(source.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && source.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
          && source.view->scale == milton_initial_scale(&source)
          && fabs(milton_zoom_level(&source, source.view->scale) - 2.0) < 0.001
          && milton_min_scale(&source) == MINIMUM_SCALE
          && milton_max_scale(&source) == (i64)VIEW_SCALE_LIMIT * MLT_RESOLUTION_DEEP,
          "new documents must use deep coordinates, limits and the default zoom level setting");
    source.settings->default_zoom_level = 5.0f;
    milton_reset_canvas_and_set_default(&source);
    check(fabs(milton_zoom_level(&source, source.view->scale) - 5.0) < 0.001,
          "new documents must follow a changed default zoom level setting");
    source.settings->default_zoom_level = 1000.0f;
    check(milton_initial_scale(&source) == milton_max_scale(&source),
          "default zoom levels beyond the limit must clamp to the farthest zoom");
    source.settings->default_zoom_level = 2.0f;

    PATH_CHAR* path = TO_PATH_STR("TEST_deep_zoom_legacy.mlt");
    PATH_CHAR* backup = TO_PATH_STR("TEST_deep_zoom_legacy.pre-deep-zoom.mlt");
    persist_remove_file(backup);
    source.persist->mlt_file_path = path;
    restored.persist->mlt_file_path = path;
    v2l saved_points[2] = {{-100, 200}, {500, -600}};
    auto write_legacy = [&](v2l second, bool before_tilt = false) {
        milton_reset_canvas_and_set_default(&source);
        source.persist->mlt_file_path = path;
        source.persist->coordinate_resolution = MLT_RESOLUTION_LEGACY;
        source.persist->mlt_binary_version = MLT_VERSION_TILT;
        source.view->scale = MILTON_DEFAULT_SCALE;
        for ( int i = 0; i < BrushEnum_COUNT; ++i ) {
            source.brushes[i].radius = source.brush_sizes[i] * MILTON_DEFAULT_SCALE;
        }
        Stroke stroke = {};
        stroke.brush = default_brush();
        stroke.brush.radius = 10 * MILTON_DEFAULT_SCALE;
        stroke.num_points = 2;
        stroke.points = arena_alloc_array(&source.canvas->arena, 2, v2l);
        stroke.pressures = arena_alloc_array(&source.canvas->arena, 2, f32);
        saved_points[1] = second;
        stroke.points[0] = saved_points[0];
        stroke.points[1] = saved_points[1];
        stroke.pressures[0] = stroke.pressures[1] = 1.0f;
        stroke.layer_id = source.canvas->working_layer->id;
        stroke.id = source.canvas->stroke_id_count++;
        stroke.bounding_rect = bounding_box_for_stroke(&stroke);
        v2l mask_points[] = {{-50, -50}, {50, -50}, {0, 50}};
        v2l outer_points[] = {{-60, -60}, {60, -60}, {60, 60}, {-60, 60}};
        StrokeMask* outer = stroke_mask_create(outer_points, 4);
        push(&source.canvas->masks, outer);
        StrokeMask* triangle = stroke_mask_create(mask_points, 3);
        stroke.mask = stroke_mask_chain(triangle, true, outer);
        stroke_mask_free(triangle);
        push(&source.canvas->masks, stroke.mask);
        layer::layer_push_stroke(source.canvas->working_layer, stroke);
        ViewBookmark bookmark = {};
        strcpy(bookmark.name, "Legacy spot");
        bookmark.center = {30, -40};
        bookmark.scale = 7;
        bookmark.angle = 0.5f;
        bookmark.flipped = 1;
        push(&source.canvas->bookmarks, bookmark);
        push(&source.canvas->flight_path, FlightPathKeyframe{0.0, {30, -40}, 7, 0.5f, 1, 1});
        source.flight_path->duration = 5.0;
        source.flight_path->loop = true;
        source.flags &= ~MiltonStateFlags_LAST_SAVE_FAILED;
        milton_save(&source);
        if (source.flags & MiltonStateFlags_LAST_SAVE_FAILED) { return false; }
        // Recreate a one-layer v13 fixture by removing the v23 wrapper, timeline
        // settings and empty row. The application only writes the current format.
        FILE* file = platform_fopen(path,TO_PATH_STR("rb"));
        if (!file) { return false; }
        std::vector<u8> bytes;
        for (int c; (c=fgetc(file))!=EOF;) { bytes.push_back((u8)c); }
        fclose(file);
        const size_t settings = 3*4+sizeof(CanvasView)+2*4;
        const size_t row = settings+12*4+3*4+strlen(source.canvas->root_layer->name)+1;
        if (bytes.size() < row+4) { return false; }
        if (before_tilt) {
            // Version 12 ends the stroke after its layer ID, without an angle count.
            const size_t brush = row + 4 /* empty animation row */ + 4 /* stroke count */;
            const size_t angles = brush + 4 + sizeof(PersistBrushV13) + sizeof(stroke.flags) + 4
                                + 2*(sizeof(v2l)+sizeof(f32)) + sizeof(stroke.layer_id);
            if (bytes.size() < angles+4) return false;
            bytes.erase(bytes.begin()+angles,bytes.begin()+angles+4);
            u32 version = 12;
            memcpy(bytes.data()+8,&version,sizeof(version));
        }
        bytes.erase(bytes.begin()+row,bytes.begin()+row+4);
        bytes.erase(bytes.begin()+settings,bytes.begin()+settings+12*4);
        bytes.erase(bytes.begin()+4,bytes.begin()+8);
        file = platform_fopen(path,TO_PATH_STR("wb"));
        if (!file) { return false; }
        const bool written = fwrite(bytes.data(),1,bytes.size(),file)==bytes.size();
        return fclose(file)==0 && written;
    };
    auto header_version = [&]() {
        u32 header[3] = {};
        FILE* file = platform_fopen(path, TO_PATH_STR("rb"));
        bool ok = file && fread(header, sizeof(u32), 2, file) == 2;
        if ( file ) { fclose(file); }
        return ok ? header[1] : 0u;
    };

    PATH_CHAR animation_backup[]=TO_PATH_STR("TEST_deep_zoom_legacy.pre-animation.mlt");
    check(write_legacy({500,-600},true) && header_version()==12,"write pre-tilt drawing");
    milton_load(&restored,false,false);
    auto legacy_intact = [&]() {
        auto* layer = restored.canvas->working_layer;
        if (!layer || layer->strokes.count!=1) return false;
        auto* stroke = get(&layer->strokes,0);
        return restored.persist->mlt_binary_version==MLT_VERSION_TILT &&
               restored.persist->coordinate_resolution==MLT_RESOLUTION_LEGACY &&
               !stroke->angles && stroke->num_points==2 && stroke->points[1].y==-600;
    };
    check(legacy_intact() && header_version()==12,"decode v12 without rewriting the file on open");
    check(milton_save(&restored)>0 && header_version()==MLT_VERSION_ANIMATION &&
          ExistingDrawing(path).version==MLT_VERSION_TILT,"save a v12 drawing with a supported base layout");
    milton_load(&restored,false,false);
    check(legacy_intact(),"reopen upgraded pre-tilt drawing");
    persist_remove_file(animation_backup);

    // Representable legacy drawings upgrade in place after a byte-identical backup.
    check(write_legacy({500, -600}) && header_version() == MLT_VERSION_TILT, "write legacy drawing");
    milton_load(&restored, false);
    Stroke* loaded = restored.canvas->working_layer->strokes.count
                     ? get(&restored.canvas->working_layer->strokes, 0) : NULL;
    const i64 deep = MLT_RESOLUTION_DEEP;
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && restored.persist->mlt_binary_version == MLT_VERSION_WIDE_BRUSH
          && restored.view->scale == (i64)MILTON_DEFAULT_SCALE * deep
          && loaded && loaded->points[1].x == 500 * deep
          && loaded->points[1].y == -600 * deep
          && loaded->brush.radius == 10 * MILTON_DEFAULT_SCALE * deep
          && milton_max_scale(&restored) == (i64)VIEW_SCALE_LIMIT * MLT_RESOLUTION_DEEP,
          "legacy drawing must upgrade to deep coordinates");
    EditorScene scene{};
    check(editor_scene(restored.canvas,*restored.view,scene) && scene.document.size() == 1
          && scene.document.stroke(0).samples.size() == 2
          && scene.document.stroke(0).samples[1].point.x == 500*deep
          && scene.document.stroke(0).masks.size() == 2
          && scene.document.stroke(0).masks[0].inverted
          && !scene.document.stroke(0).masks[1].inverted
          && scene.document.stroke(0).masks[1].points[0].x == -60*deep
          && scene.view.units_per_pixel == restored.view->scale,
          "framework must read the loaded MLT scene with its mask and deep coordinates");
    check(restored.canvas->bookmarks.count == 1
          && strcmp(restored.canvas->bookmarks[0].name, "Legacy spot") == 0
          && restored.canvas->bookmarks[0].center == v2l{30 * deep, -40 * deep}
          && restored.canvas->bookmarks[0].scale == 7 * deep
          && restored.canvas->bookmarks[0].angle == 0.5f && restored.canvas->bookmarks[0].flipped == 1,
          "view bookmarks must load and upgrade with the drawing");
    check(restored.canvas->flight_path.count == 1
          && restored.canvas->flight_path[0].center == v2l{30 * deep, -40 * deep}
          && restored.canvas->flight_path[0].scale == 7 * deep
          && restored.canvas->flight_path[0].angle == 0.5f
          && restored.canvas->flight_path[0].flipped == 1
          && restored.canvas->flight_path[0].flythrough == 1
          && restored.flight_path->duration == 5.0 && restored.flight_path->loop,
          "flight path keyframes must load and upgrade with the drawing");
    check(loaded && loaded->mask && loaded->mask->count == 3
          && loaded->mask->points[2] == v2l{0, 50 * deep} && loaded->mask->bounds.left == -50 * deep
          && loaded->mask->inverted && loaded->mask->depth == 2 && loaded->mask->parent
          && !loaded->mask->parent->inverted && loaded->mask->parent->points[0] == v2l{-60 * deep, -60 * deep}
          && restored.canvas->masks.count == 2,
          "stroke selection mask chains must load and upgrade with the drawing");
    check(persist_path_exists(backup), "upgrade must back up the legacy file");
    milton_load(&restored, false);
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP && persist_files_equal(path, backup)
          && !persist_path_exists(TO_PATH_STR("TEST_deep_zoom_legacy.pre-deep-zoom-2.mlt")),
          "reopening an unsaved upgrade must reuse its identical backup");
    milton_save(&restored);
    check(header_version() == MLT_VERSION_ANIMATION && ExistingDrawing(path).version==MLT_VERSION_WIDE_BRUSH &&
          persist_files_equal(backup,animation_backup),"upgrade static files to MLT 23 and preserve the original");
    persist_remove_file(animation_backup);
    milton_load(&restored, false);
    loaded = get(&restored.canvas->working_layer->strokes, 0);
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_DEEP
          && loaded->points[1].x == 500 * deep
          && restored.canvas->bookmarks.count == 1
          && restored.canvas->flight_path.count == 1
          && restored.canvas->flight_path[0].center == v2l{30 * deep, -40 * deep}
          && restored.canvas->flight_path[0].flythrough == 1
          && restored.canvas->bookmarks[0].center == v2l{30 * deep, -40 * deep}
          && loaded->mask && loaded->mask->points[0] == v2l{-50 * deep, -50 * deep}
          && loaded->mask->inverted && loaded->mask->parent
          && loaded->mask->parent->points[2] == v2l{60 * deep, 60 * deep},
          "saved deep drawing must reload without another upgrade");
    persist_remove_file(backup);

    // Keep one logical stroke across multiple GL index pages and MLT I/O.
    loaded->num_points=32771;
    loaded->points=arena_alloc_array(&restored.canvas->arena,loaded->num_points,v2l);
    loaded->pressures=arena_alloc_array(&restored.canvas->arena,loaded->num_points,f32);
    loaded->angles=arena_alloc_array(&restored.canvas->arena,loaded->num_points,f32);
    for (int i=0;i<loaded->num_points;++i) {
        loaded->points[i]={i,2*i};
        loaded->pressures[i]=.75f;
        loaded->angles[i]=.5f;
    }
    loaded->bounding_rect=bounding_box_for_stroke(loaded);
    check(milton_save(&restored)>0,"write extended geometry");
    milton_load(&restored,false);
    loaded=get(&restored.canvas->working_layer->strokes,0);
    check(restored.canvas->working_layer->strokes.count==1 && loaded->num_points==32771
          && loaded->points[32770]==v2l{32770,65540} && loaded->pressures[16385]==.75f
          && loaded->angles[32770]==.5f && loaded->mask,"extended geometry survives reload");

    PATH_CHAR compact_backup[]=TO_PATH_STR("TEST_deep_zoom_legacy.pre-compact.mlt");
    check(header_version()==MLT_VERSION_ANIMATION && ExistingDrawing(path).compact && persist_path_exists(compact_backup),
          "extended geometry upgrades with a backup");
    persist_remove_file(compact_backup);

    check(restored.canvas->animation && !restored.canvas->working_layer->animated(),"static after reload");
    restored.canvas->animation->fps = 30;
    check(milton_save(&restored)>0 && header_version()==MLT_VERSION_ANIMATION && ExistingDrawing(path).compact,
          "settings alone should preserve compact geometry in an animation drawing");
    check(!persist_path_exists(animation_backup),"saving timeline settings is not another format upgrade");
    milton_load(&restored,false);
    check(restored.canvas->animation && restored.canvas->animation->fps == 30 &&
          restored.canvas->working_layer->strokes.count == 1 &&
          get(&restored.canvas->working_layer->strokes,0)->num_points == 32771,
          "compact drawing and timeline settings survive reload");
    auto* painted = restored.canvas->working_layer;
    animation_convert_layer(&restored,painted);
    const auto& converted = restored.canvas->animation->keys[painted->id];
    check(painted->animated() && converted.size()==1 && converted[0].filled &&
          converted[0].start==0 && converted[0].end==24 && painted->strokes.count==1,
          "conversion keeps artwork and starts with a block spanning playback");
    animation_convert_layer(&restored,painted);
    check(!painted->animated() && converted.empty() && painted->strokes.count==1,
          "converting back keeps strokes and clears frame blocks");
    milton_save(&restored);
    milton_load(&restored,false);
    painted = restored.canvas->working_layer;
    if (restored.canvas->history.count>=2 && restored.canvas->animation) {
        auto& c = *restored.canvas;
        check(!painted->animated() && milton_apply_animation_row(&c,pop(&c.history),false) &&
              painted->animated() && c.animation->keys[painted->id].size()==1,
              "undo conversion after reopening");
        check(milton_apply_animation_row(&c,pop(&c.redo_stack),true) && !painted->animated() &&
              c.animation->keys[painted->id].empty(),"redo conversion after reopening");
    } else { check(false,"conversion history survives saving"); }

    animation_convert_layer(&restored,painted);
    auto& timeline_art = *restored.canvas->animation;
    auto& holds = timeline_art.keys[painted->id];
    auto original = holds;
    timeline_art.seek(4);
    int from = timeline_art.split_frame(false);
    milton_commit_animation_row(&restored,original);
    if (from >= 0 && holds.size()==2) {
        animation_copy_artwork(&restored,painted,from,holds[1].cel);
        animation_sync_artwork(restored.canvas);
        check(painted->strokes.count==2 && !painted->shows(*painted->strokes[0]) &&
              painted->shows(*painted->strokes[1]) && painted->strokes[0]->points!=painted->strokes[1]->points &&
              peek(&restored.canvas->history)->type==HistoryElement_STROKE_ADD_JOINED,
              "split copies independent artwork in one history step");
        timeline_art.seek(8);
        original = holds;
        timeline_art.split_frame(true);
        milton_commit_animation_row(&restored,original);
        animation_sync_artwork(restored.canvas);
        check(!painted->shows(*painted->strokes[0]) && !painted->shows(*painted->strokes[1]),
              "blank split hides both earlier drawings");
        milton_save(&restored);
        milton_load(&restored,false);
        painted = restored.canvas->working_layer;
        auto* saved = restored.canvas->animation;
        check(saved && saved->frame==8 && painted->strokes.count==2 &&
              painted->active_cel==saved->keys[painted->id].back().cel &&
              saved->next_cel>painted->active_cel,"save and restore active blank and artwork IDs");
        if (saved && painted->strokes.count==2) {
            saved->seek(7);
            animation_sync_artwork(restored.canvas);
            check(!painted->shows(*painted->strokes[0]) && painted->shows(*painted->strokes[1]),
                  "reopened hold exposes only its own drawing");
            saved->seek(0);
            animation_sync_artwork(restored.canvas);
            check(painted->shows(*painted->strokes[0]) && !painted->shows(*painted->strokes[1]),
                  "first drawing survives split and reload");
        }
    } else { check(false,"split converted drawing"); }

    // Geometry that cannot be multiplied stays legacy, untouched and without a backup.
    v2l distant = {INT64_MAX / deep + 1, 0};
    check(write_legacy(distant), "write out-of-range legacy drawing");
    milton_load(&restored, false);
    check(!restored.canvas->animation && !restored.canvas->working_layer->animated(),
          "older files must load as static and not inherit the last timeline");
    loaded = restored.canvas->working_layer->strokes.count
             ? get(&restored.canvas->working_layer->strokes, 0) : NULL;
    check(restored.persist->coordinate_resolution == MLT_RESOLUTION_LEGACY
          && restored.view->scale == MILTON_DEFAULT_SCALE
          && loaded && loaded->points[1].x == distant.x && loaded->points[0].x == -100
          && milton_max_scale(&restored) == VIEW_SCALE_LIMIT
          && milton_default_scale(&restored) == MILTON_DEFAULT_SCALE
          && !persist_path_exists(backup),
          "out-of-range drawing must open unchanged in legacy mode");
    milton_save(&restored);
    check(header_version()==MLT_VERSION_ANIMATION && ExistingDrawing(path).version==MLT_VERSION_TILT,
          "keep unrepresentable coordinates in the legacy encoding within MLT 23");
    persist_remove_file(animation_backup);

    persist_remove_file(path);
    milton_reset_canvas_and_set_default(&source);
    source.persist->mlt_file_path = path;
    const int bottom = source.canvas->working_layer->id;
    source.canvas->working_layer->flags |= LayerFlags_ANIMATION;
    milton_new_layer(&source);
    const int top = source.canvas->working_layer->id;
    source.canvas->working_layer->flags |= LayerFlags_ANIMATION;
    milton_new_layer(&source);
    const int still = source.canvas->working_layer->id;
    milton_new_layer(&source);
    const int empty = source.canvas->working_layer->id;
    source.canvas->working_layer->flags = LayerFlags_ANIMATION;
    source.canvas->animation = new AnimationTimeline;
    auto& timeline = *source.canvas->animation;
    timeline.layer = bottom;
    timeline.keys[bottom] = {{0,3,false,true,true},{7,15,true},{153,161,true,true}};
    milton_commit_animation_row(&source,{{0,3,false},{7,15,true,true,true}});
    timeline.keys[top] = {{4,7,true},{7,9,false}};
    timeline.keys[999] = {{5,9,true}}; // Removed layer
    timeline.length = 200;
    timeline.zoom = 1.75f;
    timeline.onions.enabled = true;
    timeline.onions.previous = 3;
    timeline.onions.next = 0;
    timeline.onions.previous_color = {0.6f,0.3f,0.9f};
    timeline.onions.next_color = {0.7f,0.8f,0.2f};
    timeline.scroll_x = 2.25f;
    timeline.scroll_y = 0.5f;
    int previous_range = timeline.range_value();
    timeline.set_range_start(5);
    milton_commit_animation_range(&source,previous_range);
    previous_range = timeline.range_value();
    timeline.set_range_end(46);
    milton_commit_animation_range(&source,previous_range);
    timeline.fps = 17;
    timeline.loop = false;
    timeline.new_length = 6;
    timeline.seek(12);
    timeline.edit_cell = 153;
    timeline.playing = true;
    timeline.keys[bottom][0].drag_index = 7;
    milton_prepare_save(&source);
    timeline.keys[bottom].clear();
    check(milton_write_canvas(&source)>0 && header_version()==MLT_VERSION_ANIMATION,
          "write a snapshot independent of later UI edits");
    milton_load(&restored,false);
    auto check_timeline = [&]() {
        auto* t = restored.canvas->animation;
        if (!t || t->keys.size()!=4 || t->keys[bottom].size()!=3 || t->keys[top].size()!=2) {
            check(false,"animation rows belong only to live layers");
            return;
        }
        auto* root = restored.canvas->root_layer;
        check(layer::get_by_id(root,bottom)->animated() && layer::get_by_id(root,top)->animated() &&
              !layer::get_by_id(root,still)->animated() && layer::get_by_id(root,empty)->flags==LayerFlags_ANIMATION &&
              t->keys[still].empty() && t->keys[empty].empty(),"layer type survives independently of visibility and rows");
        check(t->onions == timeline.onions,"onion colors, counts and visibility survive reopening");
        const auto& a = t->keys[bottom];
        const auto& b = t->keys[top];
        check(a[0].start==0 && a[0].end==3 && !a[0].filled && a[0].selected && a[0].anchor &&
              a[1].start==7 && a[1].end==15 && a[1].filled && !a[1].selected &&
              a[2].start==153 && a[2].end==161 && a[2].filled && a[2].selected && !a[2].anchor &&
              b[0].start==4 && b[0].end==7 && b[0].filled && b[1].start==7 && b[1].end==9 && !b[1].filled,
              "frame positions, gaps, content flags and disjoint selection survive reload");
        check(t->same_controls(timeline) && t->frame==12 && t->edit_cell==153 && t->layer==bottom &&
              t->length==200 && t->scroll_x==2.25f && t->scroll_y==0.5f &&
              !t->playing && a[0].drag_index==-1 && t->handle==AnimationTimeline::NoDrag,
              "restore settings and playhead without resuming playback or drags");
    };
    check_timeline();
    auto& history = restored.canvas->history;
    if (restored.canvas->animation && history.count == 3 && history[0].type == HistoryElement_ANIMATION_ROW &&
        history[1].type == HistoryElement_ANIMATION_RANGE && history[2].type == HistoryElement_ANIMATION_RANGE) {
        auto& t = *restored.canvas->animation;
        milton_apply_animation_range(restored.canvas,pop(&history),false);
        check(t.playback_start==5 && t.playback_end==24,"undo end after reopen");
        milton_apply_animation_range(restored.canvas,pop(&history),false);
        check(t.playback_start==0 && t.playback_end==24,"undo start after reopen");
        check(milton_apply_animation_row(restored.canvas,pop(&history),false) &&
              t.keys[bottom].size()==2 && t.keys[bottom][1].anchor && t.keys[top].size()==2,
              "undo a frame edit after reopen without changing the other layer");
        check(milton_apply_animation_row(restored.canvas,pop(&restored.canvas->redo_stack),true),
              "redo a frame edit after reopen");
        milton_apply_animation_range(restored.canvas,pop(&restored.canvas->redo_stack),true);
        milton_apply_animation_range(restored.canvas,pop(&restored.canvas->redo_stack),true);
        check(t.same_controls(timeline),"redo both range changes without affecting other controls");
    } else { check(false,"preserve playback range history"); }
    check(milton_save(&restored)>0,"save again without opening the panel");
    milton_load(&restored,false);
    check_timeline();
    milton_reset_canvas_and_set_default(&source);
    milton_reset_canvas_and_set_default(&restored);
    check(!source.canvas->animation && !restored.canvas->animation,"new drawings start without animation");
    if (FILE* bad = tmpfile()) {
        const i32 overlapping[] = {2, 0,5,1, 4,8,0};
        fwrite(overlapping,sizeof(overlapping),1,bad);
        rewind(bad);
        AnimationDocument invalid;
        u32 remaining = max_animation_blocks;
        check(!read_animation_row(bad,invalid,0,remaining),"reject overlapping animation blocks");
        fclose(bad);
    } else { check(false,"temporary file for invalid animation data"); }
    persist_remove_file(path);
    persist_remove_file(backup);
    arena_free(&source.root_arena);
    arena_free(&restored.root_arena);
    fprintf(passed ? stdout : stderr, "Deep zoom defaults, upgrade backup and legacy fallback: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_five_point_strokes()
{
    bool passed = true;
    for ( i32 transform = 0; transform < 3; ++transform ) {
        CanvasView view = {};
        view.scale = transform == 0 ? 1 : 1024;
        view.angle = transform == 0 ? 0.0f : 300.0f * kPi / 180.0f;
        view.flipped = transform == 2;
        view.pan_center = {(i64)1 << 55, -((i64)1 << 55)};
        view.zoom_center = {400, 300};
        for ( i32 sample_index = 0; sample_index < 4; ++sample_index ) {
            for ( i32 guide = 0; guide < 3; ++guide ) {
                for ( i32 direction = -1; direction <= 1; direction += 2 ) {
                    Milton milton = {};
                    CanvasState canvas = {};
                    MiltonGui gui = {};
                    MiltonSettings settings = {};
                    v2l points[65] = {};
                    f32 pressures[65] = {};
                    milton.view = &view;
                    milton.canvas = &canvas;
                    milton.gui = &gui;
                    milton.settings = &settings;
                    milton.current_mode = MiltonMode::PEN;
                    milton.working_stroke.points = points;
                    milton.working_stroke.pressures = pressures;
                    gui.scale = 1.0f;
                    PerspectiveState* perspective = &canvas.perspective;
                    perspective->enabled = perspective->snap = perspective->initialized = true;
                    perspective->mode = PerspectiveMode_5_POINT;
                    settings.perspective_snap_sample_index = sample_index;
                    perspective->points[0] = raster_to_canvas(&view, {400, 300});
                    perspective->five_point_radius = raster_to_canvas(&view, {1000, 300});
                    const v2l origin = raster_to_canvas(&view, {560, 460});
                    PerspectiveFisheyeCurve curve = {};
                    if ( guide > 0 && !perspective_fisheye_curve(
                             &view, perspective->points[0], perspective->five_point_radius,
                             origin, guide - 1, 0.0f, 0.0f, &curve) ) {
                        return false;
                    }
                    double start_parameter = 0.0;
                    double best_distance = DBL_MAX;
                    for ( i32 i = 0; guide > 0 && i <= 4096; ++i ) {
                        const double t = (double)i / 4096;
                        const v2f p = perspective_fisheye_curve_point(curve, t);
                        const double distance = magnitude(p - v2f{560, 460});
                        if ( distance < best_distance ) {
                            best_distance = distance;
                            start_parameter = t;
                        }
                    }
                    v2l expected[65] = {};
                    for ( i32 i = 0; i <= 64; ++i ) {
                        v2f p = {};
                        v2f noise_axis = {};
                        if ( guide == 0 ) {
                            p = v2f{560, 460} + v2f{1, 1} * (direction * i * 6.0f);
                            noise_axis = normalized(v2f{-1, 1});
                        } else {
                            const double end = direction > 0 ? 0.98 : 0.02;
                            const double t = start_parameter + (end - start_parameter) * i / 64;
                            p = perspective_fisheye_curve_point(curve, t);
                            noise_axis = normalized(p - curve.center);
                        }
                        expected[i] = {(i64)llround(p.x), (i64)llround(p.y)};
                        const v2f noisy = p + noise_axis * (i > 0 ? 3.0f : 0.0f);
                        MiltonInput input = {};
                        input.input_count = 1;
                        input.points[0] = i == 0 ? v2l{560, 460}
                            : v2l{(i64)llround(noisy.x), (i64)llround(noisy.y)};
                        input.pressures[0] = NO_PRESSURE_INFO;
                        milton_stroke_input(&milton, &input);
                    }
                    bool ok = gui.perspective_snap_active
                              && gui.perspective_snap_point == guide
                              && milton.working_stroke.num_points == 65;
                    for ( i32 i = 0; ok && i <= 64; ++i ) {
                        const v2l raster = canvas_to_raster(&view, points[i]);
                        const double dx = canvas_coordinate_difference(raster.x, expected[i].x);
                        const double dy = canvas_coordinate_difference(raster.y, expected[i].y);
                        ok &= dx*dx + dy*dy <= 9.0;
                    }
                    if ( !ok ) {
                        fprintf(stderr, "Five-point stroke FAILED: transform %d, sample %d, guide %d, direction %d, selected %d\n",
                                transform, sample_index, guide, direction, gui.perspective_snap_point);
                    }
                    passed &= ok;
                }
            }
        }
    }
    fprintf(passed ? stdout : stderr, "Five-point arc and center-ray stroke snapping: %s\n",
            passed ? "passed" : "FAILED");
    return passed;
}

static bool
test_canvas_precision()
{
    v2l projected = {};
    bool perspective_ok = perspective_project_to_line({0, 0}, {10, 10}, {20, 0}, &projected)
                          && projected == v2l{10, 10};
    perspective_ok &= perspective_project_to_line({0, 0}, {10, 10}, {-10, -10}, &projected)
                       && projected == v2l{-10, -10};
    perspective_ok &= !perspective_project_to_line({5, 5}, {5, 5}, {10, 10}, &projected)
                       && projected == v2l{-10, -10};
    perspective_ok &= perspective_motion_snaps({0, 0}, {100, 100}, {110, 110}, 2.0)
                      && perspective_motion_snaps({0, 0}, {100, 100}, {90, 90}, 2.0)
                      && perspective_motion_snaps({0, 0}, {100, 100}, {92, 88}, 2.0)
                      && !perspective_motion_snaps({0, 0}, {100, 100}, {80, 120}, 2.0)
                      && !perspective_motion_snaps({0, 0}, {100, 100}, {100, 101}, 2.0);
    const v2l controls[2] = {{0, 0}, {200, 0}};
    perspective_ok &= perspective_select_snap_point(controls, 2, {100, 100}, {150, 50}, 2.0) == 1
                      && perspective_select_snap_point(controls, 2, {100, 100}, {50, 50}, 2.0) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {100, 110}, 2.0) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {102, 101}, 2.0) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {102, 99}, 2.0) == 1
                      && perspective_select_snap_point(controls, 2, {100, 100}, {110, 102},
                                                       2.0, 0.5f) == 0
                      && perspective_select_snap_point(controls, 2, {100, 100}, {110, 102},
                                                       2.0, 1.0f) == 1;
    CanvasView rotated = {};
    rotated.scale = 1024;
    rotated.zoom_center = {400, 300};
    rotated.angle = 300.0f * 3.14159265358979323846f / 180.0f;
    rotated.pan_center = {10000, -10000};
    v2l rotated_controls[2], rotated_origin, rotated_point;
    perspective_ok &= try_raster_to_canvas_with_scale(&rotated, {100, 100}, rotated.scale,
                                                      &rotated_controls[0])
                      && try_raster_to_canvas_with_scale(&rotated, {700, 100}, rotated.scale,
                                                         &rotated_controls[1])
                      && try_raster_to_canvas_with_scale(&rotated, {400, 350}, rotated.scale,
                                                         &rotated_origin)
                      && try_raster_to_canvas_with_scale(&rotated, {410, 352}, rotated.scale,
                                                         &rotated_point)
                      && perspective_select_snap_point(rotated_controls, 2, rotated_origin,
                                                       rotated_point, 2.0, 1.0f, &rotated) == 1;
    v2l scaled_controls[2] = {{10000, 20000}, {600000, 20000}};
    perspective_ok &= perspective_select_snap_point(scaled_controls, 2, {310000, 420000},
                                                    {315000, 400000}, 16000.0, 0.5f) >= 0;
    CanvasView fisheye_view = {};
    fisheye_view.size = sizeof(fisheye_view);
    fisheye_view.scale = 1;
    v2l horizontal_target = {}, curved_horizontal = {}, vertical_target = {};
    perspective_ok &= perspective_project_to_fisheye(&fisheye_view, {400, 300}, {500, 300}, {450, 350},
                                                     {500, 300}, 0, 0.0f, 0.0f, &horizontal_target)
                      && perspective_project_to_fisheye(&fisheye_view, {400, 300}, {500, 300},
                                                        {450, 350}, {600, 370},
                                                        0, 0.0f, 0.0f, &curved_horizontal)
                      && perspective_project_to_fisheye(&fisheye_view, {400, 300}, {500, 300},
                                                        {450, 350}, {400, 400},
                                                        1, 0.0f, 0.0f, &vertical_target)
                      && horizontal_target == v2l{500, 300}
                      && vertical_target == v2l{400, 400}
                      && curved_horizontal.y != 350;
    PerspectiveFisheyeCurve frozen_curve = {};
    v2l frozen_projection = {};
    perspective_ok &= perspective_fisheye_curve(&fisheye_view, {400, 300}, {500, 300},
                                                {450, 350}, 0, 0.0f, 0.0f, &frozen_curve)
                      && perspective_project_to_fisheye_curve(&fisheye_view, frozen_curve,
                                                              {470, 370}, 0.5, &frozen_projection)
                      && perspective_project_to_fisheye_curve(&fisheye_view, frozen_curve,
                                                              frozen_projection, 0.5,
                                                              &frozen_projection);
    PerspectiveFisheyeCurve boundary_curve = {};
    if ( perspective_fisheye_curve(&fisheye_view, {400, 300}, {500, 300},
                                   {450, 350}, 0, 0.0f, 0.0f, &boundary_curve) ) {
        for ( i32 sample = 0; sample <= 32; ++sample ) {
            const v2f p = perspective_fisheye_curve_point(boundary_curve, (double)sample / 32.0);
            perspective_ok &= magnitude(p - v2f{400, 300}) <= 100.001f;
        }
    } else {
        perspective_ok = false;
    }
    v2f vertical = {};
    v2l vertical_projected = {};
    perspective_ok &= perspective_horizon_normal(controls[0], controls[1], &vertical)
                      && perspective_motion_axis_alignment(vertical, {100, 100}, {100, 110}) > 0.99
                      && perspective_project_to_axis({100, 100}, vertical,
                                                     {103, 110}, &vertical_projected)
                      && vertical_projected == v2l{100, 110};
    v2l fixture_center = {};
    perspective_ok &= perspective_fixture_center({100, 200}, {500, 400}, &fixture_center)
                      && fixture_center == v2l{300, 300};
    {
        Milton fixture_milton = {};
        CanvasState fixture_canvas = {};
        CanvasView fixture_view = {};
        MiltonGui fixture_gui = {};
        PlatformState fixture_platform = {};
        fixture_view.scale = 1;
        fixture_gui.scale = 1.0f;
        fixture_gui.perspective_dragging = -1;
        fixture_platform.is_pointer_down = true;
        fixture_platform.pointer = {300, 300};
        fixture_canvas.perspective.enabled = true;
        fixture_canvas.perspective.initialized = true;
        fixture_canvas.perspective.mode = PerspectiveMode_3_POINT;
        fixture_canvas.perspective.points[0] = {100, 200};
        fixture_canvas.perspective.points[1] = {500, 400};
        fixture_canvas.perspective.points[2] = {300, 700};
        fixture_milton.canvas = &fixture_canvas;
        fixture_milton.view = &fixture_view;
        fixture_milton.gui = &fixture_gui;
        fixture_milton.platform = &fixture_platform;
        MiltonInput fixture_input = {};
        fixture_input.input_count = 1;
        fixture_input.ctrl_down = true;
        fixture_input.points[0] = {300, 300};
        bool fixture_changed = true;
        perspective_ok &= milton_perspective_control_input(
                              &fixture_milton, &fixture_input, &fixture_changed)
                          && fixture_gui.perspective_dragging_fixture;
        fixture_platform.pointer = {345, 270};
        fixture_input.points[0] = VEC2L(fixture_platform.pointer);
        perspective_ok &= milton_perspective_control_input(
                              &fixture_milton, &fixture_input, &fixture_changed)
                          && fixture_changed
                          && fixture_canvas.perspective.points[0] == v2l{145, 170}
                          && fixture_canvas.perspective.points[1] == v2l{545, 370}
                          && fixture_canvas.perspective.points[2] == v2l{345, 670}
                          && milton_perspective_control_hovered(
                                 &fixture_milton, {345, 270});
    }
    if ( !perspective_ok ) {
        fprintf(stderr, "Perspective line projection FAILED\n");
        return false;
    }

    CanvasView view = {};
    view.pan_center = {17823855, -41081297};
    view.zoom_center = {1132, 503};
    view.angle = 0.17288072407245636f;
    struct Case { i64 scale; v2l raster; i32 flipped; v2l canvas; };
    const Case cases[] = {
        {4, {1201, 547}, 0, {17824097, -41081076}},
        {1024, {1201, 547}, 0, {17885707, -41024758}},
        {4, {1201, 547}, 1, {17823553, -41081171}},
        {4, {500, 1300}, 0, {17820816, -41078591}},
    };
    bool passed = true;
    for ( const Case& c : cases ) {
        view.scale = c.scale;
        view.flipped = c.flipped;
        v2l p = raster_to_canvas(&view, c.raster);
        if ( p.x != c.canvas.x || p.y != c.canvas.y ) {
            fprintf(stderr, "Canvas transform precision FAILED: got (%lld, %lld), expected (%lld, %lld)\n",
                    (long long)p.x, (long long)p.y, (long long)c.canvas.x, (long long)c.canvas.y);
            passed = false;
        }
        v2l checked = {};
        if ( !try_raster_to_canvas_with_scale(&view, c.raster, c.scale, &checked)
             || checked != c.canvas ) {
            fprintf(stderr, "Checked raster-to-canvas transform disagrees with existing behavior\n");
            passed = false;
        }
        v2l reverse = {};
        if ( !try_canvas_to_raster_with_scale(&view, c.canvas, c.scale, &reverse)
             || reverse != canvas_to_raster_with_scale(&view, c.canvas, c.scale) ) {
            fprintf(stderr, "Checked canvas-to-raster transform disagrees with existing behavior\n");
            passed = false;
        }
    }
    view.pan_center = {INT64_MAX - 8, INT64_MIN + 8};
    view.zoom_center = {};
    view.angle = 0;
    view.flipped = 0;
    v2l checked = {};
    if ( !try_raster_to_canvas_with_scale(&view, {2, -2}, 4, &checked)
         || checked.x != INT64_MAX || checked.y != INT64_MIN ) {
        fprintf(stderr, "Checked raster transform failed at representable signed limits\n");
        passed = false;
    }
    checked = {123, 456};
    bool rejected = !try_raster_to_canvas_with_scale(&view, {3, 0}, 4, &checked)
                    && checked == v2l{123, 456};
    rejected &= !try_raster_to_canvas_with_scale(&view, {0, -3}, 4, &checked)
                && checked == v2l{123, 456};
    rejected &= !try_raster_to_canvas_with_scale(&view, {0, 0}, 0, &checked);
    rejected &= !try_raster_to_canvas_with_scale(&view, {INT64_MIN, 0}, 4, &checked);
    rejected &= !try_canvas_to_raster_with_scale(&view, {INT64_MIN, 0}, 4, &checked)
                && checked == v2l{123, 456};
    rejected &= !try_canvas_to_raster_with_scale(&view, view.pan_center, 0, &checked)
                && checked == v2l{123, 456};
    view.angle = NAN;
    rejected &= !try_raster_to_canvas_with_scale(&view, {0, 0}, 4, &checked);
    rejected &= !try_canvas_to_raster_with_scale(&view, view.pan_center, 4, &checked)
                && checked == v2l{123, 456};
    if ( !rejected ) {
        fprintf(stderr, "Checked raster transform failed to reject invalid coordinates atomically\n");
        passed = false;
    }
    view.pan_center = {INT64_MAX - 4, INT64_MIN + 4};
    view.scale = 4;
    view.angle = 0;
    view.zoom_center = {INT32_MAX, INT32_MIN};
    checked = {123, 456};
    bool inverse_ok = try_canvas_to_raster_with_scale(&view, view.pan_center, 4, &checked)
                      && checked == v2l{INT32_MAX, INT32_MIN};
    inverse_ok &= try_canvas_to_raster_with_scale(&view, {INT64_MAX, INT64_MIN}, 4, &checked)
                  && checked == v2l{(i64)INT32_MAX + 1, (i64)INT32_MIN - 1};
    if ( !inverse_ok ) {
        fprintf(stderr, "Checked canvas-to-raster signed boundaries FAILED\n");
        passed = false;
    }
    view.zoom_center = {};
    checked = {};
    bool smooth_ok = try_raster_to_canvas_f(&view, {1.0f, -1.0f}, &checked)
                     && checked.x == INT64_MAX && checked.y == INT64_MIN;
    smooth_ok &= try_raster_to_canvas_f(&view, {-0.375f, 0}, &checked)
                 && checked.x == INT64_MAX - 5 && checked.y == INT64_MIN + 4;
    checked = {123, 456};
    smooth_ok &= !try_raster_to_canvas_f(&view, {2.0f, 0}, &checked) && checked == v2l{123, 456};
    smooth_ok &= !try_raster_to_canvas_f(&view, {0, NAN}, &checked) && checked == v2l{123, 456};
    if ( !smooth_ok ) {
        fprintf(stderr, "Checked smoothed raster transform FAILED\n");
        passed = false;
    }
    view.pan_center = {};
    view.zoom_center = {1132, 503};
    view.angle = 0.17288072407245636f;
    view.flipped = 1;
    v2l local = {}, rebased = {};
    bool rebased_ok = try_raster_to_canvas_with_scale(&view, {1201, 547}, 16777216, &local);
    view.pan_center = {(i64)1 << 61, -((i64)1 << 61)};
    rebased_ok &= try_raster_to_canvas_with_scale(&view, {1201, 547}, 16777216, &rebased)
                  && rebased.x == view.pan_center.x + local.x
                  && rebased.y == view.pan_center.y + local.y;
    if ( !rebased_ok ) {
        fprintf(stderr, "Checked raster transform lost local precision at large positions\n");
        passed = false;
    }
    Rect checked_bounds = {};
    Rect ordinary_bounds = raster_to_canvas_bounding_rect(&view, 100, 200, 300, 400, 16777216);
    bool bounds_ok = try_raster_to_canvas_bounding_rect(&view, 100, 200, 300, 400, 16777216, &checked_bounds)
                     && checked_bounds.left == ordinary_bounds.left && checked_bounds.right == ordinary_bounds.right
                     && checked_bounds.top == ordinary_bounds.top && checked_bounds.bottom == ordinary_bounds.bottom;
    view.pan_center = {INT64_MAX - 8, INT64_MIN + 8};
    view.zoom_center = {};
    view.angle = 0;
    view.flipped = 0;
    bounds_ok &= try_raster_to_canvas_bounding_rect(&view, 0, 0, 2, 2, 4, &checked_bounds)
                 && checked_bounds.left == INT64_MAX - 8 && checked_bounds.right == INT64_MAX
                 && checked_bounds.top == INT64_MIN + 8 && checked_bounds.bottom == INT64_MIN + 16;
    Rect before = checked_bounds;
    bounds_ok &= !try_raster_to_canvas_bounding_rect(&view, 0, 0, 3, 2, 4, &checked_bounds)
                 && checked_bounds.left == before.left && checked_bounds.right == before.right
                 && checked_bounds.top == before.top && checked_bounds.bottom == before.bottom;
    view.pan_center = {};
    bounds_ok &= try_raster_to_canvas_bounding_rect(&view, INT32_MAX, 0, INT32_MAX, 1, 1, &checked_bounds)
                 && checked_bounds.left == INT32_MAX && checked_bounds.right == (i64)INT32_MAX * 2;
    if ( !bounds_ok ) {
        fprintf(stderr, "Checked raster bounds FAILED\n");
        passed = false;
    }
    view.pan_center = {(i64)1 << 61, -((i64)1 << 61)};
    view.zoom_center = {100, 100};
    view.angle = 0.31f;
    view.flipped = true;
    view.scale = 4;
    Rect canvas_bounds = {};
    canvas_bounds.top_left = {view.pan_center.x - 100, view.pan_center.y - 100};
    canvas_bounds.bot_right = {view.pan_center.x + 100, view.pan_center.y + 100};
    Rect expected_raster_bounds = canvas_to_raster_bounding_rect(&view, canvas_bounds);
    Rect raster_bounds = {};
    bool inverse_bounds_ok = try_canvas_to_raster_bounding_rect(&view, canvas_bounds, &raster_bounds)
                             && raster_bounds.left == expected_raster_bounds.left
                             && raster_bounds.top == expected_raster_bounds.top
                             && raster_bounds.right == expected_raster_bounds.right
                             && raster_bounds.bottom == expected_raster_bounds.bottom;
    before = raster_bounds;
    canvas_bounds.left = INT64_MIN;
    inverse_bounds_ok &= !try_canvas_to_raster_bounding_rect(&view, canvas_bounds, &raster_bounds)
                         && raster_bounds.left == before.left && raster_bounds.top == before.top
                         && raster_bounds.right == before.right && raster_bounds.bottom == before.bottom;
    if ( !inverse_bounds_ok ) {
        fprintf(stderr, "Checked canvas-to-raster bounds FAILED\n");
        passed = false;
    }
    Rect screen = {};
    screen.top_left = {INT64_MAX - 1000, INT64_MIN + 100};
    screen.bot_right = {INT64_MAX - 900, INT64_MIN + 200};
    Rect nearby = {};
    nearby.top_left = {INT64_MAX - 899, INT64_MIN + 100};
    nearby.bot_right = {INT64_MAX - 800, INT64_MIN + 200};
    Rect distant_bounds = {};
    distant_bounds.top_left = {INT64_MIN, INT64_MIN + 100};
    distant_bounds.bot_right = {INT64_MIN + 100, INT64_MIN + 200};
    if ( gpu_stroke_far_from_view(nearby, screen) || !gpu_stroke_far_from_view(distant_bounds, screen) ) {
        fprintf(stderr, "Stroke cache distance at signed boundaries FAILED\n");
        passed = false;
    }
    const f32 indicator_angles[] = {0.0f, 0.31f, -1.2f, 3.14159265f};
    for ( int flipped = 0; flipped < 2; ++flipped ) {
        for ( f32 angle : indicator_angles ) {
            view.pan_center = {};
            view.angle = angle;
            view.flipped = flipped;
            v2l center = raster_to_canvas(&view, {100, 100});
            v2l old_up = canvas_to_raster(&view, {center.x, center.y - 1000 * view.scale});
            double old_x = (double)old_up.x - 100, old_y = (double)old_up.y - 100;
            double length = sqrt(old_x * old_x + old_y * old_y);
            v2f direction = {};
            bool direction_ok = gui_canvas_up_direction(&view, &direction)
                                && fabs(direction.x - old_x / length) < 0.002
                                && fabs(direction.y - old_y / length) < 0.002;
            view.pan_center = {INT64_MAX, INT64_MIN};
            v2f boundary = {};
            direction_ok &= gui_canvas_up_direction(&view, &boundary)
                            && boundary.x == direction.x && boundary.y == direction.y;
            if ( !direction_ok ) {
                fprintf(stderr, "Rotation indicator direction FAILED for angle %.2f and flip %d\n",
                        angle, flipped);
                passed = false;
            }
        }
    }
    view.angle = NAN;
    v2f unchanged_direction = {1, 2};
    if ( gui_canvas_up_direction(&view, &unchanged_direction)
         || unchanged_direction.x != 1 || unchanged_direction.y != 2 ) {
        fprintf(stderr, "Rotation indicator accepted an invalid angle\n");
        passed = false;
    }
    i64 sum = 123;
    bool addition_ok = canvas_add_integral_offset(INT64_MIN, 9223372036854775808.0, &sum) && sum == 0;
    addition_ok &= canvas_add_integral_offset(INT64_MAX, -9223372036854775808.0, &sum) && sum == -1;
    addition_ok &= canvas_add_integral_offset(INT64_MIN, 18446744073709549568.0, &sum)
                   && sum == INT64_MAX - 2047;
    sum = 123;
    addition_ok &= !canvas_add_integral_offset(INT64_MAX, 1.0, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(INT64_MIN, -1.0, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(0, 0.5, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(0, 18446744073709551616.0, &sum) && sum == 123;
    addition_ok &= !canvas_add_integral_offset(0, NAN, &sum) && sum == 123;
    if ( !addition_ok ) {
        fprintf(stderr, "Checked canvas offset addition FAILED\n");
        passed = false;
    }
    view.pan_center = {};
    view.zoom_center = {};
    view.angle = 0;
    view.flipped = 0;
    view.scale = 4;
    v2l raster = canvas_to_raster(&view, {16777219, 0});
    if ( raster.x != 4194304 || raster.y != 0 ) {
        fprintf(stderr, "Canvas-to-raster precision FAILED: got (%lld, %lld)\n",
                (long long)raster.x, (long long)raster.y);
        passed = false;
    }
    view.pan_center = {(i64)1 << 60, -((i64)1 << 60)};
    raster = canvas_to_raster(&view, {view.pan_center.x + 7, view.pan_center.y - 7});
    if ( raster.x != 1 || raster.y != -1 ) {
        fprintf(stderr, "Nearby 64-bit canvas coordinate precision FAILED\n");
        passed = false;
    }
    view.pan_center = {INT64_MAX - 100, INT64_MIN + 100};
    view.scale = 65536;
    raster = canvas_to_raster(&view, {INT64_MIN + 100, INT64_MAX - 100});
    if ( raster.x > -281474976710655LL || raster.x < -281474976710656LL
         || raster.y < 281474976710655LL || raster.y > 281474976710656LL ) {
        fprintf(stderr, "Opposite-end canvas coordinate difference FAILED: (%lld, %lld)\n",
                (long long)raster.x, (long long)raster.y);
        passed = false;
    }
    Rect bounds = {};
    bounds.left = INT64_MIN + 4;
    bounds.top = INT64_MIN + 7;
    bounds.right = INT64_MAX - 4;
    bounds.bottom = INT64_MAX - 7;
    Rect expanded = rect_enlarge(bounds, 5);
    if ( expanded.left != INT64_MIN || expanded.top != INT64_MIN + 2
         || expanded.right != INT64_MAX || expanded.bottom != INT64_MAX - 2 ) {
        fprintf(stderr, "64-bit stroke bounds saturation FAILED\n");
        passed = false;
    }
    fprintf(passed ? stdout : stderr, "Rotated canvas transform precision: %s\n", passed ? "passed" : "FAILED");
    return passed;
}

