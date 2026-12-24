// Portions from upstream src/sdl_milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

suppress_imgui_pointer_input(PlatformState* platform, b32 capture, int* input_flags)
{
    if ( capture ) {
        if ( platform->is_pointer_down ) { platform->imgui_pointer_captured = true; }
        platform->num_point_results = 0;
        platform->is_pointer_down = false;
        *input_flags |= MiltonInputFlags_IMGUI_GRABBED_INPUT;
    }
    if ( platform->imgui_pointer_captured ) { platform->num_point_results = 0; }
}

// ---- milton_main

int
milton_main(bool is_fullscreen, char* file_to_open)
{
    {
        static char* release_string
#if MILTON_DEBUG
                = "Debug";
#else
                = "Release";
#endif

        milton_log("Running Milton %d.%d.%d (%s) \n", MILTON_MAJOR_VERSION, MILTON_MINOR_VERSION, MILTON_MICRO_VERSION, release_string);
    }
    init_localization();
    load_language();
    // Note: Possible crash regarding SDL_main entry point.
    // Note: Event handling, File I/O and Threading are initialized by default
    milton_log("Initializing SDL... ");
    if ( !SDL_Init(SDL_INIT_VIDEO) ) {
        milton_log("SDL initialization failed: %s\n", SDL_GetError());
        milton_die_gracefully(loc(TXT_fatal_sdl_video));
    }
    SDL_EnableScreenSaver();
    milton_log("Done.\n");

    PlatformState platform = {};

    PlatformSettings prefs = {};

    milton_log("Loading preferences...\n");
    if ( platform_settings_load(&prefs) ) {
        milton_log("Prefs file window size: %dx%d\n", prefs.width, prefs.height);
    }

    i32 window_width = 1280;
    i32 window_height = 800;
    {
        if (prefs.width > 0 && prefs.height > 0) {
            if ( !is_fullscreen ) {
                window_width = prefs.width;
                window_height = prefs.height;
            }
            else {
                // TODO: Does this work on retina mac?
                milton_log("Running fullscreen\n");
                const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
                if ( !dm ) {
                    milton_log("Display query failed: %s\n", SDL_GetError());
                    milton_die_gracefully(loc(TXT_fatal_display_query));
                }

                window_width = dm->w;
                window_height = dm->h;
            }
        }
    }

    milton_log("Window dimensions: %dx%d \n", window_width, window_height);

    platform.ui_scale = 1.0f;

    platform.keyboard_layout = get_current_keyboard_layout();

#if USE_GL_3_2
    i32 gl_version_major = 3;
    i32 gl_version_minor = 2;
    milton_log("Requesting OpenGL 3.2 context.\n");
#else
    i32 gl_version_major = 2;
    i32 gl_version_minor = 1;
    milton_log("Requesting OpenGL 2.1 context.\n");
#endif

    SDL_Window* window = NULL;
    milton_log("Creating Milton Window\n");

    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, gl_version_major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, gl_version_minor);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, true);
    #if USE_GL_3_2
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    #endif
    #if MILTON_DEBUG
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
    #endif

    const bool prefer_vulkan = renderer_preference(false);
    const char* backend = SDL_getenv("MILTON_RENDERER");
    bool use_vulkan = backend ? strcmp(backend,"vulkan") == 0 : prefer_vulkan;
    SDL_WindowFlags sdl_window_flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;

    if (is_fullscreen) {
        sdl_window_flags |= SDL_WINDOW_FULLSCREEN;
    }
    else {
        sdl_window_flags |= SDL_WINDOW_RESIZABLE;
    }

    if (use_vulkan) {
        window = SDL_CreateWindow("Milton",window_width,window_height,sdl_window_flags | SDL_WINDOW_VULKAN);
        if (!vulkan_presenter.open(window,window_width,window_height)) {
            milton_log("Vulkan unavailable (%s). Falling back to OpenGL.\n",SDL_GetError());
            vulkan_presenter.close();
            if (window) SDL_DestroyWindow(window);
            use_vulkan = false;
        }
    }
    if (!use_vulkan)
        window = SDL_CreateWindow("Milton",window_width,window_height,sdl_window_flags | SDL_WINDOW_OPENGL);
    SDL_Window* drawable = use_vulkan ? vulkan_presenter.drawable : window;

    if ( !window ) {
        milton_log("SDL Error: %s\n", SDL_GetError());
        milton_die_gracefully(loc(TXT_fatal_window_create));
    }

    platform.window = window;

    // Milton works in pixels, but macOS works distinguishing "points" and
    // "pixels", with most APIs working in points.

    v2l size_px = { window_width, window_height };
    platform_point_to_pixel(&platform, &size_px);

    platform.width = size_px.w;
    platform.height = size_px.h;

    SDL_GLContext gl_context = SDL_GL_CreateContext(drawable);

    if ( !gl_context ) {
        milton_log("OpenGL context creation failed: %s\n", SDL_GetError());
        milton_die_gracefully(loc(TXT_fatal_gl_context));
    }

    if ( !gl::load() ) {
        milton_die_gracefully(loc(TXT_fatal_gl_load));
    }

    // Init ImGUI
    ImGui::CreateContext();


#if USE_GL_3_2
    const char* gl_version = "#version 330 \n";
#else
    const char* gl_version = "#version 120 \n";
#endif

    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    const bool initialized = use_vulkan
        ? ImGui_ImplSDL3_InitForSDLRenderer(window,vulkan_presenter.renderer)
            && ImGui_ImplSDLRenderer3_Init(vulkan_presenter.renderer)
        : ImGui_ImplSDL3_InitForOpenGL(window,gl_context) && ImGui_ImplOpenGL3_Init(gl_version);
    if (!initialized)
        milton_die_gracefully(loc(TXT_fatal_imgui_init));

    SDL_GL_SetSwapInterval(use_vulkan ? 0 : 1);
    if (use_vulkan) milton_log("Vulkan UI and presentation active.\n");

    int actual_major = 0;
    int actual_minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &actual_major);
    glGetIntegerv(GL_MINOR_VERSION, &actual_minor);
    if ( !(actual_major == 0 && actual_minor == 0)
         && (actual_major < gl_version_major
             || (actual_major == gl_version_major && actual_minor < gl_version_minor)) ) {
        milton_die_gracefully(loc(TXT_fatal_gl_version));
    }
    milton_log("Created OpenGL context with version %s\n", glGetString(GL_VERSION));
    milton_log("    and GLSL %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));

    // ==== Initialize milton

    Milton* milton = arena_bootstrap(Milton, root_arena, 1024*1024);

    const char* tablet = SDL_getenv("MILTON_TABLET");
    const bool prefer_legacy = tablet_preference(false);
    platform.legacy_tablet = tablet ? strcmp(tablet, "legacy") == 0 : prefer_legacy;
    if ( platform.legacy_tablet ) {
        platform.legacy_event = SDL_RegisterEvents(1);
        platform.legacy_tablet = platform.legacy_event != 0;
    }
    platform_init(&platform, window);

    platform.ui_scale = platform_ui_scale(&platform);
    milton_log("UI scale is %f\n", platform.ui_scale);
    // Initialize milton
    PATH_CHAR* file_to_open_ = NULL;
    PATH_CHAR buffer[MAX_PATH] = {};

    if ( file_to_open ) {
        file_to_open_ = (PATH_CHAR*)buffer;
    }

    str_to_path_char(file_to_open, (PATH_CHAR*)file_to_open_, MAX_PATH*sizeof(*file_to_open_));

    milton_init(milton, platform.width, platform.height, platform.ui_scale, (PATH_CHAR*)file_to_open_);
    milton->platform = &platform;
    milton->gui->prefer_vulkan = milton->gui->pending_vulkan = prefer_vulkan;
    milton->gui->prefer_legacy_tablet = milton->gui->pending_legacy_tablet = prefer_legacy;
    milton->gui->menu_visible = true;
    if ( is_fullscreen ) {
        milton->gui->menu_visible = false;
    }

    milton_resize_and_pan(milton, {}, {platform.width, platform.height});
    if ( !gpu_start_canvas_worker(milton->renderer, drawable) ) {
        platform_dialog(loc(TXT_worker_failure), loc(TXT_render_error));
    }

    platform.window_id = SDL_GetWindowID(window);

    i32 display_hz = platform_monitor_refresh_hz();

    platform_setup_cursor(&milton->root_arena, &platform);
    platform.cursor_membrane = create_membrane_cursor();

    // Sometimes SDL sets the window position such that it's impossible to move
    // without using Windows shortcuts that not everyone knows. Check if this
    // is the case and set a good default.
    if (!is_fullscreen) {
        const int pixel_padding = platform_titlebar_height(&platform);
        int x = 0, y = 0;
        SDL_GetWindowPosition(window, &x, &y);
        SDL_SetWindowPosition(window, min(max(0, x), platform.width - pixel_padding), min(max(pixel_padding, y), platform.height  - pixel_padding));
    }

    // ImGui setup
    {
        milton_log("ImGUI setup\n");
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = NULL;  // Don't save any imgui.ini file
        gui_load_icons();
        PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("Carlito.ttf");
        platform_fname_at_exe(fname, MAX_PATH);
        FILE* fd = platform_fopen(fname, TO_PATH_STR("rb"));

        if ( fd ) {
            size_t  ttf_sz = 0;
            void*   ttf_data = NULL;
            //ImFont* im_font =  io.Fonts->ImFontAtlas::AddFontFromFileTTF("carlito.ttf", 14);
            // Load file to memory
            if ( fseek(fd, 0, SEEK_END) == 0 ) {
                long ttf_sz_long = ftell(fd);
                if ( ttf_sz_long != -1 ) {
                    ttf_sz = (size_t)ttf_sz_long;
                    if ( fseek(fd, 0, SEEK_SET) == 0 ) {
                        ttf_data = ImGui::MemAlloc(ttf_sz);
                        if ( ttf_data ) {
                            if ( fread(ttf_data, 1, ttf_sz, fd) == ttf_sz ) {
                                ImFont* im_font = io.Fonts->ImFontAtlas::AddFontFromMemoryTTF(ttf_data, (int)ttf_sz, int(14*platform.ui_scale));
                            }
                            else {
                                milton_log("WARNING: Error reading TTF file\n");
                            }
                        }
                        else {
                            milton_log("WARNING: could not allocate data for font!\n");
                        }
                    }
                }
            }
            fclose(fd);
        }
    }
    // Initialize system cursors
    {
        platform.cursor_default   = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
        platform.cursor_hand      = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
        platform.cursor_crosshair = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
        platform.cursor_sizeall   = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);

        platform.cursor_pick = platform.cursor_crosshair;
        SDL_Surface* surf = pick_cursor_surface(1, false, 0);
        if ( surf ) {
            SDL_Cursor* cur = SDL_CreateColorCursor(surf, 15, 15);
            if ( cur ) { platform.cursor_pick = cur; }
            else { milton_log("Cannot create pick crosshair: %s\n", SDL_GetError()); }
            SDL_DestroySurface(surf);
        }

        cursor_set_and_show(platform.cursor_default);
    }

    // ---- Main loop ----

    while ( !platform.should_quit ) {
        PROFILE_GRAPH_END(system);
        PROFILE_GRAPH_BEGIN(polling);

        u64 frame_start_us = perf_counter();

        ImGuiIO& imgui_io = ImGui::GetIO();

        MiltonInput milton_input = sdl_event_loop(milton, &platform);
        if ( eyedropper_uses_tablet(milton, &milton_input) && SDL_GetKeyboardFocus() == window
             && platform.pointer.x >= 0 && platform.pointer.x < platform.width
             && platform.pointer.y >= 0 && platform.pointer.y < platform.height ) {
            v2l point = VEC2L(platform.pointer);
            platform_pixel_to_point(&platform, &point);
            if ( platform_cursor_get_position(&platform) != platform.pointer ) {
                // Unlike platform_cursor_set_position, do not flush queued pen or mouse samples.
                SDL_WarpMouseInWindow(window, (int)point.x, (int)point.y);
            }
        }

        // Handle pen orientation to switch to eraser or pen.
        if ( platform.tablet.proximity ) {
            static int previous_orientation = 0;

            // TODO: This logic needs to handle primitives, not just eraser/pen
            bool changed = false;
            if ( platform.tablet.orientation < 0 && previous_orientation >= 0 ) {
                milton_input.mode_to_set = MiltonMode::ERASER;
                changed = true;
            }
            else if ( platform.tablet.orientation > 0 && previous_orientation <= 0 ) {
                milton_input.mode_to_set = MiltonMode::PEN;
                changed = true;
            }
            if ( changed ) {
                previous_orientation = platform.tablet.orientation;
            }
        }

        // Shift+Alt shows a translucent picker centered on the cursor for as long as the chord is held.
        {
            SDL_Keymod mods = SDL_GetModState();
            b32 shift = (mods & SDL_KMOD_SHIFT) != 0;
            b32 alt = (mods & SDL_KMOD_ALT) != 0;
            b32 ctrl = (mods & SDL_KMOD_CTRL) != 0;
#if defined(_WIN32)
            alt = alt || (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            ctrl = ctrl || (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
#endif
            b32 want_hud = shift && alt && !ctrl && !ImGui::GetIO().WantCaptureKeyboard;
            if ( want_hud && !milton->gui->hud_visible && !platform.is_pointer_down
                 && milton->working_stroke.num_points == 0 && !milton->gui->owns_user_input
                 && (current_mode_is_for_drawing(milton) || milton->current_mode == MiltonMode::FILL)
                 && !selection_lasso_armed(milton) ) {
                gui_hud_picker_open(milton->gui, platform.pointer, milton->view->screen_size);
                platform.force_next_frame = true;
            }
            else if ( !want_hud && milton->gui->hud_visible ) {
                gui_hud_picker_close(milton->gui);
                platform.force_next_frame = true;
            }
        }

        // Alt + pen tip down starts the eyedropper (level-triggered so it doesn't depend on seeing the touch edge).
        {
            static b32 pen_pick_latched = false;
            b32 touching = platform.tablet.proximity && platform.tablet.down;
            b32 alt_down = (SDL_GetModState() & SDL_KMOD_ALT) != 0;
#if defined(_WIN32)
            alt_down = alt_down || (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
#endif
            if ( !touching ) {
                pen_pick_latched = false;
                platform.pen_scrub_hold = false;
            }
            else if ( brush_scrub_pen_chord(milton) ) {
                platform.pen_scrub_hold = true;
            }
            else if ( alt_down && !pen_pick_latched && !platform.pen_scrub_hold && !hud_picker_active(milton)
                      && current_mode_is_for_drawing(milton)
                      && milton->current_mode != MiltonMode::EYEDROPPER && !selection_lasso_armed(milton) ) {
                pen_pick_latched = true;
                milton_input.mode_to_set = MiltonMode::EYEDROPPER;
            }
        }

        // Alt+RMB hold + horizontal scrub resizes the brush. Takes priority over Alt's transform mode.
        // Ctrl+Alt + LMB or pen drag does the same. The pen can't be warped back like the mouse, so a short
        // contact dropout is bridged and a re-touch during the same Ctrl+Alt hold keeps the outline in place.
        {
            static b32 pen_scrub_session = false;
            static v2i pen_scrub_anchor = {};
            static u32 pen_scrub_last_touch = 0;
            const u32 pen_scrub_grace_ms = 150;

            b32 trigger = milton->settings->brush_scrub_trigger;
            b32 in_proximity = platform.tablet.proximity;
            b32 pen_touching = in_proximity && platform.tablet.down;
            b32 chord = brush_scrub_pen_chord(milton);
            if ( !chord || !in_proximity ) {
                pen_scrub_session = false;
            }
            u32 now = SDL_GetTicks();
            b32 pen_scrub = chord && pen_touching;
            if ( pen_scrub ) {
                pen_scrub_last_touch = now;
            }
            else if ( pen_scrub_session && milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
                u32 since = now - pen_scrub_last_touch;
                if ( since < pen_scrub_grace_ms ) {
                    pen_scrub = true;
                    i32 wait = (i32)(pen_scrub_grace_ms - since);
                    if ( platform.wake_after_ms == 0 || platform.wake_after_ms > wait ) {
                        platform.wake_after_ms = wait;
                    }
                }
            }
            b32 rmb_scrub = trigger != 1 && (SDL_GetModState() & SDL_KMOD_ALT) && platform.is_right_button_down;
            b32 mouse_scrub = chord && platform.mouse_scrub_hold;
            b32 want_scrub = rmb_scrub || pen_scrub || mouse_scrub;
            if ( want_scrub && milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE ) {
                drag_brush_size_start(milton, platform.pointer);
                if ( !rmb_scrub && milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
                    milton->drag_brush->by_distance = milton->settings->brush_resize_by_distance != 0;
                    if ( pen_scrub && pen_scrub_session ) {
                        milton->drag_brush->outline_point = pen_scrub_anchor;
                    } else if ( pen_scrub ) {
                        pen_scrub_session = true;
                        pen_scrub_anchor = milton->drag_brush->outline_point;
                    }
                }
            }
            else if ( !want_scrub && milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
                drag_brush_size_stop(milton);
            }
        }

        // Holding either rotation key (W or R by default) + LMB drag rotates the canvas around the screen center.
        {
            static b32 rotating_by_key = false;
            b32 want_rotate = false;
            if ( !ImGui::GetIO().WantCaptureKeyboard &&
                 !(SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_SHIFT | SDL_KMOD_GUI)) ) {
                const bool* keys = SDL_GetKeyboardState(NULL);
                auto held = [&](char key) {
                    return key != 0 && keys[SDL_GetScancodeFromKey((SDL_Keycode)key, NULL)] != 0;
                };
                want_rotate = held(milton->settings->rotate_key) || held(milton->settings->rotate_alt_key);
            }
            if ( want_rotate && !rotating_by_key && current_mode_is_for_drawing(milton) ) {
                transform_start(milton, platform.pointer);
                rotating_by_key = (milton->current_mode == MiltonMode::TRANSFORM);
            }
            else if ( !want_rotate && rotating_by_key ) {
                transform_stop(milton);
                rotating_by_key = false;
            }
        }

        // Ctrl+Space enters drag-zoom; releasing either key leaves it.
        {
            b32 want_zoom = (SDL_GetModState() & SDL_KMOD_CTRL) && platform.is_space_down;
            if ( want_zoom && milton->current_mode != MiltonMode::DRAG_ZOOM ) {
                drag_zoom_start(milton, platform.pointer);
            }
            else if ( !want_zoom && milton->current_mode == MiltonMode::DRAG_ZOOM ) {
                drag_zoom_stop(milton);
            }
        }

        panning_update(&platform, milton->current_mode == MiltonMode::TRANSFORM);

        static b32 first_run = true;
        if ( first_run ) {
            first_run = false;
            milton_input.flags = MiltonInputFlags_FULL_REFRESH;
        }

        {
            int x = 0;
            int y = 0;
            float mx, my;
            SDL_GetMouseState(&mx, &my);
            x = (int)mx;
            y = (int)my;

            // Convert x,y to pixels
            {
                v2l v = { (long)x, (long)y };
                platform_point_to_pixel(&platform, &v);
                x = v.x;
                y = v.y;
            }

            // NOTE: Calling SDL_SetCursor more than once seems to cause flickering.

            // Handle system cursor and platform state related to current_mode
            {
                    static b32 was_exporting = false;

                    // Outside the client area (OS title bar, borders) the cursor must be visible.
                    float gmx = 0, gmy = 0;
                    int wx = 0, wy = 0, ww = 0, wh = 0;
                    SDL_GetGlobalMouseState(&gmx, &gmy);
                    SDL_GetWindowPosition(window, &wx, &wy);
                    SDL_GetWindowSize(window, &ww, &wh);
                    b32 pointer_outside_client = gmx < wx || gmy < wy || gmx >= wx + ww || gmy >= wy + wh;

                    if ( pointer_outside_client && !platform.is_pointer_down && !platform.is_panning ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( platform.is_panning || platform.waiting_for_pan_input ) {
                        cursor_set_and_show(platform.cursor_sizeall);
                    }
                    // Show resize icon
                    #if !MILTON_HARDWARE_BRUSH_CURSOR
                        #define PAD 20
                        else if (x > milton->view->screen_size.w - PAD
                             || x < PAD
                             || y > milton->view->screen_size.h - PAD
                             || y < PAD ) {
                            cursor_set_and_show(platform.cursor_default);
                        }
                        #undef PAD
                    #endif
                    else if ( milton->gui->hud_visible ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( ImGui::GetIO().WantCaptureMouse ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( (SDL_GetModState() & SDL_KMOD_CTRL)
                              && milton_perspective_control_hovered(milton, {x, y}) ) {
                        cursor_set_and_show(platform.cursor_sizeall);
                    }
                    else if ( milton->current_mode == MiltonMode::EXPORTING && !milton->gui->exporter.use_selection ) {
                        cursor_set_and_show(platform.cursor_crosshair);
                        was_exporting = true;
                    }
                    else if ( was_exporting ) {
                        cursor_set_and_show(platform.cursor_default);
                        was_exporting = false;
                    }
                    else if ( milton->current_mode == MiltonMode::EYEDROPPER
                              || (current_mode_is_for_drawing(milton) && (SDL_GetModState() & SDL_KMOD_ALT)
                                  && milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE
                                  && !platform.is_right_button_down && !selection_lasso_armed(milton)) ) {
                        cursor_set_and_show(milton->current_mode == MiltonMode::EYEDROPPER && platform.cursor_eyedropper
                                            ? platform.cursor_eyedropper : platform.cursor_pick);
                        platform.is_pointer_down = false;
                    }
                    else if ( gui_picker_shown(milton->gui)
                              && is_inside_rect_scalar(get_bounds_for_picker_and_colors(&milton->gui->picker), x,y) ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( milton->current_mode == MiltonMode::MEMBRANE ) {
                        cursor_set_and_show(platform.cursor_membrane ? platform.cursor_membrane
                                                                      : platform.cursor_crosshair);
                    }
                    else if ( current_mode_is_for_drawing(milton) && selection_cursor(milton) == 1 ) {
                        cursor_set_and_show(platform.cursor_pick);
                    }
                    else if ( current_mode_is_for_drawing(milton) && selection_cursor(milton) == 2 ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( milton->current_mode == MiltonMode::PEN ||
                              milton->current_mode == MiltonMode::ERASER ||
                              milton->current_mode == MiltonMode::BLUR ||
                              milton->current_mode == MiltonMode::LIQUEFY ||
                              mode_is_for_primitives(milton->current_mode) ) {
                        #if MILTON_HARDWARE_BRUSH_CURSOR
                            platform_set_drawing_cursor(milton);
                        #else
                            platform_cursor_hide();
                        #endif
                    }
                    else if ( milton->current_mode == MiltonMode::TRANSFORM
                              || milton->current_mode == MiltonMode::DRAG_ZOOM
                              || milton->current_mode == MiltonMode::PEEK_OUT ) {
                        cursor_set_and_show(platform.cursor_crosshair);
                    }
                    else if ( milton->current_mode == MiltonMode::HISTORY ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
                        platform_cursor_hide();
                    }
                    else {
                        cursor_set_and_show(platform.cursor_default);
                    }
                }
        }
        // NOTE:
        //  Previous Milton versions had a hack where SDL was modified to call
        //  milton_osx_tablet_hook, where it would fill up some arrays.
        //  Here we would call milton_osx_poll_pressures to access those arrays.
        //
        //  OSX support is currently in limbo. Those two functions still exist
        //  but are not called anywhere.
        //    -Sergio 2018/07/08

        i32 input_flags = (i32)milton_input.flags;

        if (use_vulkan) ImGui_ImplSDLRenderer3_NewFrame();
        else ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if ( milton->gui->hud_visible ) {
            // The Shift+Alt picker takes every click; keep ImGui from hovering or grabbing under it.
            ImGuiIO& io = ImGui::GetIO();
            io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
            for ( bool& down : io.MouseDown ) { down = false; }
        }
        ImGui::NewFrame();

        // Avoid the case where we stop changing the brush size when we hover over GUI elements.
        if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
            ImGui::GetIO().WantCaptureMouse = false;
        }

        // Clear our pointer input because we captured an ImGui widget!
        const ImVec2 mouse = ImGui::GetMousePos();
        const bool picker_input = ImGui::IsMousePosValid(&mouse)
                                  && gui_picker_pointer_passthrough(milton->gui, {(i32)mouse.x, (i32)mouse.y});
        // A lasso that began on the canvas owns its contact through lift.
        suppress_imgui_pointer_input(&platform, ImGui::GetIO().WantCaptureMouse && !picker_input
                                     && !selection_tracing_lasso(milton), &input_flags);

#if defined(_WIN32)
        {
            static int applied_light = -1;
            int want_light = milton->settings->light_theme ? 1 : 0;
            if ( applied_light != want_light ) {
                window_set_dark_titlebar(window, !want_light);
                applied_light = want_light;
            }
        }
#endif
        milton_imgui_tick(&milton_input, &platform, milton, &prefs);

        // Clear pan delta if we are zooming
        if ( milton_input.scale != 0 ) {
            milton_input.pan_delta = {};
        }
        else if ( platform.is_panning ) {
            input_flags |= MiltonInputFlags_PANNING;
            platform.num_point_results = 0;
        }
        else if ( platform.was_panning ) {
            // Just finished panning. Refresh the screen.
            input_flags |= MiltonInputFlags_FULL_REFRESH;
        }

        if ( platform.num_pressure_results < platform.num_point_results ) {
            platform.num_point_results = platform.num_pressure_results;
        }

        {
            // Strokes still waiting for GPU upload: keep redrawing until they are all in.
            static b32 upload_backlog = false;
            if ( upload_backlog ) { input_flags |= MiltonInputFlags_FULL_REFRESH; }
            i64 pending, done;
            gpu_get_cook_progress(milton->renderer, &pending, &done);
            upload_backlog = pending > 0;
        }
        milton_input.flags = (MiltonInputFlags)( input_flags | (int)milton_input.flags );

        mlt_assert (platform.num_point_results <= platform.num_pressure_results);

        // Shift while brushing/erasing locks the cursor to a screen-space horizontal or vertical line.
        {
            static b32 have_last = false;
            static b32 anchored = false;
            static v2l last_raw = {};
            static v2l anchor = {};
            static int axis = 0;  // 0 undecided, 1 horizontal, 2 vertical
            b32 shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
            b32 drawing_mode = (milton->current_mode == MiltonMode::PEN || milton->current_mode == MiltonMode::ERASER
                                || milton->current_mode == MiltonMode::BLUR)
                               && !selection_lasso_armed(milton)  // Shift adds to the lasso area instead.
                               && !hud_picker_active(milton);
            b32 horizon_lock = false;
            v2f horizon_axis = {};
            v2f horizon_normal = {};
            PerspectiveState* perspective = &milton->canvas->perspective;
            if ( perspective->enabled && perspective->axis_horizon_lock
                 && perspective->initialized
                 && (perspective->mode == PerspectiveMode_2_POINT
                     || perspective->mode == PerspectiveMode_3_POINT
                     || perspective->mode == PerspectiveMode_5_POINT) ) {
                v2l horizon_a = {}, horizon_b = {};
                v2l horizon_b_canvas = perspective->mode == PerspectiveMode_5_POINT
                    ? perspective->five_point_radius : perspective->points[1];
                if ( try_canvas_to_raster_with_scale(milton->view, perspective->points[0],
                                                     milton->view->scale, &horizon_a)
                     && try_canvas_to_raster_with_scale(milton->view, horizon_b_canvas,
                                                        milton->view->scale, &horizon_b) ) {
                    const double dx = canvas_coordinate_difference(horizon_b.x, horizon_a.x);
                    const double dy = canvas_coordinate_difference(horizon_b.y, horizon_a.y);
                    const double length = sqrt(dx*dx + dy*dy);
                    if ( length > 0.0 ) {
                        horizon_axis = v2f{(f32)(dx / length), (f32)(dy / length)};
                        horizon_normal = v2f{-horizon_axis.y, horizon_axis.x};
                        horizon_lock = true;
                    }
                }
            }
            for ( i32 pi = 0; pi < platform.num_point_results; ++pi ) {
                v2l p = milton_input.points[pi];
                if ( !shift || !drawing_mode ) {
                    axis = 0;
                    anchored = false;
                }
                else {
                    if ( !anchored ) {
                        anchor = have_last ? last_raw : p;
                        anchored = true;
                        axis = 0;
                    }
                    if ( axis == 0 ) {
                        v2f delta = v2f{(f32)(p.x - anchor.x), (f32)(p.y - anchor.y)};
                        double horizontal = fabs(horizon_lock
                                                 ? (double)DOT(delta, horizon_axis)
                                                 : (double)delta.x);
                        double vertical = fabs(horizon_lock
                                               ? (double)DOT(delta, horizon_normal)
                                               : (double)delta.y);
                        if ( horizontal >= 6 || vertical >= 6 ) {
                            axis = horizontal * 4 >= vertical * 5 ? 1 : 2;
                        }
                    }
                    if ( axis == 1 && horizon_lock ) {
                        const v2f delta = v2f{(f32)(p.x - anchor.x), (f32)(p.y - anchor.y)};
                        const f32 distance = DOT(delta, horizon_axis);
                        milton_input.points[pi] = v2l{
                            anchor.x + (i64)llround(distance * horizon_axis.x),
                            anchor.y + (i64)llround(distance * horizon_axis.y),
                        };
                    }
                    else if ( axis == 2 && horizon_lock ) {
                        const v2f delta = v2f{(f32)(p.x - anchor.x), (f32)(p.y - anchor.y)};
                        const f32 distance = DOT(delta, horizon_normal);
                        milton_input.points[pi] = v2l{
                            anchor.x + (i64)llround(distance * horizon_normal.x),
                            anchor.y + (i64)llround(distance * horizon_normal.y),
                        };
                    }
                    else if ( axis == 1 ) { milton_input.points[pi] = v2l{ p.x, anchor.y }; }
                    else if ( axis == 2 ) { milton_input.points[pi] = v2l{ anchor.x, p.y }; }
                    else { milton_input.points[pi] = anchor; }
                }
                last_raw = p;
                have_last = true;
            }
            if ( milton_input.flags & MiltonInputFlags_END_STROKE ) {
                have_last = false;
                anchored = false;
                axis = 0;
            }
        }

        milton_input.input_count = platform.num_point_results;
        if ( optimize_active() ) {
            // The layer is being rewritten: ignore all canvas input until it finishes.
            milton_input.input_count = 0;
            milton_input.flags &= (int)MiltonInputFlags_FULL_REFRESH;
            milton_input.scale = 0;
            milton_input.mode_to_set = MiltonMode::MODE_COUNT;
        }

        v2l pan_delta = platform.pan_point - platform.pan_start;
        if (    pan_delta.x != 0
             || pan_delta.y != 0
             || platform.width != milton->view->screen_size.x
             || platform.height != milton->view->screen_size.y ) {
            milton_resize_and_pan(milton, pan_delta, {platform.width, platform.height});
        }
        milton_input.pan_delta = pan_delta;

        // Reset pan_start. Delta is not cumulative.
        platform.pan_start = platform.pan_point;

        // ==== Update and render
        PROFILE_GRAPH_END(polling);
        PROFILE_GRAPH_BEGIN(GL);
        if (use_vulkan && platform.width > 0 && platform.height > 0 &&
            (vulkan_presenter.width != platform.width || vulkan_presenter.height != platform.height)) {
            if (!vulkan_presenter.resize(platform.width,platform.height))
                milton_die_gracefully(loc(TXT_vulkan_failure));
            // SDL GPU recreates the backbuffer at present time after a resize.
            platform.force_next_frame = true;
        }
        milton_update_and_render(milton, &milton_input);
        if ( milton->settings->show_tile_boundaries ) {
            ImDrawList* overlay = ImGui::GetForegroundDrawList();
            tile_visit_grid_lines(milton->renderer->tile_view, [&](v2f a, v2f b) {
                const ImVec2 start(a.x, a.y), end(b.x, b.y);
                overlay->AddLine(start, end, IM_COL32(0, 0, 0, 160), 3.0f);
                overlay->AddLine(start, end, IM_COL32(64, 220, 255, 230));
            });
        }
        selection_draw_overlay(milton);
        gui_perf_stats(milton);
        optimize_draw(milton);
        {
            i64 pending, done;
            gpu_get_cook_progress(milton->renderer, &pending, &done);
            if ( pending > 0 ) { platform.force_next_frame = true; }
        }
        if ( !(milton->flags & MiltonStateFlags_RUNNING) ) {
            platform.should_quit = true;
        }
        {
            ImGuiIO& io = ImGui::GetIO(); (void)io;
            ImGui::Render();
            SDL_GL_MakeCurrent(drawable, gl_context);
            if (use_vulkan) {
                gpu_render_hud_picker(milton->renderer);
                if (platform.width > 0 && platform.height > 0 && !vulkan_presenter.compose(ImGui::GetDrawData()))
                    milton_die_gracefully(loc(TXT_vulkan_failure));
            } else {
                PUSH_GRAPHICS_GROUP("ImGui");
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                POP_GRAPHICS_GROUP();
                gpu_render_hud_picker(milton->renderer);
            }
        }
        PROFILE_GRAPH_END(GL);
        PROFILE_GRAPH_BEGIN(system);
        {
            static i32 applied_vsync = -1;
            i32 want = milton->settings->vsync_off ? 0 : 1;
            if ( want != applied_vsync ) {
                if (use_vulkan) SDL_SetRenderVSync(vulkan_presenter.renderer,want);
                else SDL_GL_SetSwapInterval(want);
                applied_vsync = want;
            }
        }
        if (use_vulkan) {
            if (!SDL_RenderPresent(vulkan_presenter.renderer)) milton_die_gracefully(loc(TXT_vulkan_failure));
        } else SDL_GL_SwapWindow(window);
        gpu_open_preview_presented(milton->renderer);

        platform_event_tick();

        // Wait for input or the remaining frame-cap interval.
        u64 frame_time_us = perf_counter() - frame_start_us;

        i32 cap_hz = display_hz;
        if ( milton->settings->max_fps > 0 && milton->settings->max_fps < cap_hz ) { cap_hz = milton->settings->max_fps; }
        f32 expected_us = (f32)1000000 / cap_hz;
        if ( frame_time_us < expected_us ) {
            f32 to_sleep_us = expected_us - frame_time_us;
            SDL_WaitEventTimeout(NULL, (i32)(to_sleep_us/1000));
        }
        #if REDRAW_EVERY_FRAME
        platform.force_next_frame = true;
        #endif
        // IMGUI events might update until the frame after they are created.
        if ( !platform.force_next_frame ) {
            i32 wake_ms = platform.wake_after_ms;
            if ( milton->settings->show_perf_stats && (!wake_ms || wake_ms > 1000) ) {
                wake_ms = 1000;  // Wake up to refresh the stats readout.
            }
            if ( wake_ms > 0 ) {
                SDL_WaitEventTimeout(NULL, wake_ms);
            } else {
                SDL_WaitEvent(NULL);
            }
        }
        else {
            platform.force_next_frame = false;
        }
        platform.wake_after_ms = 0;
    }

    gui_save_tool_state(milton);
    if ( platform.cursor_eyedropper ) {
        SDL_SetCursor(platform.cursor_default);
        SDL_DestroyCursor(platform.cursor_eyedropper);
    }
#if MILTON_HARDWARE_BRUSH_CURSOR
    if ( platform.cursor_brush_outline ) {
        SDL_SetCursor(platform.cursor_default);
        SDL_DestroyCursor(platform.cursor_brush_outline);
    }
#endif
    if ( platform.cursor_membrane ) {
        SDL_SetCursor(platform.cursor_default);
        SDL_DestroyCursor(platform.cursor_membrane);
    }
    platform_deinit(&platform);

    arena_free(&milton->root_arena);

    // Save preferences.
    v2l size =  { platform.width,platform.height };
    platform_pixel_to_point(&platform, &size);

    prefs.width  = size.w;
    prefs.height = size.h;
    platform_settings_save(&prefs);

    if (use_vulkan) ImGui_ImplSDLRenderer3_Shutdown();
    else ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(gl_context);
    if (use_vulkan) vulkan_presenter.close();
    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}
