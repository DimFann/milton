// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once
#include "brushes/speckle.h"

#include "common.h"
#include "system_includes.h"
#include "vector.h"
#include "utils.h"

struct LayerEffect;

enum RenderBackendFlags
{
    RenderBackendFlags_NONE = 0,

    RenderBackendFlags_NAVIGATION_PREVIEW = 1<<1,
    RenderBackendFlags_BRUSH_RESIZING     = 1<<2,
    RenderBackendFlags_CANVAS_TRANSFORMING = 1<<3,
    RenderBackendFlags_HISTORY_CHANGED    = 1<<4,
    RenderBackendFlags_SELECTION_TRANSFORMING = 1<<5,
    RenderBackendFlags_LOCAL_STROKE_HISTORY = 1<<6,
    RenderBackendFlags_LIQUEFY_DRAG = 1<<7,
    RenderBackendFlags_LIQUEFY_SETTLE = 1<<9, // Refresh the warp during a pause.
    RenderBackendFlags_LIQUEFY_EDIT = 1<<8, // Full stroke replay, without the fast texture warp.
};

typedef u64 RenderHandle;

struct Arena;
struct RenderBackend;
struct ColorPicker;
struct RenderBackend;
struct CanvasView;
struct Exporter;
struct StrokeMask;
struct Stroke;
struct Layer;
struct Milton;
struct CanvasState;
struct SDL_Window;

bool gpu_can_update_history_tiles(RenderBackend* renderer, CanvasState* canvas, const CanvasView& view);

bool gpu_start_canvas_worker(RenderBackend* renderer, SDL_Window* window);
void gpu_stop_canvas_worker(RenderBackend* renderer);

RenderBackend* gpu_allocate_render_backend(Arena* arena);

b32 gpu_init(RenderBackend* renderer, CanvasView* view, ColorPicker* picker, bool high_precision_canvas = false);


// Immediate-mode functions
void imm_begin_frame(RenderBackend* renderer);
void imm_rect(RenderBackend* renderer, float left, float right, float top, float bottom, float line_width);
// End of immediate-mode functions

enum BrushOutlineEnum
{
    BrushOutline_NO_FILL = 1<<0,
    BrushOutline_FILL    = 1<<1,
};
void gpu_update_brush_outline(RenderBackend* renderer, i32 cx, i32 cy, i32 radius,
                              BrushOutlineEnum outline_enum = BrushOutline_NO_FILL,
                              v4f color = {},
                              i32 shape = 0, f32 shape_aspect = 1.0f, f32 shape_angle_deg = 0.0f,
                              f32 corner_radius = 0.0f,
                              const mlt::SpeckleMap* bristles = nullptr);




void gpu_resize(RenderBackend* renderer, CanvasView* view);
void gpu_update_picker(RenderBackend* renderer, ColorPicker* picker);
// Uploads the Shift+Alt picker, or hides it when `picker` is NULL.
void gpu_update_hud_picker(RenderBackend* renderer, ColorPicker* picker);
// Draws the Shift+Alt picker over everything else, including ImGui, in the bound framebuffer.
void gpu_render_hud_picker(RenderBackend* renderer);
void gpu_update_scale(RenderBackend* renderer, i32 scale);
void gpu_update_export_rect(RenderBackend* renderer, Exporter* exporter);
void gpu_update_background(RenderBackend* renderer, v3f background_color);
void gpu_set_background_preview(RenderBackend* renderer, bool active, v3f original, v3f preview);
void gpu_update_canvas(RenderBackend* renderer, CanvasState* canvas, CanvasView* view);
void gpu_set_replay_options(RenderBackend* renderer, u64 stroke_bytes, bool minimum_animation);
void gpu_set_navigation_cache_budget(RenderBackend* renderer, u64 bytes);

void gpu_get_viewport_limits(RenderBackend* renderer, float* out_viewport_limits);
i32  gpu_get_num_clipped_strokes(Layer* root_layer);
bool gpu_needs_navigation_preview(RenderBackend* renderer);


enum CookStrokeOpt
{
    CookStroke_NEW                   = 0,
    CookStroke_UPDATE_WORKING_STROKE = 1,
};
void gpu_reset_stroke(RenderBackend* r, RenderHandle handle);

void gpu_cook_stroke(Arena* arena, RenderBackend* renderer, Stroke* stroke,
                     CookStrokeOpt cook_option = CookStroke_NEW);

void gpu_free_strokes(RenderBackend* renderer, CanvasState* canvas, bool content_changed = true);
void gpu_free_strokes(Stroke* strokes, i64 count, RenderBackend* renderer, bool content_changed = true);
bool gpu_tile_cache_pending(RenderBackend* renderer);
bool gpu_canvas_rendering(RenderBackend* renderer);
void gpu_clear_tile_cache(RenderBackend* renderer);
void gpu_rebase_zoom(RenderBackend* renderer, CanvasState* canvas, v2l pivot, double ratio);


// Creates OpenGL objects for strokes that are in view but are not loaded on the GPU. Deletes
// content for strokes that are far away.
enum ClipFlags
{
    ClipFlags_UPDATE_GPU_DATA   = 1<<0,  // Free all strokes that are far away.
    ClipFlags_JUST_CLIP         = 1<<1,
    ClipFlags_NAVIGATION_PREVIEW = 1<<2,
    ClipFlags_TILE_SCENE         = 1<<3,
    ClipFlags_SELECTION_ONLY     = 1<<4,
    ClipFlags_SELECTION_BASE     = 1<<5,
};
void gpu_set_cook_budget(RenderBackend* renderer, float seconds);
void gpu_get_cook_progress(RenderBackend* renderer, i64* pending, i64* done);
void gpu_clip_strokes_and_update(Arena* arena,
                                 RenderBackend* renderer,
                                 CanvasView* view, i64 render_scale,
                                 Layer* root_layer, Stroke* working_stroke,
                                 i32 x, i32 y, i32 w, i32 h, ClipFlags flags = ClipFlags_JUST_CLIP);

void gpu_reset_render_flags(RenderBackend* renderer, int flags);

void gpu_draw_ui_picker(RenderBackend* renderer, f32 left, f32 top, f32 right, f32 bottom);
struct LiquefyPreviewDab
{
    v2f center, delta;
    f32 radius;
};

void gpu_clear_liquefy_preview(RenderBackend* renderer);
void gpu_queue_liquefy_preview(RenderBackend* renderer, v2f center, v2f delta, f32 radius);

void gpu_render(RenderBackend* renderer,  i32 view_x, i32 view_y, i32 view_width, i32 view_height);
bool gpu_open_preview_active(RenderBackend* r);
bool gpu_preview_source(Milton* milton, const u8** pixels);
void gpu_begin_open_preview(RenderBackend* r, const CanvasView& view, v2i saved_size, v2i size, const u8* pixels);
void gpu_cancel_open_preview(RenderBackend* r);
void gpu_open_preview_presented(RenderBackend* r);
bool gpu_get_last_rendered_canvas(RenderBackend* renderer, const u8** pixels, CanvasView* view);
void gpu_begin_video_frames(RenderBackend* r);
void gpu_end_video_frames(RenderBackend* r);
bool gpu_render_to_buffer(Milton* milton, u8* buffer, i32 scale, i32 x, i32 y, i32 w, i32 h, f32 background_alpha);
bool gpu_render_image_to_buffer(Milton* milton, u8* buffer, Rect bounds, v2i resolution,
                                f32 background_alpha, const StrokeMask* selection);

void gpu_release_data(RenderBackend* renderer);

