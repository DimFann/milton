// Portions from upstream src/renderer.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

static bool
gpu_supports_high_precision_canvas()
{
    GLuint texture = gl::new_color_texture(1, 1, GL_RGBA16);
    GLuint depth = gl::new_depth_stencil_texture(1, 1);
    GLuint fbo = gl::new_fbo(texture, depth, GL_TEXTURE_2D);
    glBindFramebufferEXT(GL_FRAMEBUFFER, fbo);
    GLenum status = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER);
    GLenum error = glGetError();
    glBindFramebufferEXT(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffersEXT(1, &fbo);
    glDeleteTextures(1, &depth);
    glDeleteTextures(1, &texture);
    if ( status != GL_FRAMEBUFFER_COMPLETE || error != GL_NO_ERROR ) {
        milton_log("Cannot render a high-precision canvas: framebuffer 0x%x, OpenGL error 0x%x.\n", status, error);
        return false;
    }
    return true;
}

static b32
gpu_init_device(RenderBackend* r, CanvasView* view, ColorPicker* picker, bool high_precision_canvas, bool vulkan)
{
    if (vulkan) {
        r->portable_canvas = true;
        auto* device = vulkan_presenter.device();
        r->portable_precision = high_precision_canvas && device && SDL_GPUTextureSupportsFormat(device,
            SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,SDL_GPU_TEXTURETYPE_2D,
            SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        if (high_precision_canvas && !r->portable_precision && picker)
            platform_dialog(loc(TXT_precision_warning),loc(TXT_render_error));
        vulkan_presenter.prewarm(r->portable_precision);
        r->viewport_limits[0] = r->viewport_limits[1] = 8192;
        gpu_resize(r,view);
        return true;
    }
    #if MILTON_DEBUG
        glEnable(GL_DEBUG_OUTPUT);
        if (glDebugMessageCallback) {  glDebugMessageCallback(milton_gl_debug_callback, NULL); }
    #endif

    r->stroke_z = MAX_DEPTH_VALUE - 20;

    {
        GLfloat viewport_dims[2] = {};
        glGetFloatv(GL_MAX_VIEWPORT_DIMS, viewport_dims);
        milton_log("Maximum viewport dimensions, %fx%f\n", viewport_dims[0], viewport_dims[1]);
        GLint texture_limit = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &texture_limit);
        r->viewport_limits[0] = min(viewport_dims[0], (float)texture_limit);
        r->viewport_limits[1] = min(viewport_dims[1], (float)texture_limit);
    }

    // r->current_color = {-1,-1,-1,-1};
    // r->current_radius = -1;

    glEnable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);
    if ( high_precision_canvas && !gpu_supports_high_precision_canvas() ) {
        if ( r->background_context ) { return false; }
        if ( picker ) {
            platform_dialog(loc(TXT_precision_warning), loc(TXT_render_error));
        }
        high_precision_canvas = false;
    }
    // Normalized 16-bit storage keeps the existing clamping and premultiplied blend behavior.
    r->color_format = high_precision_canvas ? GL_RGBA16 : GL_RGBA8;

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
        if (!gl::link_program(r->quad_program, objs, array_count(objs))) return false;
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

        if (!gl::link_program(r->stroke_program, objs, array_count(objs))) return false;
    }
    // Stroke eraser
    {
        GLuint objs[2];
        objs[0] = stroke_vs;
        objs[1] = gl::compile_shader(g_stroke_eraser_f, GL_FRAGMENT_SHADER);

        r->stroke_eraser_program = glCreateProgram();
        if (!gl::link_program(r->stroke_eraser_program, objs, array_count(objs))) return false;

        gl::set_uniform_i(r->stroke_eraser_program, "u_info", 1);
    }
    // Stroke info program
    char* info_config = "";
    char* instance_config = "";
    char batch_config[64];
    r->batch_capacity = MAX_BRISTLES;
    bool instancing = glDrawElementsInstanced != nullptr;
#if !USE_GL_3_2
    info_config = "#ifdef GL_ARB_shader_texture_lod\n"
                  "#extension GL_ARB_shader_texture_lod : enable\n"
                  "#endif\n";
    instance_config = "#extension GL_ARB_draw_instanced : require\n";
    // Legacy contexts may lack instancing or space for the two fragment
    // uniform arrays in addition to the existing brush uniforms.
    GLint components = 0;
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &components);
    if ( components < 1024 ) { r->batch_capacity = 16; }
    instancing = instancing && components >= 256 && SDL_GL_ExtensionSupported("GL_ARB_draw_instanced");
#endif
    {
        GLuint objs[] = {stroke_vs, gl::compile_shader(g_stroke_info_f, GL_FRAGMENT_SHADER, info_config)};
        r->stroke_info_program = glCreateProgram();
        if (!gl::link_program(r->stroke_info_program, objs, array_count(objs))) return false;
    }
    if ( instancing ) {
        snprintf(batch_config, sizeof(batch_config), "#define TIP_BATCH %d\n", r->batch_capacity);
        GLuint shaders[] = {
            gl::compile_shader(g_stroke_raster_v, GL_VERTEX_SHADER, instance_config, batch_config),
            gl::compile_shader(g_stroke_info_f, GL_FRAGMENT_SHADER, info_config, batch_config)
        };
        r->batch_program = glCreateProgram();
        if (!gl::link_program(r->batch_program, shaders, array_count(shaders))) return false;
        cache_stroke_shader_locations(r->batch_program, &r->batch_locations);
        r->batch_tips = glGetUniformLocation(r->batch_program, "u_tips");
        r->batch_shapes = glGetUniformLocation(r->batch_program, "u_shapes");
        r->batch_grid = glGetUniformLocation(r->batch_program, "u_grid");
    }
    // Stroke fill program
    {
        GLuint objs[2];
        objs[0] = stroke_vs;

        r->stroke_fill_program_distance = glCreateProgram();
        r->stroke_fill_program_pressure = glCreateProgram();
        r->stroke_fill_program_pressure_distance = glCreateProgram();

        objs[1] = gl::compile_shader(g_stroke_fill_f, GL_FRAGMENT_SHADER);
        if (!gl::link_program(r->stroke_fill_program_pressure, objs, array_count(objs))) return false;

        objs[1] = gl::compile_shader(g_stroke_fill_f, GL_FRAGMENT_SHADER, "", "#define DISTANCE_TO_OPACITY 1\n#define PRESSURE_TO_OPACITY 0\n");
        if (!gl::link_program(r->stroke_fill_program_distance, objs, array_count(objs))) return false;

        objs[1] = gl::compile_shader(g_stroke_fill_f, GL_FRAGMENT_SHADER, "", "#define DISTANCE_TO_OPACITY 1\n");
        if (!gl::link_program(r->stroke_fill_program_pressure_distance, objs, array_count(objs))) return false;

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
        if (!gl::link_program(r->stroke_clear_program, objs, array_count(objs))) return false;
    }
    {  // Color picker program
        r->picker_program = glCreateProgram();
        GLuint objs[2] = {};

        // g_picker_* generated by shadergen.cc
        objs[0] = gl::compile_shader(g_picker_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_picker_f, GL_FRAGMENT_SHADER);
        if (!gl::link_program(r->picker_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->picker_program, "u_canvas", 0);

        // The HUD gets its own shader objects because release deletes each program's attached shaders.
        r->hud_picker_program = glCreateProgram();
        GLuint hud_objs[2] = {};
        hud_objs[0] = gl::compile_shader(g_picker_v, GL_VERTEX_SHADER);
        hud_objs[1] = gl::compile_shader(g_picker_f, GL_FRAGMENT_SHADER);
        if (!gl::link_program(r->hud_picker_program, hud_objs, array_count(hud_objs))) return false;
    }
    {  // Layer blend program
        r->layer_blend_program = glCreateProgram();
        GLuint objs[2] = {};

        objs[0] = gl::compile_shader(g_layer_blend_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_layer_blend_f, GL_FRAGMENT_SHADER);
        if (!gl::link_program(r->layer_blend_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->layer_blend_program, "u_canvas", 0);
    }
    {  // Brush outline program
        r->outline_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_outline_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_outline_f, GL_FRAGMENT_SHADER);

        if (!gl::link_program(r->outline_program, objs, array_count(objs))) return false;
    }
    {  // Exporter program
        r->exporter_program = glCreateProgram();

        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_exporter_rect_f, GL_FRAGMENT_SHADER);

        if (!gl::link_program(r->exporter_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->exporter_program, "u_canvas", 0);
    }
    {
        r->texture_fill_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_texture_fill_f, GL_FRAGMENT_SHADER);

        if (!gl::link_program(r->texture_fill_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->texture_fill_program, "u_canvas", 0);
    }
    {
        r->postproc_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_postproc_f, GL_FRAGMENT_SHADER);

        if (!gl::link_program(r->postproc_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->postproc_program, "u_canvas", 0);
        gl::set_uniform_i(r->postproc_program, "u_dither_output", high_precision_canvas);
    }
    {
        r->blur_program = glCreateProgram();
        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_blur_f, GL_FRAGMENT_SHADER);
        if (!gl::link_program(r->blur_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->blur_program, "u_canvas", 0);
    }
    {
        r->blur_brush_program = glCreateProgram();
        char* composite_config = "";
        if ( instancing ) { composite_config = batch_config; }
        GLuint objs[] = { gl::compile_shader(g_simple_v, GL_VERTEX_SHADER),
                          gl::compile_shader(g_blur_brush_f, GL_FRAGMENT_SHADER, composite_config) };
        if (!gl::link_program(r->blur_brush_program, objs, array_count(objs))) return false;
        gl::set_uniform_i(r->blur_brush_program, "u_canvas", 0);
        gl::set_uniform_i(r->blur_brush_program, "u_blurred", 1);
        gl::set_uniform_i(r->blur_brush_program, "u_mask", 2);
        gl::set_uniform_f(r->blur_brush_program, "u_levels", r->color_format == GL_RGBA16 ? 65535.0f : 255.0f);
        r->composite_count = glGetUniformLocation(r->blur_brush_program, "u_tip_count");
        r->composite_grid = glGetUniformLocation(r->blur_brush_program, "u_grid");
        r->preserve_color_location = glGetUniformLocation(r->blur_brush_program, "u_preserve_color");
        r->blur_pass_location = glGetUniformLocation(r->blur_brush_program, "u_pass");
    }
    {
        GLuint program = r->spectral_blur_program = glCreateProgram();
        GLuint objs[] = { gl::compile_shader(g_simple_v, GL_VERTEX_SHADER),
                          gl::compile_shader(g_spectral_blur_f, GL_FRAGMENT_SHADER) };
        if (!gl::link_program(program, objs, array_count(objs))) return false;
        gl::set_uniform_i(program, "u_canvas", 0);
        gl::set_uniform_i(program, "u_absorption0", 1);
        gl::set_uniform_i(program, "u_mask", 2);
        gl::set_uniform_i(program, "u_absorption1", 3);
        gl::set_uniform_i(program, "u_residual", 4);
    }
#if MILTON_DEBUG
    {  // Simple program
        r->simple_program = glCreateProgram();

        GLuint objs[2] = {};
        objs[0] = gl::compile_shader(g_simple_v, GL_VERTEX_SHADER);
        objs[1] = gl::compile_shader(g_simple_f, GL_FRAGMENT_SHADER);

        if (!gl::link_program(r->simple_program, objs, array_count(objs))) return false;
    }
#endif

    cache_stroke_shader_locations(r->stroke_program, &r->stroke_locations);
    cache_stroke_shader_locations(r->stroke_eraser_program, &r->stroke_eraser_locations);
    cache_stroke_shader_locations(r->stroke_clear_program, &r->stroke_clear_locations);
    cache_stroke_shader_locations(r->stroke_info_program, &r->stroke_info_locations);
    cache_stroke_shader_locations(r->stroke_fill_program_pressure, &r->stroke_fill_pressure_locations);

    // Framebuffer object for canvas. Layer buffer
    {
        r->canvas_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h, r->color_format);
        r->eraser_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h, r->color_format);

        r->helper_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h, r->color_format);

        // Stroke info buffer
        {
            r->stroke_info_texture = gl::new_color_texture(view->screen_size.w, view->screen_size.h, r->color_format);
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
    return true;
}

b32
gpu_init(RenderBackend* r, CanvasView* view, ColorPicker* picker, bool high_precision_canvas)
{
    return gpu_init_device(r,view,picker,high_precision_canvas,vulkan_presenter.renderer!=nullptr);
}

void
gpu_resize(RenderBackend* r, CanvasView* view)
{
    if (r->portable_canvas) {
        r->width = view->screen_size.w;
        r->height = view->screen_size.h;
        return;
    }
    r->replay_valid = false;
    r->width = view->screen_size.w;
    r->height = view->screen_size.h;
    if ( r->allocated_width == r->width && r->allocated_height == r->height ) { return; }
    r->allocated_width = r->width;
    r->allocated_height = r->height;
    r->liquefy_preview_valid = false;
    if ( r->liquefy_preview_texture ) {
        glDeleteTextures(1, &r->liquefy_preview_texture);
        r->liquefy_preview_texture = 0;
    }

    gl::resize_color_texture(r->eraser_texture, r->width, r->height, r->color_format);
    gl::resize_color_texture(r->canvas_texture, r->width, r->height, r->color_format);
    gl::resize_color_texture(r->helper_texture, r->width, r->height, r->color_format);
    gl::resize_color_texture(r->stroke_info_texture, r->width, r->height, r->color_format);
    if ( r->opacity_stroke_texture ) {
        gl::resize_color_texture(r->opacity_stroke_texture, r->width, r->height, r->color_format);
    }
    for ( GLuint texture : r->blur_brush_textures ) {
        if ( texture ) { gl::resize_color_texture(texture, r->width, r->height, r->color_format); }
    }
    if ( r->replay_layer_texture ) {
        gl::resize_color_texture(r->replay_layer_texture, r->width, r->height, r->color_format);
        gl::resize_color_texture(r->replay_canvas_texture, r->width, r->height, r->color_format);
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
    if (r->portable_canvas) return;
    if ( r->scale != scale ) { r->replay_valid = false; }
    r->scale = scale;
    GLuint ps[] = {
        r->stroke_program,
        r->stroke_eraser_program,
        r->stroke_info_program,
        r->batch_program,
        r->stroke_fill_program_pressure,
        r->stroke_fill_program_pressure_distance,
        r->stroke_fill_program_distance,
        r->stroke_clear_program,
    };
    for (sz i = 0; i < array_count(ps); ++i) {
        if ( !ps[i] ) { continue; }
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
        r->batch_program,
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
        r->spectral_blur_program,
    };
    for ( u64 pi = 0; pi < array_count(programs); ++pi ) {
        if ( !programs[pi] ) { continue; }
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
        r->batch_program,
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
        if ( !ps[i] ) { continue; }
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
