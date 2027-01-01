// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "shaders.gen.h"

#include "color.h"
#include "gl_helpers.h"
#include "gui.h"
#include "milton.h"
#include "vector.h"

#define MAX_DEPTH_VALUE (1<<20)     // Strokes have MAX_DEPTH_VALUE different z values. 1/i for each i in [1, MAX_DEPTH_VALUE)
                                    // Also defined in stroke_raster.v.glsl
                                    //
                                    // NOTE: Using this technique means that the algorithm is not correct.
                                    //  There is a low probability that one stroke will cover another
                                    //  stroke with the same z value.


#define RENDER_CHUNK_SIZE_LIMIT ((i64)1 << 28)

static constexpr i64 GPU_PRECISION_VIEW_PIXELS = (i64)1 << 17;
static constexpr i64 GPU_PRECISION_ENDPOINT_PIXELS = (i64)1 << 37;


enum ImmediateFlag
{
    ImmediateFlag_RECT = (1<<0),
};

// Draw data for single stroke
enum RenderElementFlags
{
    RenderElementFlags_NONE = 0,
    RenderElementFlags_LAYER                = 1<<0,
    RenderElementFlags_PRESSURE_TO_OPACITY  = 1<<1,
    RenderElementFlags_DISTANCE_TO_OPACITY  = 1<<2,
    RenderElementFlags_ERASER               = 1<<3,
    RenderElementFlags_PRESERVE_OPACITY     = 1<<4,
    RenderElementFlags_BLUR                 = 1<<5,
    RenderElementFlags_WORKING              = 1<<6,
    RenderElementFlags_ACTIVE_LAYER         = 1<<7,
    RenderElementFlags_GROUP_BEGIN          = 1<<8,
    RenderElementFlags_GROUP_RESUME         = 1<<9,
    RenderElementFlags_GROUP_COMPOSITE      = 1<<10,
    RenderElementFlags_OPACITY_SMOOTH       = 1<<11,
    RenderElementFlags_SPECTRAL_BLUR        = 1<<12,
    RenderElementFlags_BRISTLE              = 1<<13,
    RenderElementFlags_MORE_TIPS            = 1<<14,
    RenderElementFlags_BRISTLE_ISOLATED     = 1<<15,
    RenderElementFlags_KEEP                 = 1<<16,
    RenderElementFlags_UNDER                = 1<<17,
};

struct RenderMask
{
    static constexpr i32 page_size=65536;
    GLuint* pages;
    i32 page_count,page_capacity;
    void release_pages() {
        if (page_count) glDeleteBuffers(page_count,pages);
        page_count=0;
    }
    i32     enabled; // Non-zero: pixels are limited by the clip chain.
    i32     hidden;  // The clip chain excludes the whole stroke.
    struct Fan { i32 page,first,count; bool inverted; };
    i32 inverse_start;
    i32 levels, capacity;
    Fan* fans;  // Owned by the render element arena.
    i32 ref;    // Expected stencil value for short chains.
};

// Four vertices per segment. Rebase the attributes at each 16-bit index page.
static constexpr int stroke_page_segments = 1 << 14;

struct RenderElement
{
    RenderElement* bristle_elements;
    i32 bristle_count;
    size_t attribute_offset;
    bool borrows_buffers;
    v4f tip; // Master-relative offset, ellipse rotation and depth. Zero depth selects CPU geometry.
    GLuint  vbo_stroke;
    GLuint  vbo_pointa;
    GLuint  vbo_pointb;
    GLuint  indices;
#if STROKE_DEBUG_VIZ
    GLuint vbo_debug;
#endif

    i64     count;
    u64     revision;
    u64     content_revision;
    i64     padding_scale;
    i64     precision_clip_extent;
    i64     precision_tested_extent;
    i32     precision_tested_scale;
    double  precision_uncut_max_distance;
    Rect    raster_bounds;
    i32     group_id;
    RenderMask mask;

    union {
        struct {  // For when element is a stroke.
            v4f     color;
            i64     radius;
            f32     min_opacity;
            f32     hardness;
            i32     shape;
            i32     dynamic_angle;
            i32     pressure_size;
            f32     pressure_size_min;
            f32     shape_aspect;
            f32     corner_radius;
            f32     shape_axis_x;
            f32     shape_axis_y;
            f32     master_alpha;  // Eraser strength; the pen bakes its alpha into color.
        };
        struct {  // For when element is layer.
            f32          layer_alpha;
            LayerEffect* effects;
        };
    };

    int     flags;  // RenderElementFlags enum;
};

struct StrokeShaderLocations
{
    GLint a_pointa, a_pointb, a_position;
    GLint u_tip, u_tip_padding;
    GLint u_brush_color, u_radius, u_shape, u_dynamic_angle;
    GLint u_size_pressure, u_size_min, u_shape_axis, u_shape_aspect, u_corner_radius;
    GLint u_use_pressure, u_use_distance, u_master_alpha, u_opacity_min, u_hardness;
    GLint u_from_info, u_aa_rim, u_bristle;
};

static void
cache_stroke_shader_locations(GLuint program, StrokeShaderLocations* loc)
{
    loc->u_tip = glGetUniformLocation(program, "u_tip");
    loc->u_tip_padding = glGetUniformLocation(program, "u_tip_padding");
    loc->a_pointa = glGetAttribLocation(program, "a_pointa");
    loc->a_pointb = glGetAttribLocation(program, "a_pointb");
    loc->a_position = glGetAttribLocation(program, "a_position");
    loc->u_brush_color = glGetUniformLocation(program, "u_brush_color");
    loc->u_radius = glGetUniformLocation(program, "u_radius");
    loc->u_shape = glGetUniformLocation(program, "u_shape");
    loc->u_dynamic_angle = glGetUniformLocation(program, "u_dynamic_angle");
    loc->u_size_pressure = glGetUniformLocation(program, "u_size_pressure");
    loc->u_size_min = glGetUniformLocation(program, "u_size_min");
    loc->u_shape_axis = glGetUniformLocation(program, "u_shape_axis");
    loc->u_shape_aspect = glGetUniformLocation(program, "u_shape_aspect");
    loc->u_corner_radius = glGetUniformLocation(program, "u_corner_radius");
    loc->u_use_pressure = glGetUniformLocation(program, "u_use_pressure");
    loc->u_use_distance = glGetUniformLocation(program, "u_use_distance");
    loc->u_master_alpha = glGetUniformLocation(program, "u_master_alpha");
    loc->u_opacity_min = glGetUniformLocation(program, "u_opacity_min");
    loc->u_hardness = glGetUniformLocation(program, "u_hardness");
    loc->u_from_info = glGetUniformLocation(program, "u_from_info");
    loc->u_aa_rim = glGetUniformLocation(program, "u_aa_rim");
    loc->u_bristle = glGetUniformLocation(program, "u_bristle");
}

struct StrokePatch
{
    GLuint texture;
    int x, y, w, h;
    i64 before, after;
    u64 bytes;
};

struct StrokeBuffer
{
    static constexpr int capacity = 64;
    StrokePatch patches[capacity];
    int count;
    u64 bytes;
    GLuint read_fbo;
};

struct ReplayCacheElement
{
    u64 revision;
    u64 effect_count;
    int flags;
    float layer_alpha;
};

struct ReplayCacheEffect
{
    int type;
    int enabled;
    int scale;
    int kernel;
};

struct GroupRenderTextures
{
    GLuint canvas, paint, eraser;
    GLuint saved_canvas, saved_eraser;
    i32 width, height;
};

struct CanvasTileCache;
static bool tile_interrupted(CanvasTileCache* cache);
struct CanvasWorker;
static void canvas_worker_invalidate(RenderBackend* r, bool preserve_previews=false);
static bool canvas_worker_has_result(RenderBackend* r);

struct PortableCanvas;
static void portable_invalidate(RenderBackend* r);
static bool portable_sample(RenderBackend* r);

// Selection indices are sorted in stroke-list order. Keep a separate
// cursor for each layer traversal, including clipped/skipped buckets.
static bool moving_stroke(const Selection* s,const Layer* layer,i64 index,int& cursor)
{
    if (!s || s->layer_id!=layer->id) return false;
    while (cursor<s->n && s->items[cursor].index<index) ++cursor;
    return cursor<s->n && s->items[cursor].index==index;
}
struct RenderBackend
{
    bool portable_canvas;
    bool portable_precision;
    bool portable_pending;
    PortableCanvas* portable;
    PortableCanvas* video_surface;
    Selection* moving;  // Borrowed on the editor thread only. Worker snapshots own their strokes.
    GLuint moving_texture;
    CanvasView moving_view;
    bool moving_visible;
    CanvasWorker* canvas_worker;
    bool background_context;
    CanvasTileCache* poll_cache;
    mutable unsigned poll_counter;
    mutable bool tile_aborted;
    SDL_AtomicInt* cancel_generation;
    int request_generation;
    CanvasTileCache* tiles;
    Arena* tile_arena;
    Layer* tile_root;
    struct OnionPreview* onions;
    bool drawing_onions;
    Stroke* tile_working;
    CanvasView tile_view;
    bool tile_internal;
    GLuint tile_paint_texture;
    GLuint tile_underlay_texture;
    f32 viewport_limits[2];  // OpenGL limits to the framebuffer size.

    v2l render_center;
    i64 precision_view_extent;

    // OpenGL programs.

    GLuint stroke_program;
    GLuint stroke_eraser_program;

    GLuint stroke_clear_program;
    GLuint stroke_info_program;
    GLuint batch_program;
    int batch_capacity;
    StrokeShaderLocations batch_locations;
    GLint batch_tips, batch_shapes, batch_grid, composite_grid, composite_count;

    // TODO: If we add more variations we probably will want to automate this...
    GLuint stroke_fill_program_pressure;
    GLuint stroke_fill_program_distance;
    GLuint stroke_fill_program_pressure_distance;
    StrokeShaderLocations stroke_locations;
    StrokeShaderLocations stroke_eraser_locations;
    StrokeShaderLocations stroke_clear_locations;
    StrokeShaderLocations stroke_info_locations;
    StrokeShaderLocations stroke_fill_pressure_locations;

    GLuint quad_program;
    GLuint picker_program;
    GLuint hud_picker_program;
    GLuint layer_blend_program;
    GLuint outline_program;
    GLuint exporter_program;
    GLuint texture_fill_program;
    GLuint postproc_program;
    GLuint blur_program;
    GLuint blur_brush_program;
    GLint preserve_color_location, blur_pass_location;
    GLuint spectral_blur_program;
#if MILTON_DEBUG
    GLuint simple_program;
#endif

    // VBO for the screen-covering quad.
    GLuint vbo_screen_quad;
    GLuint vbo_screen_uv;
    GLuint vao;

    // Handles for color picker.
    GLuint vbo_picker;
    GLuint vbo_picker_norm;
    GLuint vbo_hud_picker;
    GLuint vbo_hud_picker_norm;
    bool hud_picker_visible;

    // Handles for brush outline.
    GLuint vbo_outline;
    GLuint vbo_outline_sizes;

    // Handles for exporter rectangle.
    GLuint vbo_exporter;
    GLuint exporter_indices;
    int exporter_indices_count;

    u32 imm_flags;  // ImmediateFlag
    bool brush_outline_visible;

    // Objects used in rendering.
    GLint color_format;
    GLuint canvas_texture;
    GLuint eraser_texture;
    GLuint liquefy_preview_texture;
    bool liquefy_preview_valid;
    CanvasView liquefy_preview_view;
    DArray<LiquefyPreviewDab> liquefy_preview_dabs;
    GLuint helper_texture;  // Used for various effects..
    GLuint stencil_texture;
    GLuint stroke_info_texture;
    GLuint opacity_stroke_texture;
    GLuint blur_brush_textures[2];
    GLuint spectral_blur_textures[4]; // Three pigment groups and one shared filter target.
    v2i spectral_blur_size;
    GLuint spectral_blur_fbo;
    GLuint replay_layer_texture;
    GLuint replay_canvas_texture;
    DArray<ReplayCacheElement> replay_elements;
    DArray<ReplayCacheEffect> replay_effects;
    DArray<GroupRenderTextures> group_textures;
    bool replay_valid;
    float replay_background_alpha;
    u64 stroke_revision;
#if defined(TESTING)
    bool replay_cache_hit;
    int blur_filter_runs;
    int opacity_stroke_runs;
    bool separate_bristle_fill;
    bool cpu_bristles;
    bool legacy_bristle_cutoff;
    bool tile_cache_unlimited;
    int tile_job_limit;
    bool disable_display_transitions;
    int tile_builds;
    int tile_composites;
    int tile_hits;
#endif

    GLuint fbo;

    i32 flags;  // RenderBackendFlags enum

    DArray<RenderElement> clip_array;

    // Screen size.
    i32 width;
    i32 height;
    i32 allocated_width;
    i32 allocated_height;
    u64 navigation_cache_budget;
    u64 stroke_budget;
    StrokeBuffer stroke_buffer;
    bool minimum_open_animation;
    u8* sampling_pixels;
    CanvasView sampling_view;
    struct {
        GLuint texture, icon, program;
        CanvasView view;
        v2i saved_size;
        u32 started, completed;
        bool started_fade, visible, presented, replay_pending;
    } opening;

    v3f background_color;
    v3f preview_background_from, preview_background_to;
    bool preview_background;
    i32 scale;  // zoom

    // See MAX_DEPTH_VALUE
    i32 stroke_z;

    // Time-sliced GPU upload. A deadline of 0 means no limit.
    u64 cook_deadline;
    i64 cook_pending;     // Visible strokes skipped this pass because the budget ran out.
    i64 cook_burst_done;  // Strokes uploaded since the backlog was last empty.

    // TODO: Re-enable these?
    // Cached values for stroke rendering uniforms.
    // v4f current_color;
    // float current_radius;

#if MILTON_ENABLE_PROFILING
    u64 clipped_count;
#endif
};

static bool
gpu_render_cancelled(const RenderBackend* r)
{
    if (r->poll_cache) {
        if ((r->poll_counter++ & 31u)==0) r->tile_aborted |= tile_interrupted(r->poll_cache);
        if (r->tile_aborted) return true;
    }
    return r->cancel_generation && r->request_generation < SDL_GetAtomicInt(r->cancel_generation);
}

enum GLVendor
{
    GLVendor_NVIDIA,
    GLVendor_INTEL,
    GLVendor_AMD,
    GLVendor_UNKNOWN,
};

static std::mutex DEBUG_buffer_mutex;
static std::unordered_set<GLuint> DEBUG_buffers;

static void
DEBUG_gl_mark_buffer(GLuint buffer)
{
    std::lock_guard<std::mutex> lock(DEBUG_buffer_mutex);
    DEBUG_buffers.insert(buffer);
}

static void
DEBUG_gl_unmark_buffer(GLuint buffer)
{
    std::lock_guard<std::mutex> lock(DEBUG_buffer_mutex);
    DEBUG_buffers.erase(buffer);
}

static void
DEBUG_gl_validate_buffer(GLuint buffer)
{
    std::lock_guard<std::mutex> lock(DEBUG_buffer_mutex);
    mlt_assert(DEBUG_buffers.count(buffer));
}

static void
print_framebuffer_status()
{
    GLenum status = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    char* msg = NULL;
    switch ( status ) {
        case GL_FRAMEBUFFER_COMPLETE: {
            // OK!
            break;
        }
        case GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT: {
            msg = "Incomplete Attachment";
            break;
        }
        case GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT: {
            msg = "Missing Attachment";
            break;
        }
        case GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER: {
            msg = "Incomplete Draw Buffer";
            break;
        }
        case GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER: {
            msg = "Incomplete Read Buffer";
            break;
        }
        case GL_FRAMEBUFFER_UNSUPPORTED: {
            msg = "Unsupported Framebuffer";
            break;
        }
        default: {
            msg = "Unknown";
            break;
        }
    }

    if ( status != GL_FRAMEBUFFER_COMPLETE ) {
        char warning[1024];
        snprintf(warning, 1024, "Framebuffer Error: %s", msg);
        milton_log("Warning %s\n", warning);
    }
}

static RenderElement*
get_render_element(RenderHandle handle)
{
    RenderElement* e = reinterpret_cast<RenderElement*>(handle);
    return e;
}

static void
gpu_default_budgets(RenderBackend* p)
{
    p->stroke_budget = 128ULL * 1024 * 1024;
    p->minimum_open_animation = true;
    p->navigation_cache_budget = 512ULL * 1024 * 1024;
}

RenderBackend*
gpu_allocate_render_backend(Arena* arena)
{
    RenderBackend* p = arena_alloc_elem(arena, RenderBackend);
    gpu_default_budgets(p);
    return p;
}

// Send Color Picker data to OpenGL. The HUD variant has a transparent background, no swatches and
// no history row.
static void
gpu_upload_picker(RenderBackend* r, GLuint program, GLuint vbo, GLuint vbo_norm, ColorPicker* picker, bool hud)
{
    gl::use_program(program);
    // Transform to [-1,1]
    v2f a = picker->data.a;
    v2f b = picker->data.b;
    v2f c = picker->data.c;
    Rect bounds = picker_get_bounds(picker);
    int w = bounds.right-bounds.left;
    int h = bounds.bottom-bounds.top;
    // The center of the picker has an offset of (25,35)
    // and the bounds radius is 100 px
    auto transform = [&](v2f p) { return v2f{2*(p.x - bounds.left)/w-1, 2*(p.y - bounds.top)/h-1}; };
    a = transform(a);
    b = transform(b);
    c = transform(c);
    gl::set_uniform_vec2(program, "u_pointa", 1, a.d);
    gl::set_uniform_vec2(program, "u_pointb", 1, b.d);
    gl::set_uniform_vec2(program, "u_pointc", 1, c.d);
    gl::set_uniform_f(program, "u_angle", picker->data.hsv.h);
    gl::set_uniform_f(program, "u_wheel_radius", picker->wheel_radius / picker->bounds_radius_px);
    gl::set_uniform_f(program, "u_wheel_half_width", picker->wheel_half_width / picker->bounds_radius_px);

    v3f hsv = picker->data.hsv;
    v4f bg = hud ? v4f{} : picker->bg_color;
    gl::set_uniform_vec3(program, "u_color", 1, hsv_to_rgb(hsv).d);
    gl::set_uniform_vec4(program, "u_bg_color", 1, bg.d);
    gl::set_uniform_vec3(program, "u_canvas_color", 1, picker->canvas_color.d);
    gl::set_uniform_f(program, "u_hud_alpha", hud ? 0.8f : 0.0f);

    // Point within triangle
    {
        v2f point = lerp(picker->data.b, lerp(picker->data.a, picker->data.c, hsv.s), hsv.v);
        // Move to [-1,1]^2
        point = transform(point);
        gl::set_uniform_vec2(program, "u_triangle_point", 1, point.d);
    }
    if ( hud ) {
        v4f no_history = {};
        gl::set_uniform_vec4(program, "u_history_layout", 1, no_history.d);
    }
    else {
        v4f colors[PICKER_HISTORY_COUNT] = {};
        ColorButton* button = picker->color_buttons;
        v2f history_start = transform(v2f{(f32)button->x, (f32)button->y});
        v4f history_layout = {history_start.x, history_start.y, 2.0f * button->w / w,
                             2.0f * (button->next->x - button->x) / w};
        gl::set_uniform_vec4(program, "u_history_layout", 1, history_layout.d);
        gl::set_uniform_f(program, "u_history_border", 2.0f / w);
        for ( int i = 0; i < PICKER_HISTORY_COUNT; ++i, button = button->next ) {
            colors[i] = button->rgba;
        }
        gl::set_uniform_vec4(program, "u_colors", PICKER_HISTORY_COUNT, colors[0].d);
    }

    // Update VBO for picker
    {
        Rect rect = hud ? bounds : get_bounds_for_picker_and_colors(picker);
        // convert to clip space
        v2i screen_size = {r->width, r->height};
        float top = (float)rect.top / screen_size.h;
        float bottom = (float)rect.bottom / screen_size.h;
        float left = (float)rect.left / screen_size.w;
        float right = (float)rect.right / screen_size.w;
        top = (top*2.0f - 1.0f) * -1;
        bottom = (bottom*2.0f - 1.0f) *-1;
        left = left*2.0f - 1.0f;
        right = right*2.0f - 1.0f;
        // a------d
        // |  \   |
        // |    \ |
        // b______c
        GLfloat data[] =
        {
            left, top,
            left, bottom,
            right, bottom,
            right, top,
        };
        // Normalized positions: the wheel's square maps to [-1,1], the rest of the panel around it.
        v2f tl = transform(v2f{(f32)rect.left, (f32)rect.top});
        v2f br = transform(v2f{(f32)rect.right, (f32)rect.bottom});
        GLfloat norm[] =
        {
            tl.x, tl.y,
            tl.x, br.y,
            br.x, br.y,
            br.x, tl.y,
        };

        // Create buffers and upload
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        DEBUG_gl_mark_buffer(vbo);
        glBufferData(GL_ARRAY_BUFFER, array_count(data)*sizeof(*data), data, GL_STATIC_DRAW);

        glBindBuffer(GL_ARRAY_BUFFER, vbo_norm);
        DEBUG_gl_mark_buffer(vbo_norm);
        glBufferData(GL_ARRAY_BUFFER, array_count(norm)*sizeof(*norm), norm, GL_STATIC_DRAW);
    }
}

void
gpu_update_picker(RenderBackend* r, ColorPicker* picker)
{
    if (r->portable_canvas) return;
    gpu_upload_picker(r, r->picker_program, r->vbo_picker, r->vbo_picker_norm, picker, false);
}

void
gpu_update_hud_picker(RenderBackend* r, ColorPicker* picker)
{
    if (r->portable_canvas) {
        if (picker) draw_sdl_picker(ImGui::GetForegroundDrawList(),*picker,true);
        return;
    }
    r->hud_picker_visible = picker != NULL;
    if ( !picker ) { return; }
    if ( r->vbo_hud_picker == 0 ) {
        glGenBuffers(1, &r->vbo_hud_picker);
        glGenBuffers(1, &r->vbo_hud_picker_norm);
    }
    gpu_upload_picker(r, r->hud_picker_program, r->vbo_hud_picker, r->vbo_hud_picker_norm, picker, true);
}

static void
gpu_draw_picker_quad(GLuint program, GLuint vbo, GLuint vbo_norm)
{
    gl::use_program(program);
    GLint loc = glGetAttribLocation(program, "a_position");
    if ( loc < 0 ) { return; }
    DEBUG_gl_validate_buffer(vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray((GLuint)loc);
    GLint loc_norm = glGetAttribLocation(program, "a_norm");
    if ( loc_norm >= 0 ) {
        DEBUG_gl_validate_buffer(vbo_norm);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_norm);
        glVertexAttribPointer((GLuint)loc_norm, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray((GLuint)loc_norm);
    }
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
}

// Draw inside an ImGui command without modifying its vertex array or shader state.
void
gpu_draw_ui_picker(RenderBackend* r, f32 left, f32 top, f32 right, f32 bottom)
{
    if ( !r ) { return; }
    GLint program, vao, buffer, scissor[4], viewport[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer);
    glGetIntegerv(GL_SCISSOR_BOX, scissor);
    glGetIntegerv(GL_VIEWPORT, viewport);

    glBindVertexArray(r->vao);
    glScissor((GLint)left, viewport[3] - (GLint)bottom, (GLsizei)(right - left), (GLsizei)(bottom - top));
    gpu_draw_picker_quad(r->picker_program, r->vbo_picker, r->vbo_picker_norm);

    glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
    glBindVertexArray((GLuint)vao);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)buffer);
    gl::use_program((GLuint)program);
}

void
gpu_render_hud_picker(RenderBackend* r)
{
    if ( !r->hud_picker_visible ) { return; }
    PUSH_GRAPHICS_GROUP("hud picker");
    glViewport(0, 0, r->width, r->height);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // The shader outputs premultiplied alpha.
    gpu_draw_picker_quad(r->hud_picker_program, r->vbo_hud_picker, r->vbo_hud_picker_norm);
    glDisable(GL_BLEND);
    glEnable(GL_SCISSOR_TEST);
    gl::use_program(0);
    POP_GRAPHICS_GROUP();
}

GL_DEBUG_CALLBACK(milton_gl_debug_callback)
{
    switch ( type ) {
        case GL_DEBUG_TYPE_ERROR:
        case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR:
        case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR:
        case GL_DEBUG_SOURCE_APPLICATION: {
            milton_log("[OpenGl Debug message (severity: %d)]: %s\n", severity, message);
        } break;
    }
}

// Compare magnification and minification symmetrically. A recent overview
// must not obscure a cached image close to the requested resolution.
static double canvas_scale_error(double source,double target)
{
    return source>target ? source/target : target/source;
}

// The small list of intersecting views is already in recency order.
// Preserve that order for equal resolutions.
template<class T,class Before>
static void canvas_order_views(std::vector<T>& views,Before before)
{
    for (size_t i=1;i<views.size();++i) {
        T entry=views[i];
        size_t j=i;
        while (j && before(entry,views[j-1])) {
            views[j]=views[j-1];
            --j;
        }
        views[j]=entry;
    }
}
