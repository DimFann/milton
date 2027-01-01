// Portions from upstream src/milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

milton_warn_navigation_limit(Milton* milton)
{
    milton_log("Navigation stopped: canvas coordinate limit exceeded.\n");
    selection_warn_navigation_coordinate_limit(milton);
}

static b32
milton_set_zoom_at_point_with_scale(Milton* milton, v2i new_zoom_center, i64 scale)
{
    v2l pan_center;
    if ( !try_raster_to_canvas_with_scale(milton->view, v2i_to_v2l(new_zoom_center), scale, &pan_center) ) {
        milton_warn_navigation_limit(milton);
        return false;
    }
    milton->view->pan_center = pan_center;
    milton->view->zoom_center = new_zoom_center;
    gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
    return true;
}

b32
milton_set_zoom_at_point(Milton* milton, v2i new_zoom_center)
{
    return milton_set_zoom_at_point_with_scale(milton, new_zoom_center, milton_render_scale(milton));
}

b32
milton_set_zoom_at_screen_center(Milton* milton)
{
    return milton_set_zoom_at_point(milton, milton->view->screen_size / 2);
}

static void milton_flush_save(Milton* milton);
static void milton_prepare_save(Milton* milton);
static u64 milton_write_canvas(Milton* milton);

void
milton_set_canvas_file_(Milton* milton, PATH_CHAR* fname, b32 is_default)
{
    milton_log("Set milton file: %s\n", fname);
    milton_flush_save(milton);
    if ( is_default ) {
        milton->flags |= MiltonStateFlags_DEFAULT_CANVAS;
    } else {
        milton->flags &= ~MiltonStateFlags_DEFAULT_CANVAS;
    }

    u64 len = PATH_STRLEN(fname);
    if ( len > MAX_PATH ) {
        milton_log("milton_set_canvas_file: fname was too long %lu\n", len);
        fname = TO_PATH_STR("MiltonPersist.mlt");
    }
    milton->persist->mlt_file_path = fname;

    if ( !is_default ) {
        milton_set_last_canvas_fname(fname);
    } else {
        milton_unset_last_canvas_fname();
    }
}

void
milton_set_canvas_file(Milton* milton, PATH_CHAR* fname)
{
    milton_set_canvas_file_(milton, fname, false);
}

// Helper function
void
milton_set_default_canvas_file(Milton* milton)
{
    PATH_CHAR* f = (PATH_CHAR*)mlt_calloc(MAX_PATH, sizeof(PATH_CHAR), "Strings");

    PATH_STRNCPY(f, TO_PATH_STR("MiltonPersist.mlt"), MAX_PATH);
    platform_fname_at_config(f, MAX_PATH);
    milton_set_canvas_file_(milton, f, true);
    milton->flags |= MiltonStateFlags_DEFAULT_CANVAS;
}

static i32
milton_get_brush_radius_for_enum(Milton const* milton, int brush_enum)
{
    i32 brush_size = brush_enum == BrushEnum_NOBRUSH && liquefy_brush_size_active(milton)
                     ? milton->liquefy_radius : milton->brush_sizes[brush_enum];
    if ( brush_size <= 0 ) {
        brush_size = 1;
    }
    return brush_size;
}

i32
milton_get_brush_radius(Milton const* milton)
{
    i32 radius = milton_get_brush_radius_for_enum(milton, milton_get_brush_enum(milton));
    return radius;
}

void
milton_set_brush_size_for_enum(Milton* milton, i32 size, int brush_idx)
{
    if ( current_mode_is_for_drawing(milton) ) {
        if ( *pointer_to_brush_size(milton) != size ) {
            milton->render_settings.brush_resize_pending = true;
            milton->render_settings.brush_resize_changed_at = SDL_GetTicks();
        }
        (*pointer_to_brush_size(milton)) = size;
        milton_update_brushes(milton);
    }
}

void
milton_set_brush_size(Milton* milton, i32 size)
{
    milton_set_brush_size_for_enum(milton, size, milton_get_brush_enum(milton));
}


// For keyboard shortcut.
void
milton_increase_brush_size(Milton* milton)
{
    if ( current_mode_is_for_drawing(milton) ) {
        i32 brush_size = milton_get_brush_radius(milton);
        if ( brush_size < MILTON_MAX_BRUSH_SIZE && brush_size > 0 ) {
            milton_set_brush_size(milton, brush_size + 1);
        }
        milton_update_brushes(milton);
    }
}

// For keyboard shortcut.
void
milton_decrease_brush_size(Milton* milton)
{
    if ( current_mode_is_for_drawing(milton) ) {
        i32 brush_size = milton_get_brush_radius(milton);
        if ( brush_size > 1 ) {
            milton_set_brush_size(milton, brush_size - 1);
        }
        milton_update_brushes(milton);
    }
}

void
milton_set_brush_alpha(Milton* milton, float alpha)
{
    int brush_enum = milton_get_brush_enum(milton);

    milton->brushes[brush_enum].alpha = alpha;
    milton->brushes[brush_enum].pressure_opacity_min = min(alpha, milton->brushes[brush_enum].pressure_opacity_min);
    milton_update_brushes(milton);
}

float
milton_get_brush_alpha(Milton const* milton)
{
    int brush_enum = milton_get_brush_enum(milton);
    const float alpha = milton->brushes[brush_enum].alpha;
    return alpha;
}

v3f
milton_default_background_color(const MiltonSettings* settings)
{
    if ( settings->custom_background_color ) { return settings->background_color; }
    constexpr f32 dark = 85.0f / 255.0f;
    return settings->light_theme ? v3f{1, 1, 1} : v3f{dark, dark, dark};
}

void
settings_init(MiltonSettings* s, u64 dedicated_vram_bytes)
{
    s->background_color = {1, 1, 1};
    s->custom_background_color = 0;
    s->peek_out_increment = DEFAULT_PEEK_OUT_INCREMENT_LOG;
    s->pressure_smoothing = 1.0f - 0.95f * 0.70f;
    s->pressure_min = 0.0f;
    s->position_smoothing = 1.0f - 0.95f * 0.65f;
    s->brush_scrub_speed = 0.5f;
    s->zoom_drag_speed = 0.005f;
    s->rotate_key = 'w';
    s->rotate_alt_key = 'r';
    s->space_tap_playback = 1;
    s->space_tap_ms = 250;
    s->tilt_smoothing_percent = 100;
    s->hardness_min_percent = 75.0f;
    s->light_theme = 0;
    s->picker_triangle_rotates = 0;
    s->brush_scrub_trigger = 2;
    pressure_curve_reset(s);
    s->show_perf_stats = 1;
    s->eraser_cut = 0;
    s->auto_cleanup_erased = 0;
    s->preserve_opacity = 0;
    s->max_fps = 0;
    s->vsync_off = 0;
    s->lasso_whole = 0;
    s->navigation_cache_mb = 512;
    s->stroke_buffer_mb = 128;
    s->minimum_open_animation = 1;
    s->infinite_zoom_policy = ZoomAskExisting;
    s->default_zoom_level = 2.0f;
    s->fill_opacity = 1.0f;
    s->fill_preserve_opacity = 0;
    s->blur_continuous = 0;
    s->blur_continuous_rate = 4.0f;
    s->blur_opacity_smoothing = 0;
    s->blur_spectral_mixing = 0;
    s->brush_preview_size = 48;
    s->blur_smoothing_unbound_migrated = 1;
    s->brush_resize_by_distance = 1;
    s->perspective_gradient_transparency = 0.125f;
    s->perspective_upward_bias = 0.5f;
    s->perspective_snap_sample_index = 1;
    s->liquefy_fast_preview = 1;
    s->show_tile_boundaries = 0;
    s->high_precision_canvas = dedicated_vram_bytes >= 4ULL * 1024 * 1024 * 1024;
}

void
pressure_curve_reset(MiltonSettings* s)
{
    s->pressure_curve_count = 2;
    s->pressure_curve_x[0] = 0; s->pressure_curve_y[0] = 0;
    s->pressure_curve_x[1] = 1; s->pressure_curve_y[1] = 1;
}

// Smooth monotone cubic (Fritsch-Carlson) through the control points, so the curve never overshoots.
float
pressure_curve_eval(const MiltonSettings* s, float x)
{
    static_assert(PRESSURE_CURVE_MAX == mlt::curve_capacity, "Pressure curve capacity");
    return mlt::map_pressure(s->pressure_curve_x, s->pressure_curve_y, s->pressure_curve_count, x);
}

int milton_save_thread(void* state_);  // forward
