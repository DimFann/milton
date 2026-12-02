// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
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
};

struct RenderElement
{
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
    GLuint  vbo_mask;     // Triangle fans of the stroke's clip chain, relative to render_center.
    i32     masked;       // Non-zero: pixels are limited by the clip chain.
    i32     mask_hidden;  // The clip chain excludes the whole stroke.
    i32     mask_levels;  // Fans in vbo_mask; level k uses stencil bit k.
    i32     mask_ref;     // Stencil bits that must be set (non-inverted levels); the others must be clear.
    i32     mask_first[STROKE_MASK_MAX_DEPTH];
    i32     mask_count[STROKE_MASK_MAX_DEPTH];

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
    GLint u_brush_color, u_radius, u_shape, u_dynamic_angle;
    GLint u_size_pressure, u_size_min, u_shape_axis, u_shape_aspect;
    GLint u_use_pressure, u_use_distance, u_master_alpha, u_opacity_min, u_hardness;
    GLint u_from_info, u_aa_rim;
};

static void
cache_stroke_shader_locations(GLuint program, StrokeShaderLocations* loc)
{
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
    loc->u_use_pressure = glGetUniformLocation(program, "u_use_pressure");
    loc->u_use_distance = glGetUniformLocation(program, "u_use_distance");
    loc->u_master_alpha = glGetUniformLocation(program, "u_master_alpha");
    loc->u_opacity_min = glGetUniformLocation(program, "u_opacity_min");
    loc->u_hardness = glGetUniformLocation(program, "u_hardness");
    loc->u_from_info = glGetUniformLocation(program, "u_from_info");
    loc->u_aa_rim = glGetUniformLocation(program, "u_aa_rim");
}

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
struct CanvasWorker;
static void canvas_worker_invalidate(RenderBackend* r);
static bool canvas_worker_has_result(RenderBackend* r);

struct RenderBackend
{
    CanvasWorker* canvas_worker;
    bool background_context;
    SDL_atomic_t* cancel_generation;
    int request_generation;
    CanvasTileCache* tiles;
    Arena* tile_arena;
    Layer* tile_root;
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
    GLuint canvas_texture;
    GLuint eraser_texture;
    GLuint helper_texture;  // Used for various effects..
    GLuint stencil_texture;
    GLuint stroke_info_texture;
    GLuint opacity_stroke_texture;
    GLuint blur_brush_textures[2];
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
    u8* sampling_pixels;
    CanvasView sampling_view;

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

enum GLVendor
{
    GLVendor_NVIDIA,
    GLVendor_INTEL,
    GLVendor_AMD,
    GLVendor_UNKNOWN,
};

SDL_atomic_t DEBUG_g_buffers[100000];

static void
DEBUG_gl_mark_buffer(GLuint buffer)
{
    mlt_assert(buffer < 100000);
    SDL_AtomicSet(&DEBUG_g_buffers[buffer], 1);
}

static void
DEBUG_gl_unmark_buffer(GLuint buffer)
{
    mlt_assert(buffer < 100000);
    SDL_AtomicSet(&DEBUG_g_buffers[buffer], 0);
}

static void
DEBUG_gl_validate_buffer(GLuint buffer)
{
    mlt_assert(buffer < 100000);
    mlt_assert(SDL_AtomicGet(&DEBUG_g_buffers[buffer]));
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

RenderBackend*
gpu_allocate_render_backend(Arena* arena)
{
    RenderBackend* p = arena_alloc_elem(arena, RenderBackend);
    p->navigation_cache_budget = 512ULL * 1024 * 1024;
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
    gpu_upload_picker(r, r->picker_program, r->vbo_picker, r->vbo_picker_norm, picker, false);
}

void
gpu_update_hud_picker(RenderBackend* r, ColorPicker* picker)
{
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
    gl::use_program(0);
    POP_GRAPHICS_GROUP();
}

void
gpu_update_brush_outline(RenderBackend* r, i32 cx, i32 cy, i32 radius,
                         BrushOutlineEnum outline_enum, v4f color,
                         i32 shape, f32 shape_aspect, f32 shape_angle_deg)
{
    r->brush_outline_visible = radius >= 0;
    if ( !r->brush_outline_visible ) { return; }
    if ( r->vbo_outline == 0 ) {
        mlt_assert(r->vbo_outline_sizes == 0);
        glGenBuffers(1, &r->vbo_outline);
        glGenBuffers(1, &r->vbo_outline_sizes);
    }
    mlt_assert(r->vbo_outline_sizes != 0);

    // A rectangle's corners reach past its long half-extent.
    float reach = (shape == 1) ? sqrtf(1.0f + shape_aspect*shape_aspect) : 1.0f;
    float radius_plus_girth = radius*reach + 4.0f; // Girth defined in outline.f.glsl

    auto w = r->width;
    auto h = r->height;

    // Normalized to [-1,1]
    GLfloat data[] = {
        2*((cx-radius_plus_girth) / w)-1,  -2*((cy-radius_plus_girth) / h)+1,
        2*((cx-radius_plus_girth) / w)-1,  -2*((cy+radius_plus_girth) / h)+1,
        2*((cx+radius_plus_girth) / w)-1,  -2*((cy+radius_plus_girth) / h)+1,
        2*((cx+radius_plus_girth) / w)-1,  -2*((cy-radius_plus_girth) / h)+1,
    };

    GLfloat sizes[] = {
        -radius_plus_girth, -radius_plus_girth,
        -radius_plus_girth,  radius_plus_girth,
         radius_plus_girth,  radius_plus_girth,
         radius_plus_girth, -radius_plus_girth,
    };

    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline_sizes);
    DEBUG_gl_mark_buffer(r->vbo_outline_sizes);
    glBufferData(GL_ARRAY_BUFFER, array_count(sizes)*sizeof(*sizes), sizes, GL_DYNAMIC_DRAW);

    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline);
    DEBUG_gl_mark_buffer(r->vbo_outline);
    glBufferData(GL_ARRAY_BUFFER, array_count(data)*sizeof(*data), data, GL_DYNAMIC_DRAW);

    gl::set_uniform_i(r->outline_program, "u_radius", radius);
    gl::set_uniform_i(r->outline_program, "u_shape", shape);
    gl::set_uniform_vec2(r->outline_program, "u_shape_axis",
                         cosf(shape_angle_deg * 3.14159265f / 180.0f), sinf(shape_angle_deg * 3.14159265f / 180.0f));
    gl::set_uniform_f(r->outline_program, "u_shape_aspect", shape_aspect);
    if ( outline_enum == BrushOutline_FILL ) {
        gl::set_uniform_i(r->outline_program, "u_fill", true);
        gl::set_uniform_vec4(r->outline_program, "u_color", 1, color.d);
    }
    else if ( outline_enum == BrushOutline_NO_FILL ) {
        gl::set_uniform_i(r->outline_program, "u_fill", false);
    }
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


b32
gpu_init(RenderBackend* r, CanvasView* view, ColorPicker* picker)
{
    #if MILTON_DEBUG
        glEnable(GL_DEBUG_OUTPUT);
        if (glDebugMessageCallback) {  glDebugMessageCallback(milton_gl_debug_callback, NULL); }
    #endif

    r->stroke_z = MAX_DEPTH_VALUE - 20;

    {
        GLfloat viewport_dims[2] = {};
        glGetFloatv(GL_MAX_VIEWPORT_DIMS, viewport_dims);
        milton_log("Maximum viewport dimensions, %fx%f\n", viewport_dims[0], viewport_dims[1]);
        r->viewport_limits[0] = viewport_dims[0];
        r->viewport_limits[1] = viewport_dims[1];
    }

    // r->current_color = {-1,-1,-1,-1};
    // r->current_radius = -1;

    glEnable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);
    bool result = true;

    // Create a single VAO and bind it.
    #if USE_GL_3_2
        glGenVertexArrays(1, &r->vao);
        glBindVertexArray(r->vao);
    #endif

    GLVendor vendor = GLVendor_UNKNOWN;
    {
        char *vendor_string = (char *)glGetString(GL_VENDOR);
        if ( vendor_string ) {
            if ( strcmp("NVIDIA Corporation", vendor_string) == 0 ) {
                vendor = GLVendor_NVIDIA;
            }
            else if ( strcmp("AMD", vendor_string) == 0 ) {
                vendor = GLVendor_AMD;
            }
            else if ( strcmp("Intel", vendor_string) == 0 ) {
                vendor = GLVendor_INTEL;
            }
        }
        milton_log("Vendor string: \"%s\"\n", vendor_string);
    }
    // Quad that fills the screen.
    {
        // a------d
        // |  \   |
        // |    \ |
        // b______c
        //  Triangle fan:
        GLfloat quad_data[] = {
            -1 , -1 , // a
            -1 , 1  , // b
            1  , 1  , // c
            1  , -1 , // d
        };

        // Create buffers and upload
        GLuint vbo = 0;
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        DEBUG_gl_mark_buffer(vbo);
        glBufferData(GL_ARRAY_BUFFER, array_count(quad_data)*sizeof(*quad_data), quad_data, GL_STATIC_DRAW);

        float u = 1.0f;
        GLfloat uv_data[] = {
            0,0,
            0,u,
            u,u,
            u,0,
        };
        GLuint vbo_uv = 0;
        glGenBuffers(1, &vbo_uv);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_uv);
        DEBUG_gl_mark_buffer(vbo_uv);
        glBufferData(GL_ARRAY_BUFFER, array_count(uv_data)*sizeof(*uv_data), uv_data, GL_STATIC_DRAW);
        r->vbo_screen_uv = vbo_uv;

        r->vbo_screen_quad = vbo;

        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_quad_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_quad_f, GL_FRAGMENT_SHADER);
        r->quad_program = glCreateProgram();
        gl::link_program(r->quad_program, objs, array_count(objs));
    }

    GLuint stroke_vs = gl::compile_shader(g_stroke_raster_v, GL_VERTEX_SHADER);

    {  // Stroke raster program
        GLuint objs[2];

        char* config_string = "";
        if ( gl::check_flags(GLHelperFlags_SAMPLE_SHADING) ) {
            if ( vendor == GLVendor_NVIDIA ) {
                config_string =
                        "#define HAS_SAMPLE_SHADING 1 \n"
                        "#define VENDOR_NVIDIA 1 \n";
            }
            else if ( vendor == GLVendor_INTEL ) {
                config_string =
                    "#define HAS_SAMPLE_SHADING 1 \n"
                    "#define VENDOR_INTEL 1 \n";
            }
            else {
                config_string =
                        "#define HAS_SAMPLE_SHADING 1 \n";
            }
        }

        objs[0] = stroke_vs;
        objs[1] = gl::compile_shader(g_stroke_raster_f, GL_FRAGMENT_SHADER, config_string);

        r->stroke_program = glCreateProgram();

        gl::link_program(r->stroke_program, objs, array_count(objs));
    }
    // Stroke eraser
    {
        GLuint objs[2];
        objs[0] = stroke_vs;
        objs[1] = gl::compile_shader(g_stroke_eraser_f, GL_FRAGMENT_SHADER);

        r->stroke_eraser_program = glCreateProgram();
        gl::link_program(r->stroke_eraser_program, objs, array_count(objs));

        gl::set_uniform_i(r->stroke_eraser_program, "u_info", 1);
    }
    // Stroke info program
    {
        GLuint objs[2];
        objs[0] = stroke_vs;
        objs[1] = gl::compile_shader(g_stroke_info_f, GL_FRAGMENT_SHADER);

        r->stroke_info_program = glCreateProgram();
        gl::link_program(r->stroke_info_program, objs, array_count(objs));

    }
    // Stroke fill program
    {
        GLuint objs[2];
        objs[0] = stroke_vs;

        r->stroke_fill_program_distance = glCreateProgram();
        r->stroke_fill_program_pressure = glCreateProgram();
        r->stroke_fill_program_pressure_distance = glCreateProgram();

        objs[1] = gl::compile_shader(g_stroke_fill_f, GL_FRAGMENT_SHADER);
        gl::link_program(r->stroke_fill_program_pressure, objs, array_count(objs));

        objs[1] = gl::compile_shader(g_stroke_fill_f, GL_FRAGMENT_SHADER, "", "#define DISTANCE_TO_OPACITY 1\n#define PRESSURE_TO_OPACITY 0\n");
        gl::link_program(r->stroke_fill_program_distance, objs, array_count(objs));

        objs[1] = gl::compile_shader(g_stroke_fill_f, GL_FRAGMENT_SHADER, "", "#define DISTANCE_TO_OPACITY 1\n");
        gl::link_program(r->stroke_fill_program_pressure_distance, objs, array_count(objs));

        GLuint ps[] = {
            r->stroke_fill_program_pressure,
            r->stroke_fill_program_pressure_distance,
            r->stroke_fill_program_distance,
        };
        for (auto p : ps) {
            gl::set_uniform_i(p, "u_info", 0);
        }
    }
    // Stroke clear program
    {
        GLuint objs[2];
        objs[0] = stroke_vs;
        objs[1] = gl::compile_shader(g_stroke_clear_f, GL_FRAGMENT_SHADER);

        r->stroke_clear_program = glCreateProgram();
        gl::link_program(r->stroke_clear_program, objs, array_count(objs));
    }
    {  // Color picker program
        r->picker_program = glCreateProgram();
        GLuint objs[2] = {};

        // g_picker_* generated by shadergen.cc
        objs[0] = gl::compile_shader(g_picker_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_picker_f, GL_FRAGMENT_SHADER);
        gl::link_program(r->picker_program, objs, array_count(objs));
        gl::set_uniform_i(r->picker_program, "u_canvas", 0);

        // The HUD gets its own shader objects because release deletes each program's attached shaders.
        r->hud_picker_program = glCreateProgram();
        GLuint hud_objs[2] = {};
        hud_objs[0] = gl::compile_shader(g_picker_v, GL_VERTEX_SHADER);
        hud_objs[1] = gl::compile_shader(g_picker_f, GL_FRAGMENT_SHADER);
        gl::link_program(r->hud_picker_program, hud_objs, array_count(hud_objs));
    }
    {  // Layer blend program
        r->layer_blend_program = glCreateProgram();
        GLuint objs[2] = {};

        objs[0] = gl::compile_shader(g_layer_blend_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_layer_blend_f, GL_FRAGMENT_SHADER);
        gl::link_program(r->layer_blend_program, objs, array_count(objs));
        gl::set_uniform_i(r->layer_blend_program, "u_canvas", 0);
    }
    {  // Brush outline program
        r->outline_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_outline_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_outline_f, GL_FRAGMENT_SHADER);

        gl::link_program(r->outline_program, objs, array_count(objs));
    }
    {  // Exporter program
        r->exporter_program = glCreateProgram();

        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_exporter_rect_f, GL_FRAGMENT_SHADER);

        gl::link_program(r->exporter_program, objs, array_count(objs));
        gl::set_uniform_i(r->exporter_program, "u_canvas", 0);
    }
    {
        r->texture_fill_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_texture_fill_f, GL_FRAGMENT_SHADER);

        gl::link_program(r->texture_fill_program, objs, array_count(objs));
        gl::set_uniform_i(r->texture_fill_program, "u_canvas", 0);
    }
    {
        r->postproc_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_postproc_f, GL_FRAGMENT_SHADER);

        gl::link_program(r->postproc_program, objs, array_count(objs));
        gl::set_uniform_i(r->postproc_program, "u_canvas", 0);
    }
    {
        r->blur_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_blur_f, GL_FRAGMENT_SHADER);
        gl::link_program(r->blur_program, objs, array_count(objs));
        gl::set_uniform_i(r->blur_program, "u_canvas", 0);
    }
    {
        r->blur_brush_program = glCreateProgram();
        GLuint objs[] = { gl::compile_shader(g_simple_v, GL_VERTEX_SHADER),
                          gl::compile_shader(g_blur_brush_f, GL_FRAGMENT_SHADER) };
        gl::link_program(r->blur_brush_program, objs, array_count(objs));
        gl::set_uniform_i(r->blur_brush_program, "u_canvas", 0);
        gl::set_uniform_i(r->blur_brush_program, "u_blurred", 1);
        gl::set_uniform_i(r->blur_brush_program, "u_mask", 2);
    }
#if MILTON_DEBUG
    {  // Simple program
        r->simple_program = glCreateProgram();

        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_simple_f, GL_FRAGMENT_SHADER);

        gl::link_program(r->simple_program, objs, array_count(objs));
    }
#endif

    cache_stroke_shader_locations(r->stroke_program, &r->stroke_locations);
    cache_stroke_shader_locations(r->stroke_eraser_program, &r->stroke_eraser_locations);
    cache_stroke_shader_locations(r->stroke_clear_program, &r->stroke_clear_locations);
    cache_stroke_shader_locations(r->stroke_info_program, &r->stroke_info_locations);
    cache_stroke_shader_locations(r->stroke_fill_program_pressure, &r->stroke_fill_pressure_locations);

    // Framebuffer object for canvas. Layer buffer
    {
        r->canvas_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h);
        r->eraser_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h);

        r->helper_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h);

        // Stroke info buffer
        {
            r->stroke_info_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h);
            print_framebuffer_status();
        }


        r->stencil_texture = gl::new_depth_stencil_texture(view->screen_size.w, view->screen_size.h);

        // Create framebuffer object.
        GLenum texture_target;
        texture_target = GL_TEXTURE_2D;
        r->fbo = gl::new_fbo(r->canvas_texture, r->stencil_texture, texture_target);
        glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
        print_framebuffer_status();
        glBindFramebufferEXT(GL_FRAMEBUFFER, 0);
    }
    // VBO for picker
    glGenBuffers(1, &r->vbo_picker);
    glGenBuffers(1, &r->vbo_picker_norm);

    // Call gpu_update_picker() to initialize the color picker
    if ( picker ) { gpu_update_picker(r, picker); }
    r->width = r->allocated_width = view->screen_size.w;
    r->height = r->allocated_height = view->screen_size.h;
    return result;
}

void
gpu_resize(RenderBackend* r, CanvasView* view)
{
    r->replay_valid = false;
    r->width = view->screen_size.w;
    r->height = view->screen_size.h;
    if ( r->allocated_width == r->width && r->allocated_height == r->height ) { return; }
    r->allocated_width = r->width;
    r->allocated_height = r->height;

    gl::resize_color_texture(r->eraser_texture, r->width, r->height);
    gl::resize_color_texture(r->canvas_texture, r->width, r->height);
    gl::resize_color_texture(r->helper_texture, r->width, r->height);
    gl::resize_color_texture(r->stroke_info_texture, r->width, r->height);
    if ( r->opacity_stroke_texture ) {
        gl::resize_color_texture(r->opacity_stroke_texture, r->width, r->height);
    }
    for ( GLuint texture : r->blur_brush_textures ) {
        if ( texture ) { gl::resize_color_texture(texture, r->width, r->height); }
    }
    if ( r->replay_layer_texture ) {
        gl::resize_color_texture(r->replay_layer_texture, r->width, r->height);
        gl::resize_color_texture(r->replay_canvas_texture, r->width, r->height);
    }
    gl::resize_depth_stencil_texture(r->stencil_texture, r->width, r->height);
}

void
gpu_reset_render_flags(RenderBackend* r, int flags)
{
    r->flags = flags;
}

void
gpu_update_scale(RenderBackend* r, i32 scale)
{
    if ( r->scale != scale ) { r->replay_valid = false; }
    r->scale = scale;
    GLuint ps[] = {
        r->stroke_program,
        r->stroke_eraser_program,
        r->stroke_info_program,
        r->stroke_fill_program_pressure,
        r->stroke_fill_program_pressure_distance,
        r->stroke_fill_program_distance,
        r->stroke_clear_program,
    };
    for (sz i = 0; i < array_count(ps); ++i) {
        gl::set_uniform_i(ps[i], "u_scale", scale);
    }
}

void
gpu_update_export_rect(RenderBackend* r, Exporter* exporter)
{
    if ( r->vbo_exporter == 0 ) {
        glGenBuffers(1, &r->vbo_exporter);
        mlt_assert(r->exporter_indices == 0);
        glGenBuffers(1, &r->exporter_indices);
    }

    i32 x = min(exporter->pivot.x, exporter->needle.x);
    i32 y = min(exporter->pivot.y, exporter->needle.y);
    i32 w = MLT_ABS(exporter->pivot.x - exporter->needle.x);
    i32 h = MLT_ABS(exporter->pivot.y - exporter->needle.y);

    float left = 2*((float)    x/(r->width))-1;
    float right = 2*((GLfloat)(x+w)/(r->width))-1;
    float top = -(2*((GLfloat)y    /(r->height))-1);
    float bottom = -(2*((GLfloat)(y+h)/(r->height))-1);

    // Normalize to [-1,1]^2
    v2f normalized_rect[] = {
        { 2*((GLfloat)    x/(r->width))-1, -(2*((GLfloat)y    /(r->height))-1) },
        { 2*((GLfloat)    x/(r->width))-1, -(2*((GLfloat)(y+h)/(r->height))-1) },
        { 2*((GLfloat)(x+w)/(r->width))-1, -(2*((GLfloat)(y+h)/(r->height))-1) },
        { 2*((GLfloat)(x+w)/(r->width))-1, -(2*((GLfloat)y    /(r->height))-1) },
    };

    float px = 2.0f;
    float line_width = px / r->height;

    float toparr[] = {
        // Top quad
        left, top - line_width/2,
        left, top + line_width/2,
        right, top + line_width/2,
        right, top - line_width/2,

        // Bottom quad
        left, bottom-line_width/2,
        left, bottom+line_width/2,
        right, bottom+line_width/2,
        right, bottom-line_width/2,

        // Left
        left-line_width/2, top,
        left-line_width/2, bottom,
        left+line_width/2, bottom,
        left+line_width/2, top,

        // Right
        right-line_width/2, top,
        right-line_width/2, bottom,
        right+line_width/2, bottom,
        right+line_width/2, top,
    };
    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_exporter);
    DEBUG_gl_mark_buffer(r->vbo_exporter);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)array_count(toparr)*sizeof(*toparr), toparr, GL_DYNAMIC_DRAW);

    u16 indices[] = {
        // top
        0,1,2,
        2,3,0,

        // bottom
        4,5,6,
        6,7,4,

        // left
        8,9,10,
        10,11,8,

        // right
        12,13,14,
        14,15,12,
    };
    glBindBuffer(GL_ARRAY_BUFFER, r->exporter_indices);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)array_count(indices)*sizeof(*indices), indices, GL_STATIC_DRAW);

    r->exporter_indices_count = array_count(indices);
}

void
gpu_update_background(RenderBackend* r, v3f background_color)
{
    if ( r->background_color != background_color ) { r->replay_valid = false; }
    r->background_color = background_color;
}

void
gpu_set_background_preview(RenderBackend* r, bool active, v3f original, v3f preview)
{
    r->preview_background = active;
    r->preview_background_from = original;
    r->preview_background_to = preview;
}

void
gpu_get_viewport_limits(RenderBackend* r, float* out_viewport_limits)
{
    if ( out_viewport_limits ) {
        out_viewport_limits[0] = r->viewport_limits[0];
        out_viewport_limits[1] = r->viewport_limits[1];
    }
}

i32
gpu_get_num_clipped_strokes(Layer* root_layer)
{
    i32 count = 0;
    #if MILTON_ENABLE_PROFILING
    for ( Layer* l = root_layer; l != NULL; l = l->next ) {
        StrokeList strokes = l->strokes;
        for ( i64 si = 0; si < strokes.count; ++si ) {
            Stroke* s = strokes[si];
            RenderElement* re = get_render_element(s->render_handle);
            if ( re && re->vbo_stroke != 0 ) {
                ++count;
            }
        }
    }
    #endif
    return count;
}

static void
set_screen_size(RenderBackend* r, float* fscreen)
{
    GLuint programs[] = {
        r->stroke_program,
        r->stroke_eraser_program,
        r->stroke_info_program,
        r->stroke_fill_program_pressure,
        r->stroke_fill_program_pressure_distance,
        r->stroke_fill_program_distance,
        r->stroke_clear_program,
        r->layer_blend_program,
        r->texture_fill_program,
        r->exporter_program,
        r->picker_program,
        r->hud_picker_program,
        r->postproc_program,
        r->blur_program,
        r->blur_brush_program,
    };
    for ( u64 pi = 0; pi < array_count(programs); ++pi ) {
        gl::set_uniform_vec2(programs[pi], "u_screen_size", 1, fscreen);
    }
}

static
v2f
relative_to_render_center(RenderBackend* r, v2l point)
{
    v2f result = {(f32)canvas_coordinate_difference(point.x, r->render_center.x),
                  (f32)canvas_coordinate_difference(point.y, r->render_center.y)};
    return result;
}

static i64
gpu_render_chunk_size(i64 scale)
{
    // Keep the origin within a few thousand screen pixels without rebasing on every pan.
    i64 chunk = 1 << 14;
    i64 target = min(max(scale, (i64)1), RENDER_CHUNK_SIZE_LIMIT / 4096) * 4096;
    while ( chunk < target ) { chunk *= 2; }
    return chunk;
}

static void
gpu_update_view(RenderBackend* r, CanvasView* view)
{
    v2i center = view->zoom_center;
    v2l pan = view->pan_center;

    r->precision_view_extent = 0;
    if ( view->scale > 0 && view->scale <= INT32_MAX
         && view->screen_size.x > 0 && view->screen_size.y > 0 ) {
        double pan_x = fabs(canvas_coordinate_difference(pan.x, r->render_center.x));
        double pan_y = fabs(canvas_coordinate_difference(pan.y, r->render_center.y));
        double pixels = max(pan_x, pan_y) / (double)view->scale
                        + fabs((double)center.x) + fabs((double)center.y)
                        + view->screen_size.x + view->screen_size.y + 2.0;
        if ( pixels <= (double)GPU_PRECISION_VIEW_PIXELS ) {
            i64 bucket = 1;
            while ( bucket < pixels ) { bucket *= 2; }
            r->precision_view_extent = bucket * view->scale;
        }
    }

    GLuint ps[] = {
        r->stroke_program,
        r->stroke_eraser_program,
        r->stroke_info_program,
        r->stroke_fill_program_pressure,
        r->stroke_fill_program_pressure_distance,
        r->stroke_fill_program_distance,
        r->stroke_clear_program,
    };

    f32 cos_angle = cosf(view->angle);
    f32 sin_angle = sinf(view->angle);

    // GLSL is column-major
    // Rotation composed with an optional horizontal mirror: M = R*F, inverse = F*R^T.
    f32 flip = view->flipped ? -1.0f : 1.0f;
    f32 matrix[] = { cos_angle * flip, sin_angle * flip, -sin_angle, cos_angle };

    f32 matrix_inverse[] = { flip * cos_angle, -sin_angle, flip * sin_angle, cos_angle };

    for (sz i = 0; i < array_count(ps); ++i) {
        gl::set_uniform_mat2(ps[i], "u_rotation", matrix);
        gl::set_uniform_mat2(ps[i], "u_rotation_inverse", matrix_inverse);
        gl::set_uniform_vec2(ps[i], "u_pan_center", 1, relative_to_render_center(r, pan).d);
        gl::set_uniform_vec2i(ps[i], "u_zoom_center", 1, center.d);
    }

    gpu_update_scale(r, view->scale);
    float fscreen[] = { (float)view->screen_size.x, (float)view->screen_size.y };
    set_screen_size(r, fscreen);
}

void
gpu_update_canvas(RenderBackend* r, CanvasState* canvas, CanvasView* view)
{
    r->replay_valid = false;
    i64 chunk = gpu_render_chunk_size(view->scale);
    v2l center = {(view->pan_center.x / chunk) * chunk, (view->pan_center.y / chunk) * chunk};
    if ( center != r->render_center ) {
        r->render_center = center;
        gpu_free_strokes(r, canvas, false);
    }
    gpu_update_view(r, view);
}

static i64
gpu_stroke_padding_scale(i32 scale)
{
    mlt_assert(scale > 0);
    i64 result = 1;
    while ( result < scale ) { result *= 2; }
    return result;
}

struct ClippedSegment
{
    v2f a, b;
    f32 pressure_a, pressure_b;
    f32 angle_a, angle_b;
};

static bool
gpu_clip_segment(RenderBackend* r, Stroke* stroke, i64 index, ClippedSegment* clipped)
{
    if ( !r->precision_view_extent || index < 0 || index >= stroke->num_points - 1
         || !(stroke->pressures[index] >= 0.0f && stroke->pressures[index] <= 1.0f)
         || !(stroke->pressures[index + 1] >= 0.0f && stroke->pressures[index + 1] <= 1.0f)
         || stroke->brush.radius < 0 || stroke->brush.radius > (i64)r->scale * 1024 ) {
        return false;
    }
    f32 angle_a = stroke->angles ? stroke->angles[index] : 0.0f;
    f32 angle_b = stroke->angles ? stroke->angles[index + 1] : 0.0f;
    bool varying_rectangle_angle = false;
    f32 angle_delta = 0.0f;
    int angle_pieces = 1;
    if ( stroke->brush.shape == BrushShape_RECTANGLE ) {
        if ( !(stroke->brush.shape_aspect >= 0.05f && stroke->brush.shape_aspect <= 1.0f) ) {
            return false;
        }
        if ( stroke->angles ) {
            if ( !(angle_a >= -1000000.0f && angle_a <= 1000000.0f)
                 || !(angle_b >= -1000000.0f && angle_b <= 1000000.0f) ) { return false; }
            if ( angle_a != angle_b ) {
                if ( !(angle_a >= -4.0f && angle_a <= 4.0f
                       && angle_b >= -4.0f && angle_b <= 4.0f) ) { return false; }
                varying_rectangle_angle = true;
            }
        } else {
            double x = stroke->brush.shape_axis_x, y = stroke->brush.shape_axis_y;
            double length_squared = x * x + y * y;
            if ( !(length_squared >= 0.99999 && length_squared <= 1.00001) ) { return false; }
        }
    } else if ( stroke->brush.shape != BrushShape_ROUND ) {
        return false;
    }
    double ax = canvas_coordinate_difference(stroke->points[index].x, r->render_center.x);
    double ay = canvas_coordinate_difference(stroke->points[index].y, r->render_center.y);
    double bx = canvas_coordinate_difference(stroke->points[index + 1].x, r->render_center.x);
    double by = canvas_coordinate_difference(stroke->points[index + 1].y, r->render_center.y);
    double largest = max(max(fabs(ax), fabs(ay)), max(fabs(bx), fabs(by)));
    double limit = (double)r->precision_view_extent + 2.0 * stroke->brush.radius;
    // Outside this range, double-precision interpolation itself can lose pixel accuracy.
    if ( largest <= limit * 8.0 || largest > (double)r->scale * GPU_PRECISION_ENDPOINT_PIXELS ) {
        return false;
    }
    double dx = canvas_coordinate_difference(stroke->points[index + 1].x, stroke->points[index].x);
    double dy = canvas_coordinate_difference(stroke->points[index + 1].y, stroke->points[index].y);
    double t0 = 0.0, t1 = 1.0;
    auto clip_axis = [&](double start, double delta) {
        if ( delta == 0.0 ) { return start >= -limit && start <= limit; }
        double a = (-limit - start) / delta;
        double b = (limit - start) / delta;
        if ( a > b ) { double tmp = a; a = b; b = tmp; }
        t0 = max(t0, a);
        t1 = min(t1, b);
        return t0 <= t1;
    };
    if ( !clip_axis(ax, dx) || !clip_axis(ay, dy) || t0 >= t1 || (t0 == 0.0 && t1 == 1.0) ) {
        return false;
    }
    if ( varying_rectangle_angle ) {
        const f32 pi = 3.141592654f, half_pi = 1.570796327f;
        f32 wrapped = angle_b - angle_a + half_pi;
        angle_delta = wrapped - pi * floorf(wrapped / pi) - half_pi;
        f32 magnitude = fabsf(angle_delta);
        f32 subdivisions = magnitude / 0.196349541f;
        // Avoid CPU/GPU rounding disagreements at the shader's branch boundaries.
        if ( magnitude < 0.00002f
             || fabsf(magnitude - half_pi) < 0.0001f
             || fabsf(subdivisions - roundf(subdivisions)) < 0.0001f ) { return false; }
        angle_pieces = min(max((int)ceilf(subdivisions), 1), 8);
        // The shader chooses the closest original orientation band and also stamps real caps.
        // Only substitute a band when both real caps and all other bands are outside the clip.
        double start = t0 * angle_pieces, end = t1 * angle_pieces;
        int piece = (int)floor(start);
        if ( t0 == 0.0 || t1 == 1.0 || piece != (int)floor(end)
             || start - piece < 0.000001 || piece + 1 - end < 0.000001 ) { return false; }
        f32 piece_start = (f32)piece / angle_pieces;
        f32 piece_end = (f32)(piece + 1) / angle_pieces;
        angle_a = angle_b = angle_a + angle_delta * (piece_start + piece_end) * 0.5f;
    }
    // The info pass weights segments by min(length, radius); preserve its saturated weight.
    double clipped_length = sqrt(dx * dx + dy * dy) * (t1 - t0);
    if ( clipped_length < 2.0 * stroke->brush.radius ) { return false; }
    clipped->a = {(f32)(ax + dx * t0), (f32)(ay + dy * t0)};
    clipped->b = {(f32)(ax + dx * t1), (f32)(ay + dy * t1)};
    double pressure_a = stroke->pressures[index];
    double pressure_delta = (double)stroke->pressures[index + 1] - pressure_a;
    clipped->pressure_a = (f32)(pressure_a + pressure_delta * t0);
    clipped->pressure_b = (f32)(pressure_a + pressure_delta * t1);
    clipped->angle_a = angle_a;
    clipped->angle_b = angle_b;
    return true;
}

static bool
gpu_stroke_needs_cook(RenderElement* element, RenderBackend* r, Stroke* stroke)
{
    if ( !element || !element->vbo_stroke || element->padding_scale < r->scale
         || (element->precision_clip_extent
             && (!r->precision_view_extent || element->precision_clip_extent < r->precision_view_extent
                 || (i64)r->scale * 2 < element->precision_tested_scale
                 || stroke->brush.radius > (i64)r->scale * 1024)) ) {
        return true;
    }
    if ( r->precision_view_extent
         && (element->precision_tested_extent != r->precision_view_extent
             || element->precision_tested_scale != r->scale)
         && element->precision_uncut_max_distance
             > 8.0 * ((double)r->precision_view_extent + 2.0 * stroke->brush.radius) ) {
        // A previously uncut segment may now need clipping, even if another was already clipped.
        // The maximum is a cheap conservative filter; a mixed stroke may recook unnecessarily.
        if ( element->precision_clip_extent ) { return true; }
        for ( i64 i = 0; i + 1 < stroke->num_points; ++i ) {
            ClippedSegment clipped;
            if ( gpu_clip_segment(r, stroke, i, &clipped) ) { return true; }
        }
        element->precision_tested_extent = r->precision_view_extent;
        element->precision_tested_scale = r->scale;
    }
    return false;
}

// Clips a mask polygon to the window [lo, hi] (relative to render_center). Returns the vertex count; *out is malloc'd.
static i64
gpu_clip_mask_polygon(RenderBackend* r, const StrokeMask* mask, double lo_x, double hi_x, double lo_y, double hi_y,
                      double** out_points)
{
    i64 n = mask->count;
    double* in = (double*)malloc((size_t)n * 2 * sizeof(double));
    if ( !in ) { milton_die_gracefully("Cannot allocate mask geometry."); }
    for ( i64 i = 0; i < n; ++i ) {
        in[2*i] = canvas_coordinate_difference(mask->points[i].x, r->render_center.x);
        in[2*i + 1] = canvas_coordinate_difference(mask->points[i].y, r->render_center.y);
    }
    // Sutherland-Hodgman against a convex window preserves the even-odd fill inside the window.
    for ( int edge = 0; edge < 4 && n > 0; ++edge ) {
        int axis = edge / 2;
        double bound = edge == 0 ? lo_x : edge == 1 ? hi_x : edge == 2 ? lo_y : hi_y;
        double sign = (edge % 2 == 0) ? 1.0 : -1.0;
        double* out = (double*)malloc((size_t)n * 4 * sizeof(double));  // At most two outputs per input.
        if ( !out ) { milton_die_gracefully("Cannot allocate mask geometry."); }
        i64 m = 0;
        for ( i64 i = 0; i < n; ++i ) {
            double* a = &in[2*i];
            double* b = &in[2*((i + 1) % n)];
            double da = (a[axis] - bound) * sign;
            double db = (b[axis] - bound) * sign;
            if ( da >= 0 ) { out[2*m] = a[0]; out[2*m + 1] = a[1]; ++m; }
            if ( (da >= 0) != (db >= 0) ) {
                double t = da / (da - db);
                out[2*m] = a[0] + (b[0] - a[0]) * t;
                out[2*m + 1] = a[1] + (b[1] - a[1]) * t;
                ++m;
            }
        }
        free(in);
        in = out;
        n = m;
    }
    *out_points = in;
    return n;
}

static void
gpu_cook_stroke_mask(RenderBackend* r, Stroke* stroke, RenderElement* re, GLenum hint)
{
    StrokeMask* mask = stroke->mask;
    re->masked = mask != NULL;
    re->mask_hidden = false;
    re->mask_levels = 0;
    re->mask_ref = 0;
    if ( !mask ) {
        if ( re->vbo_mask ) { glDeleteBuffers(1, &re->vbo_mask); re->vbo_mask = 0; }
        return;
    }
    // Clip to the stroke footprint (and the precise view window) so the f32 fans stay accurate.
    double pad = 2.0 * (double)stroke->brush.radius + (double)max(r->scale, 1);
    double lo_x = canvas_coordinate_difference(stroke->bounding_rect.left, r->render_center.x) - pad;
    double hi_x = canvas_coordinate_difference(stroke->bounding_rect.right, r->render_center.x) + pad;
    double lo_y = canvas_coordinate_difference(stroke->bounding_rect.top, r->render_center.y) - pad;
    double hi_y = canvas_coordinate_difference(stroke->bounding_rect.bottom, r->render_center.y) + pad;
    if ( r->precision_view_extent ) {
        double limit = (double)r->precision_view_extent + pad;
        lo_x = max(lo_x, -limit); hi_x = min(hi_x, limit);
        lo_y = max(lo_y, -limit); hi_y = min(hi_y, limit);
    }
    DArray<v3f> fan = {};
    for ( StrokeMask* level = mask; level && !re->mask_hidden; level = level->parent ) {
        double* points = NULL;
        i64 n = gpu_clip_mask_polygon(r, level, lo_x, hi_x, lo_y, hi_y, &points);
        if ( n < 3 ) {
            // The window misses the polygon: an inverted level passes everything, a normal one nothing.
            if ( !level->inverted ) { re->mask_hidden = true; }
        } else if ( re->mask_levels < STROKE_MASK_MAX_DEPTH ) {
            i32 k = re->mask_levels++;
            re->mask_first[k] = (i32)fan.count;
            re->mask_count[k] = (i32)n;
            if ( !level->inverted ) { re->mask_ref |= 1 << k; }
            for ( i64 i = 0; i < n; ++i ) { push(&fan, v3f{ (f32)points[2*i], (f32)points[2*i + 1], 0.0f }); }
        }
        free(points);
    }
    if ( !re->mask_hidden && fan.count ) {
        if ( !re->vbo_mask ) { glGenBuffers(1, &re->vbo_mask); }
        glBindBuffer(GL_ARRAY_BUFFER, re->vbo_mask);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(fan.count * sizeof(v3f)), fan.data, hint);
    }
    release(&fan);
}

void
gpu_cook_stroke(Arena* arena, RenderBackend* r, Stroke* stroke, CookStrokeOpt cook_option)
{

    RenderElement** p_render_element = reinterpret_cast<RenderElement**>(&stroke->render_handle);
    RenderElement* render_element = *p_render_element;
    if (render_element == NULL) {
        render_element = arena_alloc_elem(arena, RenderElement);
        *p_render_element = render_element;
    }

    r->stroke_z = (r->stroke_z + 1) % (MAX_DEPTH_VALUE-1);
    const i32 stroke_z = r->stroke_z + 1;

    if ( cook_option == CookStroke_NEW && !gpu_stroke_needs_cook(render_element, r, stroke) ) {
        // We already have our data cooked
        mlt_assert(render_element->vbo_pointa != 0);
        mlt_assert(render_element->vbo_pointb != 0);
    } else {
        auto npoints = stroke->num_points;
        if ( npoints == 1 ) {
            // Create a 2-point stroke and recurse
            Stroke duplicate = *stroke;
            duplicate.num_points = 2;
            Arena scratch_arena = arena_push(arena);
            duplicate.points = arena_alloc_array(&scratch_arena, 2, v2l);
            duplicate.pressures = arena_alloc_array(&scratch_arena, 2, f32);
            duplicate.points[0] = stroke->points[0];  // It will be set relative to the center in the recursed call.
            duplicate.points[1] = stroke->points[0];
            duplicate.pressures[0] = stroke->pressures[0];
            duplicate.pressures[1] = stroke->pressures[0];
            if ( stroke->angles ) {
                duplicate.angles = arena_alloc_array(&scratch_arena, 2, f32);
                duplicate.angles[0] = duplicate.angles[1] = stroke->angles[0];
            }

            gpu_cook_stroke(&scratch_arena, r, &duplicate, cook_option);

            // Copy render element to stroke
            stroke->render_handle = duplicate.render_handle;

            arena_pop(&scratch_arena);
        }
        else if ( npoints > 1 ) {
            // 3 (triangle) *
            // 2 (two per segment) *
            // N-1 (segments per stroke)
            // Reduced to 4 by using indices
            const size_t count_attribs = 4*((size_t)npoints-1);

            // 6 (3 * 2 from count_attribs)
            // N-1 (num segments)
            const size_t count_indices = 6*((size_t)npoints-1);

            size_t count_debug = 0;
            v3f* bounds;
            v4f* apoints;
            v4f* bpoints;
            v3f* debug = NULL;
            u16* indices;
            Arena scratch_arena = arena_push(arena,
                                             count_attribs*sizeof(decltype(*bounds))  // Bounds
                                             + 2*count_attribs*sizeof(decltype(*apoints)) // Attributes a,b
                                             + count_debug*sizeof(decltype(*debug))    // Visualization
                                             + count_indices*sizeof(decltype(*indices)));  // Interpolation points

            bounds  = arena_alloc_array(&scratch_arena, count_attribs, v3f);
            apoints = arena_alloc_array(&scratch_arena, count_attribs, v4f);
            bpoints = arena_alloc_array(&scratch_arena, count_attribs, v4f);
            indices = arena_alloc_array(&scratch_arena, count_indices, u16);
#if STROKE_DEBUG_VIZ
            debug = arena_alloc_array(&scratch_arena, count_debug, v3f);
#endif

            mlt_assert(r->scale > 0);

            size_t bounds_i = 0;
            size_t apoints_i = 0;
            size_t bpoints_i = 0;
            size_t indices_i = 0;
            size_t debug_i = 0;
            i64 padding_scale = gpu_stroke_padding_scale(r->scale);
            i64 precision_clip_extent = 0;
            double precision_uncut_max_distance = 0.0;
            for ( i64 i=0; i < npoints-1; ++i ) {
                v2l source_i = stroke->points[i];
                v2l source_j = stroke->points[i+1];
                v2f point_i = {(f32)canvas_coordinate_difference(source_i.x, r->render_center.x),
                               (f32)canvas_coordinate_difference(source_i.y, r->render_center.y)};
                v2f point_j = {(f32)canvas_coordinate_difference(source_j.x, r->render_center.x),
                               (f32)canvas_coordinate_difference(source_j.y, r->render_center.y)};
                f32 pressure_a = stroke->pressures[i], pressure_b = stroke->pressures[i + 1];
                f32 angle_a = stroke->angles ? stroke->angles[i] : 0.0f;
                f32 angle_b = stroke->angles ? stroke->angles[i+1] : 0.0f;
                ClippedSegment clipped;
                if ( gpu_clip_segment(r, stroke, i, &clipped) ) {
                    point_i = clipped.a;
                    point_j = clipped.b;
                    pressure_a = clipped.pressure_a;
                    pressure_b = clipped.pressure_b;
                    angle_a = clipped.angle_a;
                    angle_b = clipped.angle_b;
                    precision_clip_extent = r->precision_view_extent;
                }
                else if ( stroke->brush.shape == BrushShape_ROUND || stroke->brush.shape == BrushShape_RECTANGLE ) {
                    double ax = fabs(canvas_coordinate_difference(source_i.x, r->render_center.x));
                    double ay = fabs(canvas_coordinate_difference(source_i.y, r->render_center.y));
                    double bx = fabs(canvas_coordinate_difference(source_j.x, r->render_center.x));
                    double by = fabs(canvas_coordinate_difference(source_j.y, r->render_center.y));
                    precision_uncut_max_distance = max(precision_uncut_max_distance, max(max(ax, ay), max(bx, by)));
                }

                Brush brush = stroke->brush;
                // Pad by one pixel so the anti-aliased rim is inside the geometry.
                float pad = (float)padding_scale;
                // A rectangle's corners reach past its long half-extent.
                float reach = 1.0f;
                if ( brush.shape == BrushShape_RECTANGLE ) {
                    reach = sqrtf(1.0f + brush.shape_aspect*brush.shape_aspect);
                }
                const float smin = clamp(brush.pressure_size_min, 0.0f, 1.0f);
                float size_p_i = brush.pressure_size ? smin + (1.0f - smin)*pressure_a : 1.0f;
                float size_p_j = brush.pressure_size ? smin + (1.0f - smin)*pressure_b : 1.0f;
                float radius_i = size_p_i*brush.radius*reach + pad;
                float radius_j = size_p_j*brush.radius*reach + pad;

                u16 idx = (u16)bounds_i;
                if ( source_i == source_j ) {
                    f32 min_x = min(point_i.x - radius_i, point_j.x - radius_j);
                    f32 min_y = min(point_i.y - radius_i, point_j.y - radius_j);
                    f32 max_x = max(point_i.x + radius_i, point_j.x + radius_j);
                    f32 max_y = max(point_i.y + radius_i, point_j.y + radius_j);

                    // Bounding geometry and attributes

                    mlt_assert (bounds_i < ((1<<16)-4));

                    bounds[bounds_i++] = { (float)min_x, (float)min_y, (float)stroke_z };
                    bounds[bounds_i++] = { (float)min_x, (float)max_y, (float)stroke_z };
                    bounds[bounds_i++] = { (float)max_x, (float)max_y, (float)stroke_z };
                    bounds[bounds_i++] = { (float)max_x, (float)min_y, (float)stroke_z };
                } else {
                    // Points are different. Do a coordinate change for a tighter box.
                    double dx = canvas_coordinate_difference(source_j.x, source_i.x);
                    double dy = canvas_coordinate_difference(source_j.y, source_i.y);
                    double length = sqrt(dx * dx + dy * dy);
                    v2f d = {(f32)(dx / length), (f32)(dy / length)};
                    auto basis_change = [&d](v2f v) {
                        v2f res = {
                            v.x * d.x + v.y * d.y,
                            v.x * d.y - v.y * d.x,
                        };

                        return res;
                    };
                    v2f a = basis_change(point_i);
                    v2f b = basis_change(point_j);

                    f32 rad = max(radius_i, radius_j);

                    f32 min_x = min(a.x, b.x) - rad;
                    f32 min_y = min(a.y, b.y) - rad;
                    f32 max_x = max(a.x, b.x) + rad;
                    f32 max_y = max(a.y, b.y) + rad;

                    v2f A = basis_change(v2f{ min_x, min_y });
                    v2f B = basis_change(v2f{ min_x, max_y });
                    v2f C = basis_change(v2f{ max_x, max_y });
                    v2f D = basis_change(v2f{ max_x, min_y });

                    mlt_assert (bounds_i < ((1<<16)-4));

                    bounds[bounds_i++] = { A.x, A.y, (float)stroke_z };
                    bounds[bounds_i++] = { B.x, B.y, (float)stroke_z };
                    bounds[bounds_i++] = { C.x, C.y, (float)stroke_z };
                    bounds[bounds_i++] = { D.x, D.y, (float)stroke_z };
                }

                indices[indices_i++] = (u16)(idx + 0);
                indices[indices_i++] = (u16)(idx + 1);
                indices[indices_i++] = (u16)(idx + 2);

                indices[indices_i++] = (u16)(idx + 2);
                indices[indices_i++] = (u16)(idx + 0);
                indices[indices_i++] = (u16)(idx + 3);

                // Add attributes for each new vertex.
                for ( int repeat = 0; repeat < 4; ++repeat ) {
                    apoints[apoints_i++] = { (float)point_i.x, (float)point_i.y, pressure_a, angle_a };
                    bpoints[bpoints_i++] = { (float)point_j.x, (float)point_j.y, pressure_b, angle_b };
                    #if STROKE_DEBUG_VIZ
                        v3f debug_color;

                        if ( stroke->debug_flags[i] & Stroke::INTERPOLATED ) {
                            debug_color = { 1.0f, 0.0f, 0.0f };
                        }
                        else {
                            debug_color = { 0.0f, 1.0f, 0.0f };
                        }
                        debug[debug_i++] = debug_color;
                    #endif
                }
            }

            mlt_assert(bounds_i == count_attribs);
            mlt_assert(apoints_i == bpoints_i);
            mlt_assert(apoints_i == bounds_i);

            // TODO: check for GL_OUT_OF_MEMORY

            GLuint vbo_stroke = 0;
            GLuint vbo_pointa = 0;
            GLuint vbo_pointb = 0;
            GLuint indices_buffer = 0;
            GLuint vbo_debug = 0;


            GLenum hint = GL_STATIC_DRAW;
            if ( cook_option == CookStroke_UPDATE_WORKING_STROKE ) {
                hint = GL_DYNAMIC_DRAW;
            }
            if ( render_element->vbo_stroke != 0 ) {
                vbo_stroke = render_element->vbo_stroke;
                vbo_pointa = render_element->vbo_pointa;
                vbo_pointb = render_element->vbo_pointb;
                indices_buffer = render_element->indices;
                #if STROKE_DEBUG_VIZ
                    vbo_debug = render_element->vbo_debug;
                #endif

                auto clear_array_buffer = [hint](GLint vbo, size_t size) {
                    glBindBuffer(GL_ARRAY_BUFFER, vbo);
                    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(size), NULL, hint);
                };
                clear_array_buffer(vbo_stroke, bounds_i*sizeof(decltype(*bounds)));
                clear_array_buffer(vbo_pointa, bounds_i*sizeof(decltype(*apoints)));
                clear_array_buffer(vbo_pointb, bounds_i*sizeof(decltype(*bpoints)));
                clear_array_buffer(indices_buffer, indices_i*sizeof(decltype(*indices)));
                #if STROKE_DEBUG_VIZ
                    clear_array_buffer(vbo_debug, debug_i*sizeof(decltype(*debug)));
                #endif
            }
            else {
                glGenBuffers(1, &vbo_stroke);
                glGenBuffers(1, &vbo_pointa);
                glGenBuffers(1, &vbo_pointb);
                glGenBuffers(1, &indices_buffer);
                #if STROKE_DEBUG_VIZ
                    glGenBuffers(1, &vbo_debug);
                #endif

                DEBUG_gl_mark_buffer(vbo_stroke);
                DEBUG_gl_mark_buffer(vbo_pointa);
                DEBUG_gl_mark_buffer(vbo_pointb);
                DEBUG_gl_mark_buffer(indices_buffer);
            }

            /*Send data to GPU*/ {
                auto send_buffer_data = [hint](GLint vbo, size_t size, void* data) {
                    glBindBuffer(GL_ARRAY_BUFFER, vbo);
                    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(size), data, hint);
                };

                send_buffer_data(vbo_stroke, bounds_i*sizeof(decltype(*bounds)), bounds);
                send_buffer_data(vbo_pointa, bounds_i*sizeof(decltype(*apoints)), apoints);
                send_buffer_data(vbo_pointb, bounds_i*sizeof(decltype(*bpoints)), bpoints);
                send_buffer_data(indices_buffer, indices_i*sizeof(decltype(*indices)), indices);
                #if STROKE_DEBUG_VIZ
                    send_buffer_data(vbo_debug, debug_i*sizeof(decltype(*debug)), debug);
                #endif
            }

            RenderElement* re = get_render_element(stroke->render_handle);
            re->vbo_stroke = vbo_stroke;
            re->vbo_pointa = vbo_pointa;
            re->vbo_pointb = vbo_pointb;
            re->indices = indices_buffer;
            #if STROKE_DEBUG_VIZ
                re->vbo_debug = vbo_debug;
            #endif
            re->count = (i64)(indices_i);
            gpu_cook_stroke_mask(r, stroke, re, hint);
            re->padding_scale = padding_scale;
            re->precision_clip_extent = precision_clip_extent;
            re->precision_tested_extent = r->precision_view_extent;
            re->precision_tested_scale = r->scale;
            re->precision_uncut_max_distance = precision_uncut_max_distance;
            re->color = { stroke->brush.color.r, stroke->brush.color.g, stroke->brush.color.b, stroke->brush.color.a };
            re->radius = stroke->brush.radius;
            re->min_opacity = stroke->brush.pressure_opacity_min;
            re->hardness = stroke->brush.hardness;
            re->shape = stroke->brush.shape;
            re->dynamic_angle = stroke->angles != NULL;
            re->pressure_size = stroke->brush.pressure_size;
            re->pressure_size_min = clamp(stroke->brush.pressure_size_min, 0.0f, 1.0f);
            re->shape_aspect = stroke->brush.shape_aspect;
            re->shape_axis_x = stroke->brush.shape_axis_x;
            re->shape_axis_y = stroke->brush.shape_axis_y;
            re->master_alpha = clamp(stroke->brush.alpha, 0.0f, 1.0f);
            re->revision = ++r->stroke_revision;
            if ( !re->content_revision ) { re->content_revision = 1; }

            re->flags = 0;
            if (stroke->flags & StrokeFlag_ERASER) {
                re->flags |= RenderElementFlags_ERASER;
            }
            if (stroke->flags & StrokeFlag_PRESSURE_TO_OPACITY) {
                re->flags |= RenderElementFlags_PRESSURE_TO_OPACITY;
            }
            if (stroke->flags & StrokeFlag_DISTANCE_TO_OPACITY) {
                re->flags |= RenderElementFlags_DISTANCE_TO_OPACITY;
            }
            if (stroke->flags & StrokeFlag_BLUR) {
                re->flags |= RenderElementFlags_BLUR;
            }
            if (stroke->flags & StrokeFlag_OPACITY_SMOOTH) {
                re->flags |= RenderElementFlags_OPACITY_SMOOTH;
            }
            if ( (stroke->flags & StrokeFlag_PRESERVE_OPACITY)
                 && !(stroke->flags & (StrokeFlag_ERASER | StrokeFlag_BLUR
                                       | StrokeFlag_OPACITY_SMOOTH)) ) {
                re->flags |= RenderElementFlags_PRESERVE_OPACITY;
            }

            mlt_assert(re->count > 1);

            arena_pop(&scratch_arena);
        }
    }
}

void
gpu_free_strokes(Stroke* strokes, i64 count, RenderBackend* r, bool content_changed)
{
    for ( i64 i = 0; i < count; ++i ) {
        Stroke* s = &strokes[i];
        if ( content_changed ) { ++s->content_revision; }
        RenderElement* re = get_render_element(s->render_handle);
        u64 content_revision = re ? re->content_revision + (content_changed ? 1 : 0) : 0;
        if ( re && re->vbo_stroke != 0 ) {
            mlt_assert(re->vbo_pointa != 0);
            mlt_assert(re->vbo_pointb != 0);
            mlt_assert(re->indices != 0);

            DEBUG_gl_validate_buffer(re->vbo_stroke);
            DEBUG_gl_validate_buffer(re->vbo_pointa);
            DEBUG_gl_validate_buffer(re->vbo_pointb);
            DEBUG_gl_validate_buffer(re->indices);

            DEBUG_gl_unmark_buffer(re->vbo_stroke);
            DEBUG_gl_unmark_buffer(re->vbo_pointa);
            DEBUG_gl_unmark_buffer(re->vbo_pointb);
            DEBUG_gl_unmark_buffer(re->indices);

            glDeleteBuffers(1, &re->vbo_stroke);
            glDeleteBuffers(1, &re->vbo_pointa);
            glDeleteBuffers(1, &re->vbo_pointb);
            glDeleteBuffers(1, &re->indices);
            if ( re->vbo_mask ) { glDeleteBuffers(1, &re->vbo_mask); }

            *re = {};
        }
        if ( re ) { re->content_revision = content_revision; }
    }
}

void
gpu_free_strokes(RenderBackend* r, CanvasState* canvas, bool content_changed)
{
    if ( content_changed ) {
        free(r->sampling_pixels);
        r->sampling_pixels = NULL;
        gpu_clear_tile_cache(r);
    }
    if ( canvas->root_layer != NULL ) {
        for ( Layer* l = canvas->root_layer;
              l != NULL;
              l = l->next ) {
            StrokeList* sl = &l->strokes;
            StrokeBucket* bucket = &sl->root;
            i64 count = sl->count;
            while ( bucket ) {
                if ( count >= STROKELIST_BUCKET_COUNT ) {
                    count -= STROKELIST_BUCKET_COUNT;
                    gpu_free_strokes(bucket->data, STROKELIST_BUCKET_COUNT, r, content_changed);
                } else {
                    gpu_free_strokes(bucket->data, count, r, content_changed);
                }
                bucket = bucket->next;
            }
        }
    }
}

void
gpu_set_cook_budget(RenderBackend* r, float seconds)
{
    r->cook_deadline = seconds > 0 ? perf_counter() + (u64)(seconds / perf_count_to_sec(1000000) * 1000000.0f) : 0;
}

void
gpu_get_cook_progress(RenderBackend* r, i64* pending, i64* done)
{
    *pending = r->cook_pending;
    *done = r->cook_burst_done;
}

bool
gpu_needs_navigation_preview(RenderBackend* r)
{
    for ( const RenderElement& element : r->clip_array ) {
        if ( element.flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH) ) {
            return true;
        }
        if ( element.flags & RenderElementFlags_LAYER ) {
            for ( LayerEffect* effect = element.effects; effect; effect = effect->next ) {
                if ( effect->enabled && effect->type == LayerEffectType_BLUR ) { return true; }
            }
        }
    }
    return false;
}

static bool
gpu_stroke_far_from_view(Rect bounds, Rect screen_bounds)
{
    double width = canvas_coordinate_difference(screen_bounds.right, screen_bounds.left);
    double height = canvas_coordinate_difference(screen_bounds.bottom, screen_bounds.top);
    return canvas_coordinate_difference(screen_bounds.left, bounds.right) > 4.0 * width
           || canvas_coordinate_difference(bounds.left, screen_bounds.right) > 4.0 * width
           || canvas_coordinate_difference(screen_bounds.top, bounds.bottom) > 4.0 * height
           || canvas_coordinate_difference(bounds.top, screen_bounds.bottom) > 4.0 * height;
}

void
gpu_clip_strokes_and_update(Arena* arena,
                            RenderBackend* r,
                            CanvasView* view,
                            i64 scale,
                            Layer* root_layer, Stroke* working_stroke,
                            i32 x, i32 y, i32 w, i32 h, ClipFlags flags)
{
    r->tile_arena = arena;
    r->tile_root = root_layer;
    r->tile_working = working_stroke;
    r->tile_view = *view;
    r->tile_view.scale = scale;
    if ( r->preview_background && (flags & ClipFlags_TILE_SCENE) ) { return; }
    DArray<RenderElement>* clip_array = &r->clip_array;

    RenderElement layer_element = {};
    layer_element.flags |= RenderElementFlags_LAYER;

    Rect screen_bounds = raster_to_canvas_bounding_rect(view, x, y, w, h, scale);
    CanvasView render_view = *view;
    render_view.scale = scale;

    reset(clip_array);
    r->cook_pending = 0;
    if ( r->canvas_worker && (flags & ClipFlags_TILE_SCENE) ) {
        // The worker owns scene traversal; presentation only needs the references above.
        r->cook_burst_done = 0;
        return;
    }
    i64 cooked_this_pass = 0;

    if (screen_bounds.left != screen_bounds.right &&
        screen_bounds.top != screen_bounds.bottom) {
        #if MILTON_ENABLE_PROFILING
        {
            r->clipped_count = 0;
        }
        #endif
        for ( Layer* l = root_layer;
              l != NULL;
              l = l->next ) {
            if ( !(l->flags & LayerFlags_VISIBLE) ) {
                // Skip invisible layers.
                continue;
            }
            i64 layer_start = clip_array->count;

            StrokeBucket* bucket = &l->strokes.root;
            i64 bucket_i = 0;

            while ( bucket ) {
                i64 count = 0;
                if ( l->strokes.count < bucket_i * STROKELIST_BUCKET_COUNT ) {
                    // There is an allocated bucket but we have already iterated
                    // through all the actual strokes.
                    break;
                }
                if ( l->strokes.count - bucket_i*STROKELIST_BUCKET_COUNT >= STROKELIST_BUCKET_COUNT ) {
                    count = STROKELIST_BUCKET_COUNT;
                } else {
                    count = l->strokes.count % STROKELIST_BUCKET_COUNT;
                }

                Rect bbox = bucket->bounding_rect;

                b32 bucket_outside =   screen_bounds.left   > bbox.right
                                    || screen_bounds.top    > bbox.bottom
                                    || screen_bounds.right  < bbox.left
                                    || screen_bounds.bottom < bbox.top;

                if ( !bucket_outside ) {
                    for ( i64 i = 0; i < count; ++i ) {
                        Stroke* s = &bucket->data[i];

                        if ( s != NULL ) {
                            Rect bounds = s->bounding_rect;

                            b32 stroke_outside =   screen_bounds.left   > bounds.right
                                                || screen_bounds.top    > bounds.bottom
                                                || screen_bounds.right  < bounds.left
                                                || screen_bounds.bottom < bounds.top;

                            if ( !stroke_outside && bounds.left != bounds.right && bounds.top != bounds.bottom ) {
                                if ( flags & ClipFlags_TILE_SCENE ) {
                                    RenderElement element = {};
                                    if ( s->flags & StrokeFlag_BLUR ) { element.flags |= RenderElementFlags_BLUR; }
                                    if ( s->flags & StrokeFlag_OPACITY_SMOOTH ) {
                                        element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                                    }
                                    element.group_id = s->group_id;
                                    push(clip_array, element);
                                    continue;
                                }
                                if ( (flags & ClipFlags_NAVIGATION_PREVIEW)
                                     && (s->flags & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) ) {
                                    // Retain visibility metadata without preparing invisible blur geometry.
                                    RenderElement element = {};
                                    element.flags = RenderElementFlags_BLUR;
                                    if ( s->flags & StrokeFlag_OPACITY_SMOOTH ) {
                                        element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                                    }
                                    element.group_id = s->group_id;
                                    push(clip_array, element);
                                    continue;
                                }
                                RenderElement* existing = (RenderElement*)s->render_handle;
                                b32 needs_cook = gpu_stroke_needs_cook(existing, r, s);
                                if ( needs_cook && r->cook_deadline != 0 && cooked_this_pass > 0 && perf_counter() > r->cook_deadline ) {
                                    r->cook_pending++;
                                    continue;
                                }
                                if ( needs_cook ) { cooked_this_pass++; r->cook_burst_done++; }
                                gpu_cook_stroke(arena, r, s);
                                RenderElement element = *get_render_element(s->render_handle);
                                element.group_id = s->group_id;
                                element.raster_bounds = canvas_to_raster_bounding_rect(&render_view, s->bounding_rect);
                                push(clip_array, element);
                            }
                            else if ( stroke_outside && ( flags & ClipFlags_UPDATE_GPU_DATA ) ) {
                                if ( gpu_stroke_far_from_view(bounds, screen_bounds) ) {
                                    gpu_free_strokes(s, 1, r, false);
                                }
                            }
                        }
                    }
                }
                else {
                    if ( flags & ClipFlags_UPDATE_GPU_DATA ) { gpu_free_strokes(bucket->data, count, r, false); }
                }
                #if MILTON_ENABLE_PROFILING
                {
                    for ( i64 i = 0; i < count; ++i ) {
                        Stroke* s = &bucket->data[i];
                        RenderElement* re = get_render_element(s->render_handle);
                        if ( re && re->vbo_stroke != 0 ) {
                            r->clipped_count++;
                        }
                    }
                }
                #endif
                bucket = bucket->next;
                bucket_i += 1;
            }

            // Add the working stroke on the current layer.
            if ( working_stroke->layer_id == l->id ) {
                if ( working_stroke->num_points > 0 && !(working_stroke->flags & StrokeFlag_CUT) ) {
                    RenderElement element = {};
                    if ( flags & ClipFlags_TILE_SCENE ) {
                        if ( working_stroke->flags & StrokeFlag_BLUR ) { element.flags |= RenderElementFlags_BLUR; }
                        if ( working_stroke->flags & StrokeFlag_OPACITY_SMOOTH ) {
                            element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                        }
                    } else if ( (flags & ClipFlags_NAVIGATION_PREVIEW)
                                && (working_stroke->flags
                                    & (StrokeFlag_BLUR | StrokeFlag_OPACITY_SMOOTH)) ) {
                        element.flags = RenderElementFlags_BLUR;
                        if ( working_stroke->flags & StrokeFlag_OPACITY_SMOOTH ) {
                            element.flags |= RenderElementFlags_OPACITY_SMOOTH;
                        }
                    } else {
                        gpu_cook_stroke(arena, r, working_stroke, CookStroke_UPDATE_WORKING_STROKE);
                        element = *get_render_element(working_stroke->render_handle);
                    }
                    element.flags |= RenderElementFlags_WORKING;
                    element.raster_bounds = canvas_to_raster_bounding_rect(&render_view, bounding_box_for_stroke(working_stroke));
                    push(clip_array, element);
                }
            }

            if ( l->groups ) {
                DArray<RenderElement> strokes = {};
                for ( i64 i = layer_start; i < clip_array->count; ++i ) { push(&strokes, (*clip_array)[i]); }
                clip_array->count = layer_start;
                auto emit = [&](auto&& self, LayerGroup* children, i32 group_id, float alpha, LayerEffect* effects) -> void {
                    if ( children ) {
                        RenderElement begin = {};
                        begin.flags = RenderElementFlags_GROUP_BEGIN;
                        push(clip_array, begin);
                        for ( LayerGroup* child = children; child; child = child->next ) {
                            self(self, child->children, child->id, child->alpha, child->effects);
                        }
                        RenderElement resume = {};
                        resume.flags = RenderElementFlags_GROUP_RESUME;
                        push(clip_array, resume);
                    }
                    i64 own_strokes = 0;
                    for ( const RenderElement& stroke : strokes ) {
                        if ( stroke.group_id == group_id ) { push(clip_array, stroke); ++own_strokes; }
                    }
                    RenderElement marker = layer_element;
                    marker.layer_alpha = alpha;
                    marker.effects = effects;
                    if ( children && !own_strokes && alpha == 1 && !effects ) {
                        marker.flags |= RenderElementFlags_GROUP_COMPOSITE;
                    }
                    push(clip_array, marker);
                };
                emit(emit, l->groups, 0, l->alpha, l->effects);
                release(&strokes);
            } else {
                push(clip_array, layer_element);
            }
            auto* p = &(*clip_array)[clip_array->count - 1];
            p->layer_alpha = l->alpha;
            p->effects = l->effects;
            if ( l->id == view->working_layer_id ) { p->flags |= RenderElementFlags_ACTIVE_LAYER; }
        }
    }
    if ( r->cook_pending == 0 ) { r->cook_burst_done = 0; }
}

static void
gpu_fill_with_texture(RenderBackend* r, float alpha = 1.0f)
{
    // Assumes that texture object is already bound.
    gl::use_program(r->texture_fill_program);
    gl::set_uniform_f(r->texture_fill_program, "u_alpha", alpha);
    {
        GLint t_loc = glGetAttribLocation(r->texture_fill_program, "a_position");
        if ( t_loc >= 0 ) {
            glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
            glEnableVertexAttribArray((GLuint)t_loc);
            glVertexAttribPointer(/*attrib location*/ (GLuint)t_loc,
                                  /*size*/ 2, GL_FLOAT, /*normalize*/ GL_FALSE,
                                  /*stride*/ 0, /*ptr*/ 0);
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        }
    }
}

enum BoxFilterPass
{
    BoxFilterPass_VERTICAL = 0,
    BoxFilterPass_HORIZONTAL = 1,
};

static i64
layer_blur_kernel_size(const LayerEffect* effect, i32 scale)
{
    return (i64)effect->blur.kernel_size * effect->blur.original_scale / scale;
}

static void
box_filter_pass(RenderBackend* r, i64 kernel_size, int direction, bool large_kernel)
{
    gl::use_program(r->blur_program);
    gl::set_uniform_i(r->blur_program, "u_kernel_size", large_kernel || kernel_size <= 1 ? 0 : (i32)kernel_size);
    gl::set_uniform_i(r->blur_program, "u_large_kernel", large_kernel);
    if ( large_kernel ) {
        gl::set_uniform_i(r->blur_program, "u_large_odd", (i32)(kernel_size % 2));
        gl::set_uniform_f(r->blur_program, "u_large_inverse", (f32)(1.0 / (double)kernel_size));
        gl::set_uniform_f(r->blur_program, "u_large_half_weight", (f32)((double)(kernel_size / 2) / (double)kernel_size));
    }
    GLint t_loc = glGetAttribLocation(r->blur_program, "a_position");
    if ( t_loc >= 0 ) {
        gl::set_uniform_i(r->blur_program, "u_direction", direction);
        {
            glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
            glEnableVertexAttribArray((GLuint)t_loc);
            glVertexAttribPointer(/*attrib location*/ (GLuint)t_loc,
                                  /*size*/ 2, GL_FLOAT, /*normalize*/ GL_FALSE,
                                  /*stride*/ 0, /*ptr*/ 0);
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        }
    }
}

static void
gpu_render_canvas(RenderBackend* r, i32 view_x, i32 view_y,
                  i32 view_width, i32 view_height, float background_alpha=1.0f,
                  bool navigation_preview = false)
{
    PUSH_GRAPHICS_GROUP("render_canvas");
#if defined(TESTING)
    r->replay_cache_hit = false;
    r->blur_filter_runs = 0;
    r->opacity_stroke_runs = 0;
#endif

    // FLip it. GL is bottom-left.
    i32 x = view_x;
    i32 y = r->height - (view_y+view_height);
    i32 w = view_width;
    i32 h = view_height;
    glScissor(x, y, w, h);

    glClearDepth(0.0f);

    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);

    GLenum texture_target;
    texture_target = GL_TEXTURE_2D;

    GLuint layer_texture = r->helper_texture;

    if ( background_alpha != 0.0f ) {
        // Not sure if this works OK with background_alpha != 1.0f
        glClearColor(r->background_color.r, r->background_color.g,
                     r->background_color.b, background_alpha);
    } else {
        glClearColor(0,0,0,0);
    }

    glBindTexture(texture_target, r->eraser_texture);

    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              r->eraser_texture, 0);

    glClear(GL_COLOR_BUFFER_BIT);

    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              r->canvas_texture, 0);

    glClear(GL_COLOR_BUFFER_BIT);

    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              layer_texture, 0);
    glClearColor(0,0,0,0);

    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthFunc(GL_NOTEQUAL);

    if ( r->tile_underlay_texture ) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, r->tile_underlay_texture);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
        gpu_fill_with_texture(r);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->eraser_texture, 0);
        gpu_fill_with_texture(r);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, layer_texture, 0);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
    }

    DArray<RenderElement>* clip_array = &r->clip_array;

    auto stroke_pass = [r](RenderElement* re, GLuint program, const StrokeShaderLocations* loc) {
        if ( re->masked ) {
            if ( re->mask_hidden ) { return; }
            // Even-odd fill of each clip level into its own stencil bit, then draw only where all levels pass.
            GLuint bits = (1u << re->mask_levels) - 1u;
            GLboolean depth_test = glIsEnabled(GL_DEPTH_TEST);
            glEnable(GL_STENCIL_TEST);
            glStencilMask(0xFF);
            glClearStencil(0);
            glClear(GL_STENCIL_BUFFER_BIT);
            if ( re->mask_levels ) {
                glDisable(GL_DEPTH_TEST);
                glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                glStencilFunc(GL_ALWAYS, 0, 0xFF);
                glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
                GLuint mask_program = r->stroke_clear_program;
                gl::use_program(mask_program);
                // Arrays left enabled by stroke programs are shorter than the fans; disable them all.
                for ( GLuint loc = 0; loc < 8; ++loc ) { glDisableVertexAttribArray(loc); }
                if ( r->stroke_clear_locations.a_position >= 0 ) {
                    GLuint attr = (GLuint)r->stroke_clear_locations.a_position;
                    glBindBuffer(GL_ARRAY_BUFFER, re->vbo_mask);
                    glEnableVertexAttribArray(attr);
                    glVertexAttribPointer(attr, 3, GL_FLOAT, GL_FALSE, 0, 0);
                }
                for ( i32 k = 0; k < re->mask_levels; ++k ) {
                    glStencilMask(1u << k);
                    glDrawArrays(GL_TRIANGLE_FAN, re->mask_first[k], re->mask_count[k]);
                }
                glStencilMask(0xFF);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                if ( depth_test ) { glEnable(GL_DEPTH_TEST); }
            }
            glStencilFunc(GL_EQUAL, re->mask_ref, bits);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        }
        gl::use_program(program);
        if ( loc->u_brush_color >= 0 ) { glUniform4fv(loc->u_brush_color, 1, re->color.d); }
        if ( loc->u_radius >= 0 ) { glUniform1f(loc->u_radius, (f32)re->radius); }
        if ( loc->u_shape >= 0 ) { glUniform1i(loc->u_shape, re->shape); }
        if ( loc->u_dynamic_angle >= 0 ) { glUniform1i(loc->u_dynamic_angle, re->dynamic_angle); }
        if ( loc->u_size_pressure >= 0 ) { glUniform1i(loc->u_size_pressure, re->pressure_size); }
        if ( loc->u_size_min >= 0 ) { glUniform1f(loc->u_size_min, re->pressure_size_min); }
        if ( loc->u_shape_axis >= 0 ) { glUniform2f(loc->u_shape_axis, re->shape_axis_x, re->shape_axis_y); }
        if ( loc->u_shape_aspect >= 0 ) { glUniform1f(loc->u_shape_aspect, re->shape_aspect); }

        DEBUG_gl_validate_buffer(re->vbo_stroke);
        DEBUG_gl_validate_buffer(re->vbo_pointa);
        DEBUG_gl_validate_buffer(re->vbo_pointb);
        DEBUG_gl_validate_buffer(re->indices);
        if ( loc->a_pointa >= 0 ) {
            GLuint attr = (GLuint)loc->a_pointa;
            glBindBuffer(GL_ARRAY_BUFFER, re->vbo_pointa);
            glEnableVertexAttribArray(attr);
            glVertexAttribPointer(attr, 4, GL_FLOAT, GL_FALSE, 0, 0);
        }
        if ( loc->a_pointb >= 0 ) {
            GLuint attr = (GLuint)loc->a_pointb;
            glBindBuffer(GL_ARRAY_BUFFER, re->vbo_pointb);
            glEnableVertexAttribArray(attr);
            glVertexAttribPointer(attr, 4, GL_FLOAT, GL_FALSE, 0, 0);
        }
        if ( loc->a_position >= 0 ) {
            GLuint attr = (GLuint)loc->a_position;
            glBindBuffer(GL_ARRAY_BUFFER, re->vbo_stroke);
            glEnableVertexAttribArray(attr);
            glVertexAttribPointer(attr, 3, GL_FLOAT, GL_FALSE, 0, 0);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, re->indices);
        glDrawElements(GL_TRIANGLES, re->count, GL_UNSIGNED_SHORT, 0);
        if ( re->masked ) { glDisable(GL_STENCIL_TEST); }
    };

    auto set_stroke_info = [r](RenderElement* re, f32 master_alpha) {
        const StrokeShaderLocations* loc = &r->stroke_info_locations;
        gl::use_program(r->stroke_info_program);
        if ( loc->u_use_pressure >= 0 ) {
            glUniform1i(loc->u_use_pressure, (re->flags & RenderElementFlags_PRESSURE_TO_OPACITY) != 0);
        }
        if ( loc->u_use_distance >= 0 ) {
            glUniform1i(loc->u_use_distance, (re->flags & RenderElementFlags_DISTANCE_TO_OPACITY) != 0);
        }
        if ( loc->u_master_alpha >= 0 ) { glUniform1f(loc->u_master_alpha, master_alpha); }
        if ( loc->u_opacity_min >= 0 ) { glUniform1f(loc->u_opacity_min, re->min_opacity); }
        if ( loc->u_hardness >= 0 ) { glUniform1f(loc->u_hardness, re->hardness); }
    };
    auto set_eraser_from_info = [r](i32 value) {
        gl::use_program(r->stroke_eraser_program);
        if ( r->stroke_eraser_locations.u_from_info >= 0 ) {
            glUniform1i(r->stroke_eraser_locations.u_from_info, value);
        }
    };
    auto set_stroke_aa_rim = [r](i32 value) {
        gl::use_program(r->stroke_program);
        if ( r->stroke_locations.u_aa_rim >= 0 ) {
            glUniform1i(r->stroke_locations.u_aa_rim, value);
        }
    };

    auto scissor_stroke = [&](RenderElement* re, int padding) {
        int left = max(x, re->raster_bounds.left - padding);
        int right = min(x + w, re->raster_bounds.right + padding);
        int top = max(r->height - y - h, re->raster_bounds.top - padding);
        int bottom = min(r->height - y, re->raster_bounds.bottom + padding);
        glScissor(left, r->height - bottom, max(0, right - left), max(0, bottom - top));
    };
    // Renders one stroke's premultiplied alpha (times color) into opacity_stroke_texture, without self-overlap.
    auto render_opacity_stroke = [&](RenderElement* re, f32 master_alpha, v4f color) {
#if defined(TESTING)
        ++r->opacity_stroke_runs;
#endif
        scissor_stroke(re, 2);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->opacity_stroke_texture, 0);
        glClearColor(0,0,0,0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->stroke_info_texture, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE);
        set_stroke_info(re, master_alpha);
        stroke_pass(re, r->stroke_info_program, &r->stroke_info_locations);

        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->opacity_stroke_texture, 0);
        glBindTexture(texture_target, r->stroke_info_texture);
        glEnable(GL_DEPTH_TEST);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        RenderElement fill = *re;
        fill.color = color;
        stroke_pass(&fill, r->stroke_fill_program_pressure, &r->stroke_fill_pressure_locations);
    };
    auto apply_preserve_opacity = [&](RenderElement* re, GLuint target) {
        if ( !r->blur_brush_textures[0] ) {
            for ( GLuint& texture : r->blur_brush_textures ) {
                texture = gl::new_color_texture(r->width, r->height);
            }
        }
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        GLuint program = r->blur_brush_program;
        gl::use_program(program);
        gl::vertex_attrib_v2f(program, "a_position", r->vbo_screen_quad);
        scissor_stroke(re, 2);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, r->opacity_stroke_texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, target);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->blur_brush_textures[0], 0);
        gl::set_uniform_i(program, "u_pass", 3);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        // The shader can't read the layer it writes, so the result is copied back over the stroke's bounds.
        glBindTexture(texture_target, r->blur_brush_textures[0]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, target, 0);
        gpu_fill_with_texture(r);
        glScissor(x, y, w, h);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    };
    auto apply_blur = [&](RenderElement* re, GLuint target, b32 opacity_smoothing) {
#if defined(TESTING)
        ++r->blur_filter_runs;
#endif
        if ( !r->blur_brush_textures[0] ) {
            for ( GLuint& texture : r->blur_brush_textures ) {
                texture = gl::new_color_texture(r->width, r->height);
            }
        }
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        GLuint program = r->blur_brush_program;
        gl::use_program(program);
        float sigma = (float)re->radius / (6.0f * r->scale);
        int stages = 1;
        float variance = 1.0f;
        while ( variance < sigma * sigma ) {
            variance = 4.0f * variance + 1.0f;
            ++stages;
        }
        float first_step = sigma / sqrtf(variance);
        gl::vertex_attrib_v2f(program, "a_position", r->vbo_screen_quad);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        // The cascaded filter's support is less than 0.6 brush radii on each axis.
        scissor_stroke(re, (int)ceilf(0.6f * re->radius / r->scale) + 2);
        for ( int pass = 0; pass < 2 * stages; ++pass ) {
            glBindTexture(texture_target, pass == 0 ? target : r->blur_brush_textures[(pass - 1) % 2]);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                                      r->blur_brush_textures[pass % 2], 0);
            gl::set_uniform_i(program, "u_pass", pass / stages);
            gl::set_uniform_f(program, "u_step", ldexpf(first_step, pass % stages));
            glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        }
        scissor_stroke(re, 1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, r->blur_brush_textures[1]);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, r->opacity_stroke_texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, target);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->blur_brush_textures[0], 0);
        gl::set_uniform_i(program, "u_pass", opacity_smoothing ? 4 : 2);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, r->blur_brush_textures[0]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, target, 0);
        gpu_fill_with_texture(r);
        glScissor(x, y, w, h);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    };
    // Keep the checkpoint before the active layer's marker, even between strokes,
    // so pen-down and pen-up can reuse and extend the same completed prefix.
    i64 cache_end = clip_array->count;
    bool cache_has_blur = false;
    for ( i64 i = 0; i < clip_array->count; ++i ) {
        const RenderElement& element = clip_array->data[i];
        if ( element.flags & (RenderElementFlags_WORKING | RenderElementFlags_ACTIVE_LAYER) ) {
            cache_end = i;
            break;
        }
        cache_has_blur |= (element.flags & (RenderElementFlags_BLUR
                                           | RenderElementFlags_OPACITY_SMOOTH)) != 0;
    }
    // The prefix cache stores paint and backdrop, not the exact child composite.
    bool exact_group_end = cache_end < clip_array->count
                           && (clip_array->data[cache_end].flags & RenderElementFlags_GROUP_COMPOSITE);
    bool cacheable = !exact_group_end && !r->tile_internal && cache_has_blur && !navigation_preview && !r->cook_pending && view_x == 0 && view_y == 0
                     && view_width == r->width && view_height == r->height;
    auto cache_element = [](const RenderElement& element) {
        u64 effects = 0;
        if ( element.flags & RenderElementFlags_LAYER ) {
            for ( LayerEffect* effect = element.effects; effect; effect = effect->next ) { ++effects; }
        }
        return ReplayCacheElement{element.revision, effects, element.flags,
                                  (element.flags & RenderElementFlags_LAYER) ? element.layer_alpha : 0.0f};
    };
    auto cache_effect = [](const LayerEffect& effect) {
        return ReplayCacheEffect{effect.type, effect.enabled, effect.blur.original_scale, effect.blur.kernel_size};
    };
    bool cache_matches = cacheable && r->replay_valid && r->replay_elements.count <= cache_end
                         && r->replay_background_alpha == background_alpha;
    i64 effect_index = 0;
    for ( i64 i = 0; cache_matches && i < r->replay_elements.count; ++i ) {
        const RenderElement& element = clip_array->data[i];
        ReplayCacheElement key = cache_element(element);
        cache_matches = memcmp(&key, &r->replay_elements.data[i], sizeof(key)) == 0;
        if ( element.flags & RenderElementFlags_LAYER ) {
            for ( LayerEffect* effect = element.effects; cache_matches && effect; effect = effect->next ) {
                ReplayCacheEffect key = cache_effect(*effect);
                cache_matches = effect_index < r->replay_effects.count
                                && memcmp(&key, &r->replay_effects.data[effect_index], sizeof(key)) == 0;
                ++effect_index;
            }
        }
    }
    cache_matches = cache_matches && effect_index == r->replay_effects.count;
    bool cache_complete = cache_matches && r->replay_elements.count == cache_end;
    auto copy_texture = [&](GLuint source, GLuint target) {
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(texture_target, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(texture_target, source);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, target, 0);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        gpu_fill_with_texture(r);
    };
    auto resume_layer = [&]() {
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, layer_texture, 0);
        glBindTexture(texture_target, r->eraser_texture);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    };
    auto save_cache = [&]() {
        if ( !r->replay_layer_texture ) {
            r->replay_layer_texture = gl::new_color_texture(r->width, r->height);
            r->replay_canvas_texture = gl::new_color_texture(r->width, r->height);
        }
        copy_texture(layer_texture, r->replay_layer_texture);
        copy_texture(r->canvas_texture, r->replay_canvas_texture);
        resume_layer();
        reset(&r->replay_elements);
        reset(&r->replay_effects);
        for ( i64 i = 0; i < cache_end; ++i ) {
            const RenderElement& element = clip_array->data[i];
            push(&r->replay_elements, cache_element(element));
            if ( element.flags & RenderElementFlags_LAYER ) {
                for ( LayerEffect* effect = element.effects; effect; effect = effect->next ) {
                    push(&r->replay_effects, cache_effect(*effect));
                }
            }
        }
        r->replay_background_alpha = background_alpha;
        r->replay_valid = true;
    };
    i64 render_start = 0;
    if ( cache_matches ) {
        copy_texture(r->replay_layer_texture, layer_texture);
        copy_texture(r->replay_canvas_texture, r->canvas_texture);
        copy_texture(r->replay_canvas_texture, r->eraser_texture);
        resume_layer();
        render_start = r->replay_elements.count;
#if defined(TESTING)
        r->replay_cache_hit = true;
#endif
    }

    PUSH_GRAPHICS_GROUP("render elements");
    i64 group_depth = 0;
    GLuint completed_group_canvas = 0;
    for ( i64 i = render_start; i < (i64)clip_array->count; i++ ) {
        if ( cacheable && !cache_complete && i == cache_end ) { save_cache(); }
        RenderElement* re = &clip_array->data[i];

        if ( re->flags & RenderElementFlags_GROUP_BEGIN ) {
            if ( group_depth == r->group_textures.count ) { push(&r->group_textures, GroupRenderTextures{}); }
            GroupRenderTextures& group = r->group_textures[group_depth++];
            if ( !group.canvas ) {
                group.canvas = gl::new_color_texture(r->width, r->height);
                group.paint = gl::new_color_texture(r->width, r->height);
                group.eraser = gl::new_color_texture(r->width, r->height);
            } else if ( group.width != r->width || group.height != r->height ) {
                gl::resize_color_texture(group.canvas, r->width, r->height);
                gl::resize_color_texture(group.paint, r->width, r->height);
                gl::resize_color_texture(group.eraser, r->width, r->height);
            }
            group.width = r->width; group.height = r->height;
            group.saved_canvas = r->canvas_texture;
            group.saved_eraser = r->eraser_texture;
            copy_texture(r->canvas_texture, group.canvas);
            copy_texture(r->canvas_texture, group.eraser);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, group.paint, 0);
            glClearColor(0,0,0,0);
            glClear(GL_COLOR_BUFFER_BIT);
            r->canvas_texture = group.canvas;
            r->eraser_texture = group.eraser;
            resume_layer();
            continue;
        }
        if ( re->flags & RenderElementFlags_GROUP_RESUME ) {
            mlt_assert(group_depth > 0);
            GroupRenderTextures& group = r->group_textures[--group_depth];
            completed_group_canvas = group.canvas;
            copy_texture(group.paint, layer_texture);
            r->canvas_texture = group.saved_canvas;
            r->eraser_texture = group.saved_eraser;
            resume_layer();
            continue;
        }
        if ( re->flags & RenderElementFlags_LAYER ) {
            // Layer render element.
            // The current framebuffer's color attachment is layer_texture.

            // Before we fill canvas_texture with the contents of
            // layer_texture, we apply all layer effects.

            GLuint layer_post_effects = layer_texture;
            {
                // eraser_texture will be rewritten below with the
                // contents of canvas_texture. We use it here for
                // the layer effects.
                GLuint out_texture = r->eraser_texture;
                GLuint in_texture  = layer_texture;
                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);
                for ( LayerEffect* e = re->effects; e != NULL; e = e->next ) {
                    if ( e->enabled == false ) { continue; }
                    if ( navigation_preview ) { continue; }

                    if ( e->type == LayerEffectType_BLUR ) {
                        glBindTexture(texture_target, in_texture);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, out_texture, 0);

                        i64 kernel_size = layer_blur_kernel_size(e, r->scale);
                        bool large_vertical = kernel_size > 2 * (i64)r->height + 2;
                        bool large_horizontal = kernel_size > 2 * (i64)r->width + 2;
                        // Three box filter iterations approximate a Gaussian blur
                        for (int blur_iter = 0; blur_iter < 3; ++blur_iter) {
                            // Box filter implementation uses the separable property.
                            // Apply horizontal pass and then vertical pass.
                            box_filter_pass(r, kernel_size, BoxFilterPass_VERTICAL, large_vertical);
                            swap(out_texture, in_texture);
                            glBindTexture(texture_target, in_texture);
                            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                      texture_target, out_texture, 0);


                            box_filter_pass(r, kernel_size, BoxFilterPass_HORIZONTAL, large_horizontal);
                            swap(out_texture, in_texture);
                            glBindTexture(texture_target, in_texture);
                            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                      texture_target, out_texture, 0);

                        }
                        swap(out_texture, in_texture);
                        glBindTexture(texture_target, in_texture);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, out_texture, 0);
                        layer_post_effects = out_texture;
                    }
                }
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glEnable(GL_DEPTH_TEST);
            }

            if ( r->tile_paint_texture ) {
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_BLEND);
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, r->tile_paint_texture, 0);
                glBindTexture(texture_target, layer_post_effects);
                gpu_fill_with_texture(r);
                glEnable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
            }
            // Blit layer contents to canvas_texture
            {
                if ( group_depth ) {
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              texture_target, r->group_textures[group_depth - 1].paint, 0);
                    glBindTexture(texture_target, layer_post_effects);
                    glDisable(GL_DEPTH_TEST);
                    gpu_fill_with_texture(r, re->layer_alpha);
                }
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          texture_target, r->canvas_texture, 0);
                glBindTexture(texture_target, layer_post_effects);

                glDisable(GL_DEPTH_TEST);

                if ( re->flags & RenderElementFlags_GROUP_COMPOSITE ) {
                    // Preserve low-alpha texels exactly; regrouping their rounding can alter FXAA.
                    glDisable(GL_BLEND);
                    glBindTexture(texture_target, completed_group_canvas);
                    gpu_fill_with_texture(r);
                    glEnable(GL_BLEND);
                } else {
                    gpu_fill_with_texture(r, re->layer_alpha);
                }

                glEnable(GL_DEPTH_TEST);
            }

            // Copy canvas_texture's contents to the eraser_texture.
            {
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          texture_target, r->eraser_texture, 0);
                glBindTexture(texture_target, r->canvas_texture);

                glDisable(GL_BLEND);
                glDisable(GL_DEPTH_TEST);

                gpu_fill_with_texture(r);

                // Clear the layer texture.
                glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                          texture_target, layer_texture, 0);
                glClearColor(0,0,0,0);
                glClear(GL_COLOR_BUFFER_BIT);

                glBindTexture(texture_target, r->eraser_texture);

                glEnable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
            }
        }
        // If this render element is not a layer, then it is a stroke.
        else {
            if ( navigation_preview
                 && (re->flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH)) ) {
                continue;
            }
            if ( re->count > 0 ) {
                if ( re->flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH
                                  | RenderElementFlags_PRESERVE_OPACITY) ) {
                    if ( !r->opacity_stroke_texture ) {
                        r->opacity_stroke_texture = gl::new_color_texture(r->width, r->height);
                    }
                    if ( re->flags & (RenderElementFlags_BLUR | RenderElementFlags_OPACITY_SMOOTH) ) {
                        render_opacity_stroke(re, re->master_alpha, {1,1,1,1});
                        apply_blur(re, layer_texture,
                                   (re->flags & RenderElementFlags_OPACITY_SMOOTH) != 0);
                    } else {
                        render_opacity_stroke(re, 1.0f, re->color);
                        apply_preserve_opacity(re, layer_texture);
                    }
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target, layer_texture, 0);
                    continue;
                }
                if (re->flags & RenderElementFlags_ERASER) {
                    if ( (re->flags & (RenderElementFlags_PRESSURE_TO_OPACITY | RenderElementFlags_DISTANCE_TO_OPACITY))
                         || re->master_alpha < 0.999f ) {
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, r->stroke_info_texture, 0);
                        glDisable(GL_DEPTH_TEST);
                        glDisable(GL_BLEND);
                        stroke_pass(re, r->stroke_clear_program, &r->stroke_clear_locations);

                        glEnable(GL_BLEND);
                        glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
                        glBlendFunc(GL_ONE, GL_ONE);
                        set_stroke_info(re, re->master_alpha);
                        stroke_pass(re, r->stroke_info_program, &r->stroke_info_locations);

                        glBlendEquation(GL_FUNC_ADD);
                        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
                        glEnable(GL_DEPTH_TEST);
                        glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                  texture_target, layer_texture, 0);
                        glActiveTexture(GL_TEXTURE1);
                        glBindTexture(texture_target, r->stroke_info_texture);
                        glActiveTexture(GL_TEXTURE0);
                        glBindTexture(texture_target, r->eraser_texture);
                        set_eraser_from_info(1);
                        stroke_pass(re, r->stroke_eraser_program, &r->stroke_eraser_locations);
                        set_eraser_from_info(0);
                    } else {
                        glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
                        stroke_pass(re, r->stroke_eraser_program, &r->stroke_eraser_locations);
                    }
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                }
                else if ( (re->flags & (RenderElementFlags_PRESSURE_TO_OPACITY | RenderElementFlags_DISTANCE_TO_OPACITY)) ) {
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              texture_target, r->stroke_info_texture, 0);


                    glDisable(GL_DEPTH_TEST);
                    glDisable(GL_BLEND);
                    stroke_pass(re, r->stroke_clear_program, &r->stroke_clear_locations);

                    glEnable(GL_BLEND);
                    // RGB: min normalized distance. A: max pressure. The shader extrapolates
                    // pressure into the round caps so they don't stamp flat discs (banding).
                    glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
                    glBlendFunc(GL_ONE, GL_ONE);
                    set_stroke_info(re, 1.0f);
                    stroke_pass(re, r->stroke_info_program, &r->stroke_info_locations);

                    glBlendEquation(GL_FUNC_ADD);
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

                    glEnable(GL_DEPTH_TEST);
                    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              texture_target, layer_texture, 0);
                    glBindTexture(texture_target, r->stroke_info_texture);

                    stroke_pass(re, r->stroke_fill_program_pressure, &r->stroke_fill_pressure_locations);
                }
                else {
                    // Fast path. Two passes sharing one depth value per stroke: opaque core first,
                    // then the anti-aliased rim (a pixel already drawn by the core is skipped).
                    set_stroke_aa_rim(0);
                    stroke_pass(re, r->stroke_program, &r->stroke_locations);
                    set_stroke_aa_rim(1);
                    stroke_pass(re, r->stroke_program, &r->stroke_locations);
                }
            } else {
                static SDL_atomic_t n = {};
                milton_log("Warning: Render element with count 0 [%d times]\n", SDL_AtomicAdd(&n, 1) + 1);
            }
        }
    }
    mlt_assert(group_depth == 0);
    if ( cacheable && !cache_complete && cache_end == clip_array->count ) { save_cache(); }
    POP_GRAPHICS_GROUP();  // render elements
    glViewport(0, 0, r->width, r->height);
    glScissor(0, 0, r->width, r->height);

    POP_GRAPHICS_GROUP();  // render_canvas
}

static u8*
gpu_read_sampling_pixels(RenderBackend* r, u8* pixels = NULL)
{
    const size_t bytes = (size_t)r->width * r->height * 4;
    if ( !pixels ) { pixels = (u8*)malloc(bytes); }
    if ( !pixels ) {
        milton_log("Cannot allocate completed canvas sampling image.\n");
        return NULL;
    }
    glReadPixels(0, 0, r->width, r->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    GLenum error = glGetError();
    if ( error != GL_NO_ERROR ) {
        milton_log("Cannot read completed canvas sampling pixels: OpenGL error 0x%x\n", error);
        free(pixels);
        return NULL;
    }
    u32* colors = (u32*)pixels;
    for ( int y = 0; y < r->height / 2; ++y ) {
        for ( int x = 0; x < r->width; ++x ) {
            swap(colors[(size_t)y * r->width + x], colors[(size_t)(r->height - 1 - y) * r->width + x]);
        }
    }
    return pixels;
}

bool
gpu_get_last_rendered_canvas(RenderBackend* r, const u8** pixels, CanvasView* view)
{
    if ( !r->sampling_pixels ) { return false; }
    *pixels = r->sampling_pixels;
    *view = r->sampling_view;
    return true;
}

#include "tile_renderer.cc"
#include "canvas_worker.cc"

void
gpu_render(RenderBackend* r,  i32 view_x, i32 view_y, i32 view_width, i32 view_height)
{
    PUSH_GRAPHICS_GROUP("gpu_render");

    glViewport(0, 0, r->width, r->height);
    glScissor(0, 0, r->width, r->height);
    glEnable(GL_BLEND);

    print_framebuffer_status();

    // TODO: Do less work when idling
    bool hold_display = (r->flags & RenderBackendFlags_BRUSH_RESIZING)
                        && !(r->flags & RenderBackendFlags_NAVIGATION_PREVIEW)
                        && gpu_hold_tile_display(r, SDL_GetTicks());
    if ( hold_display && r->canvas_worker ) { canvas_worker_cancel(r->canvas_worker); }
    if ( !hold_display && !r->preview_background ) {
        bool tiled = r->canvas_worker ? canvas_worker_render(r)
                                     : gpu_render_tile_cache(r, view_x, view_y, view_width, view_height);
        if ( !tiled ) {
            view_x = view_y = 0;
            view_width = r->width;
            view_height = r->height;
            gpu_clip_strokes_and_update(r->tile_arena, r, &r->tile_view, r->tile_view.scale, r->tile_root,
                                        r->tile_working, view_x, view_y, view_width, view_height,
                                        (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW)
                                            ? ClipFlags_NAVIGATION_PREVIEW : ClipFlags_JUST_CLIP);
            gpu_render_canvas(r, view_x, view_y, view_width, view_height, 1.0f,
                              (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW) != 0);
        }
        bool preview = (r->flags & RenderBackendFlags_NAVIGATION_PREVIEW) != 0
                       || (tiled && !r->tiles->display_ready);
        gpu_present_tile_transition(r, tiled && preview && !r->canvas_worker, preview, SDL_GetTicks());
        if ( !r->canvas_worker && !preview && !r->cook_pending && (!r->tiles || !r->tiles->display_fading) ) {
            glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->canvas_texture, 0);
            u8* pixels = gpu_read_sampling_pixels(r);
            if ( !pixels ) { platform_dialog("Cannot cache the completed canvas for color sampling; see the log.", "Rendering error"); }
            else {
                free(r->sampling_pixels);
                r->sampling_pixels = pixels;
                r->sampling_view = r->tile_view;
            }
        }
    }

    GLenum texture_target;
    texture_target = GL_TEXTURE_2D;

    // Use helper_texture as a place to do AA.

    // Blit the canvas to helper_texture

    glDisable(GL_DEPTH_TEST);

    PUSH_GRAPHICS_GROUP("blit to helper texture");
    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture_target,
                              r->helper_texture, 0);
    glBindTexture(texture_target, r->canvas_texture);

    if ( r->preview_background ) {
        gl::set_uniform_i(r->texture_fill_program, "u_preview_background", 1);
        gl::set_uniform_vec3(r->texture_fill_program, "u_background_from", 1, r->preview_background_from.d);
        gl::set_uniform_vec3(r->texture_fill_program, "u_background_to", 1, r->preview_background_to.d);
    }
    gpu_fill_with_texture(r);
    if ( r->preview_background ) { gl::set_uniform_i(r->texture_fill_program, "u_preview_background", 0); }

    POP_GRAPHICS_GROUP();

    // Render GUI on top of helper_texture

    // Render color picker
    // TODO: Only render if view rect intersects picker rect
    if ( r->flags & RenderBackendFlags_GUI_VISIBLE ) {
        gpu_draw_picker_quad(r->picker_program, r->vbo_picker, r->vbo_picker_norm);
    }

    // Do post-processing on painting and on GUI elements. Draw to backbuffer

    PUSH_GRAPHICS_GROUP("postproc");
    glBindFramebufferEXT(GL_FRAMEBUFFER, 0);

    // glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->helper_texture);

    gl::set_uniform_i(r->postproc_program, "u_canvas", 0);

    gl::use_program(r->postproc_program);

    GLint loc = glGetAttribLocation(r->postproc_program, "a_position");
    if ( loc >= 0 ) {
        DEBUG_gl_validate_buffer(r->vbo_screen_quad);
        glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
        glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray((GLuint)loc);
        glVertexAttribPointer(/*attrib location*/ (GLuint)loc,
                              /*size*/ 2, GL_FLOAT, /*normalize*/ GL_FALSE,
                              /*stride*/ 0, /*ptr*/ 0);

        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    }
    POP_GRAPHICS_GROUP();

    // Render outlines after doing AA.

    PUSH_GRAPHICS_GROUP("outlines");
    // Brush outline
    if ( r->brush_outline_visible ) {
        gl::use_program(r->outline_program);
        GLint loc = glGetAttribLocation(r->outline_program, "a_position");
        if ( loc >= 0 ) {
            DEBUG_gl_validate_buffer(r->vbo_outline);
            glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline);

            glVertexAttribPointer(/*attrib location*/(GLuint)loc,
                                  /*size*/2, GL_FLOAT, /*normalize*/GL_FALSE,
                                  /*stride*/0, /*ptr*/0);
            glEnableVertexAttribArray((GLuint)loc);
            GLint loc_s = glGetAttribLocation(r->outline_program, "a_sizes");
            if ( loc_s >= 0 ) {
                DEBUG_gl_validate_buffer(r->vbo_outline_sizes);
                glBindBuffer(GL_ARRAY_BUFFER, r->vbo_outline_sizes);
                glVertexAttribPointer(/*attrib location*/(GLuint)loc_s,
                                      /*size*/2, GL_FLOAT, /*normalize*/GL_FALSE,
                                      /*stride*/0, /*ptr*/0);
                glEnableVertexAttribArray((GLuint)loc_s);
            }
        }
        glDrawArrays(GL_TRIANGLE_FAN, 0,4);
    }
    glDisable(GL_BLEND);

    // Exporter rect
    if ( r->imm_flags & ImmediateFlag_RECT ) {
        // Update data if rect is not degenerate.
        // Draw outline.
        gl::use_program(r->exporter_program);
        GLint loc = glGetAttribLocation(r->exporter_program, "a_position");
        if ( loc>=0 && r->vbo_exporter > 0 ) {
            DEBUG_gl_validate_buffer(r->vbo_exporter);
            gl::vertex_attrib_v2f(r->exporter_program, "a_position", r->vbo_exporter);

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r->exporter_indices);

            glDrawElements(GL_TRIANGLES, r->exporter_indices_count, GL_UNSIGNED_SHORT, 0);
        }
    }
    POP_GRAPHICS_GROUP();  // outlines

    gl::use_program(0);
    POP_GRAPHICS_GROUP(); // gpu_render
}

bool
gpu_render_to_buffer(Milton* milton, u8* buffer, i32 scale, i32 x, i32 y, i32 w, i32 h, f32 background_alpha)
{
    CanvasView saved_view = *milton->view;
    RenderBackend* r = milton->renderer;
    CanvasView* view = milton->view;

    i32 saved_width = r->width;
    i32 saved_height = r->height;
    GLuint saved_fbo = r->fbo;

    i64 wide_w = (i64)w * scale;
    i64 wide_h = (i64)h * scale;
    if ( !buffer || scale <= 0 || w <= 0 || h <= 0
         || wide_w > INT32_MAX || wide_h > INT32_MAX ) {
        milton_log("Export failed: invalid image dimensions.\n");
        return false;
    }
    i32 buf_w = (i32)wide_w;
    i32 buf_h = (i32)wide_h;

    v2i center = view->screen_size / 2;
    v2l pan_delta = {(i64)x + w / 2 - center.x, (i64)y + h / 2 - center.y};
    v2l anchored, pan;
    f32 cos_angle = cosf(view->angle);
    f32 sin_angle = sinf(view->angle);
    f32 pdx = view->flipped ? -(f32)pan_delta.x : (f32)pan_delta.x;
    f32 pdy = (f32)pan_delta.y;
    double dx = trunc((double)(pdx * cos_angle - pdy * sin_angle)) * (double)view->scale;
    double dy = trunc((double)(pdy * cos_angle + pdx * sin_angle)) * (double)view->scale;
    const double limit = (double)CANVAS_LOCAL_TRANSFORM_LIMIT;
    if ( !try_raster_to_canvas_with_scale(view, VEC2L(center), view->scale, &anchored)
         || !(fabs(dx) <= limit && fabs(dy) <= limit)
         || !canvas_add_integral_offset(anchored.x, dx, &pan.x)
         || !canvas_add_integral_offset(anchored.y, dy, &pan.y) ) {
        milton_log("Export failed: canvas coordinate limit exceeded.\n");
        return false;
    }
    view->pan_center = pan;

    milton->view->screen_size = v2i{buf_w, buf_h};
    r->width = buf_w;
    r->height = buf_h;

    milton->view->zoom_center = milton->view->screen_size / 2;
    if ( scale > 1 ) {
        milton->view->scale = (i32)ceill(((f32)milton->view->scale / (f32)scale));
    }

    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);

    // TODO: Check for out-of-memory errors.

    mlt_assert(buf_w == r->width);
    mlt_assert(buf_h == r->height);

    glViewport(0, 0, buf_w, buf_h);
    glScissor(0, 0, buf_w, buf_h);
    gpu_clip_strokes_and_update(&milton->root_arena, r, milton->view, milton->view->scale, milton->canvas->root_layer,
                                &milton->working_stroke, 0, 0, buf_w, buf_h);

    gpu_render_canvas(r, 0, 0, buf_w, buf_h, background_alpha);

    // Post processing
    gl::use_program(r->postproc_program);
    glBindTexture(GL_TEXTURE_2D, r->canvas_texture);

    GLint loc = glGetAttribLocation(r->postproc_program, "a_position");
    if ( loc >= 0 ) {
        DEBUG_gl_validate_buffer(r->vbo_screen_quad);
        glBindBuffer(GL_ARRAY_BUFFER, r->vbo_screen_quad);
        glVertexAttribPointer((GLuint)loc, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray((GLuint)loc);

        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    }

    glEnable(GL_DEPTH_TEST);

    // Read onto buffer
    glReadPixels(0,0,
                 buf_w, buf_h,
                 GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 (GLvoid*)buffer);

    {  // Flip texture
        u32* pixels = (u32*)buffer;
        for ( i64 j = 0; j < buf_h / 2; ++j ) {
            for ( i64 i = 0; i < buf_w; ++i ) {
                i64 idx_up = j * buf_w + i;
                i64 j_down = buf_h - 1 - j;
                i64 idx_down = j_down * buf_w + i;
                // Swap
                u32 pixel = pixels[idx_down];
                pixels[idx_down] = pixels[idx_up];
                pixels[idx_up] = pixel;
            }
        }
    }

    // Cleanup.

    r->fbo = saved_fbo;
    *milton->view = saved_view;
    r->width = saved_width;
    r->height = saved_height;

    glBindFramebufferEXT(GL_FRAMEBUFFER, r->fbo);

    gpu_resize(r, view);
    gpu_update_canvas(r, milton->canvas, view);

    // Re-render
    gpu_clip_strokes_and_update(&milton->root_arena,
                                r, milton->view, milton->view->scale, milton->canvas->root_layer,
                                &milton->working_stroke, 0, 0, r->width,
                                r->height);
    gpu_render(r, 0, 0, r->width, r->height);
    return true;
}

void
gpu_release_data(RenderBackend* r)
{
    free(r->sampling_pixels);
    r->sampling_pixels = NULL;
    gpu_stop_canvas_worker(r);
    gpu_clear_tile_cache(r);
    release(&r->clip_array);
    release(&r->replay_elements);
    release(&r->replay_effects);
    for ( const GroupRenderTextures& group : r->group_textures ) {
        GLuint textures[] = {group.canvas, group.paint, group.eraser};
        glDeleteTextures(array_count(textures), textures);
    }
    release(&r->group_textures);
    GLuint textures[] = {r->replay_layer_texture, r->replay_canvas_texture};
    glDeleteTextures(array_count(textures), textures);
    r->replay_layer_texture = r->replay_canvas_texture = 0;
    r->replay_valid = false;
}


void
imm_begin_frame(RenderBackend* r)
{
    r->imm_flags = 0;
}

void
imm_rect(RenderBackend* r, float left, float right, float top, float bottom, float line_width)
{
    if ( r->vbo_exporter == 0 ) {
        glGenBuffers(1, &r->vbo_exporter);
        mlt_assert(r->exporter_indices == 0);
        glGenBuffers(1, &r->exporter_indices);
    }

    float toparr[] = {
        // Top quad
        left, top - line_width/r->height,
        left, top + line_width/r->height,
        right, top + line_width/r->height,
        right, top - line_width/r->height,

        // Bottom quad
        left, bottom-line_width/r->height,
        left, bottom+line_width/r->height,
        right, bottom+line_width/r->height,
        right, bottom-line_width/r->height,

        // Left
        left-line_width/r->width, top,
        left-line_width/r->width, bottom,
        left+line_width/r->width, bottom,
        left+line_width/r->width, top,

        // Right
        right-line_width/r->width, top,
        right-line_width/r->width, bottom,
        right+line_width/r->width, bottom,
        right+line_width/r->width, top,
    };
    glBindBuffer(GL_ARRAY_BUFFER, r->vbo_exporter);
    DEBUG_gl_mark_buffer(r->vbo_exporter);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)array_count(toparr)*sizeof(*toparr), toparr, GL_DYNAMIC_DRAW);

    u16 indices[] = {
        // top
        0,1,2,
        2,3,0,

        // bottom
        4,5,6,
        6,7,4,

        // left
        8,9,10,
        10,11,8,

        // right
        12,13,14,
        14,15,12,
    };
    glBindBuffer(GL_ARRAY_BUFFER, r->exporter_indices);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)array_count(indices)*sizeof(*indices), indices, GL_STATIC_DRAW);

    r->exporter_indices_count = array_count(indices);

    r->imm_flags |= ImmediateFlag_RECT;
}

void
gpu_reset_stroke(RenderBackend* r, RenderHandle handle)
{
    RenderElement* re = get_render_element(handle);
    if (re) {
        re->count = 0;
    }
}
