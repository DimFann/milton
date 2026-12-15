// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#define IMGUI_IMPL_OPENGL_LOADER_CUSTOM "gl.h"
#include <imgui.h>
#include "imgui_impl_sdl.h"
#include "imgui_impl_opengl3.h"

#include "milton.h"
#include "gl_helpers.h"
#include "gui.h"
#include "persist.h"
#include "bindings.h"


static void
cursor_set_and_show(SDL_Cursor* cursor)
{
    if ( SDL_GetCursor() != cursor ) { SDL_SetCursor(cursor); }
    platform_cursor_show();
}

static SDL_Surface*
membrane_cursor_surface()
{
    int source_width = 0, source_height = 0;
    u8* icon = stbi_load_from_memory(g_icon_membrane_png, (int)sizeof(g_icon_membrane_png),
                                     &source_width, &source_height, NULL, 4);
    if ( !icon ) { return NULL; }

    const int width = max(1, (int)roundf(source_width*0.75f));
    const int height = max(1, (int)roundf(source_height*0.75f));
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width + 2, height + 2, 32, SDL_PIXELFORMAT_RGBA32);
    if ( surface ) {
        SDL_FillRect(surface, NULL, 0);
        const u32 white = SDL_MapRGBA(surface->format, 255, 255, 255, 255);
        const u32 black = SDL_MapRGBA(surface->format, 0, 0, 0, 255);
        auto pixel = [&](int x, int y) -> u32& {
            return ((u32*)((u8*)surface->pixels + y*surface->pitch))[x];
        };
        for ( int y = 0; y < height; ++y ) {
            for ( int x = 0; x < width; ++x ) {
                // Sample four points before thresholding so thin parts of the icon survive shrinking.
                int alpha = 0;
                for ( int dy = 1; dy <= 3; dy += 2 ) {
                    for ( int dx = 1; dx <= 3; dx += 2 ) {
                        const int sx = (4*x + dx)*source_width / (4*width);
                        const int sy = (4*y + dy)*source_height / (4*height);
                        alpha += icon[(sy*source_width + sx)*4 + 3];
                    }
                }
                if ( alpha >= 4*96 ) { pixel(x + 1, y + 1) = white; }
            }
        }
        // Outline the opaque white glyph in opaque black, including the diagonals.
        for ( int y = 1; y <= height; ++y ) {
            for ( int x = 1; x <= width; ++x ) {
                if ( pixel(x, y) != white ) { continue; }
                for ( int dy = -1; dy <= 1; ++dy ) {
                    for ( int dx = -1; dx <= 1; ++dx ) {
                        u32& neighbor = pixel(x + dx, y + dy);
                        if ( neighbor == 0 ) { neighbor = black; }
                    }
                }
            }
        }
    }
    stbi_image_free(icon);
    return surface;
}

static SDL_Cursor*
create_membrane_cursor()
{
    SDL_Surface* surface = membrane_cursor_surface();
    if ( !surface ) { return NULL; }
    // The membrane glyph is centered around the sampling point.
    SDL_Cursor* cursor = SDL_CreateColorCursor(surface, surface->w/2, surface->h/2);
    SDL_FreeSurface(surface);
    return cursor;
}

static SDL_Surface*
pick_cursor_surface(i32 unit, bool swatch, u32 color)
{
    const int size = (swatch ? 49 : 32) * unit;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_RGBA32);
    if ( !surface ) {
        milton_log("Cannot allocate native eyedropper cursor: %s\n", SDL_GetError());
        return NULL;
    }
    SDL_FillRect(surface, NULL, 0);
    auto fill = [&](int x, int y, int w, int h, u32 value) {
        SDL_Rect rect = {x * unit, y * unit, w * unit, h * unit};
        SDL_FillRect(surface, &rect, value);
    };
    const u32 white = SDL_MapRGBA(surface->format, 255, 255, 255, 255);
    const u32 black = SDL_MapRGBA(surface->format, 0, 0, 0, 255);
    for ( int pass = 0; pass < 2; ++pass ) {
        int t = pass == 0 ? 2 : 0;
        u32 value = pass == 0 ? white : black;
        for ( int i = 3; i <= 14; ++i ) {
            for ( int w = -t; w <= 1 + t; ++w ) {
                fill(15 - i, 15 + w, 1, 1, value); fill(16 + i, 15 + w, 1, 1, value);
                fill(15 + w, 15 - i, 1, 1, value); fill(15 + w, 16 + i, 1, 1, value);
            }
        }
    }
    if ( swatch ) {
        const v4i c = color_u32_to_v4i(color);
        fill(33, 33, 16, 16, black);
        fill(34, 34, 14, 14, white);
        fill(35, 35, 12, 12, SDL_MapRGBA(surface->format, (u8)c.r, (u8)c.g, (u8)c.b, 255));
    }
    return surface;
}

void
platform_update_eyedropper_cursor(PlatformState* platform, v3f rgb, f32 scale)
{
    const u32 color = color_v4i_to_u32(v4i{(i32)roundf(rgb.r * 255), (i32)roundf(rgb.g * 255),
                                           (i32)roundf(rgb.b * 255), 255});
    const i32 unit = clamp((i32)roundf(scale), 1, 4);
    if ( platform->cursor_eyedropper_scale == unit && platform->cursor_eyedropper_color == color ) { return; }
    SDL_Cursor* previous = platform->cursor_eyedropper;
    SDL_Cursor* cursor = NULL;
    SDL_Surface* surface = pick_cursor_surface(unit, true, color);
    if ( surface ) {
        cursor = SDL_CreateColorCursor(surface, 15 * unit, 15 * unit);
        if ( !cursor ) { milton_log("Cannot create native eyedropper cursor: %s; using the plain crosshair.\n", SDL_GetError()); }
        SDL_FreeSurface(surface);
    }
    SDL_Cursor* current = SDL_GetCursor();
    if ( current == platform->cursor_pick || (previous && current == previous) ) {
        cursor_set_and_show(cursor ? cursor : platform->cursor_pick);
    }
    if ( previous ) { SDL_FreeCursor(previous); }
    platform->cursor_eyedropper = cursor;
    platform->cursor_eyedropper_color = color;
    platform->cursor_eyedropper_scale = unit;
}

#if MILTON_HARDWARE_BRUSH_CURSOR
static SDL_Surface*
brush_cursor_surface(i32 radius, i32 shape, f32 aspect, f32 angle)
{
    float reach = shape == 1 ? sqrtf(1 + aspect * aspect) : 1;
    // Keep large footprints on the canvas; the native tip still tracks independently.
    if ( radius < 1 || radius * reach + 3 > 127 ) { return NULL; }
    int center = (int)ceilf(radius * reach) + 3;
    int size = 2 * center + 1;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_RGBA32);
    if ( !surface ) {
        milton_log("Cannot allocate native brush cursor: %s\n", SDL_GetError());
        return NULL;
    }
    SDL_FillRect(surface, NULL, 0);
    float c = cosf(angle * 3.14159265f / 180), s = sinf(angle * 3.14159265f / 180);
    u32 black = SDL_MapRGBA(surface->format, 0, 0, 0, 255);
    u32 white = SDL_MapRGBA(surface->format, 255, 255, 255, 255);
    for ( int y = 0; y < size; ++y ) {
        u32* row = (u32*)((u8*)surface->pixels + y * surface->pitch);
        for ( int x = 0; x < size; ++x ) {
            float dx = (float)(x - center), dy = (float)(y - center);
            float distance = shape == 1
                ? max(fabsf(dx * c + dy * s) - radius, fabsf(-dx * s + dy * c) - radius * aspect)
                : sqrtf(dx * dx + dy * dy) - radius;
            if ( distance <= 0 && distance > -1.5f ) { row[x] = black; }
            else if ( distance > 0 && distance < 1.5f ) { row[x] = white; }
        }
    }
    return surface;
}

bool
platform_update_brush_cursor(PlatformState* platform, i32 radius, i32 shape, f32 aspect, f32 angle)
{
    if ( !platform->cursor_brush_cached || platform->cursor_brush_radius != radius
         || platform->cursor_brush_shape != shape || platform->cursor_brush_aspect != aspect
         || platform->cursor_brush_angle != angle ) {
        SDL_Cursor* previous = platform->cursor_brush_outline;
        SDL_Cursor* outline = NULL;
        SDL_Surface* surface = brush_cursor_surface(radius, shape, aspect, angle);
        if ( surface ) {
            outline = SDL_CreateColorCursor(surface, surface->w / 2, surface->h / 2);
            if ( !outline ) { milton_log("Cannot create native brush cursor: %s; using the native tip and canvas footprint.\n", SDL_GetError()); }
            SDL_FreeSurface(surface);
        }
        SDL_Cursor* current = SDL_GetCursor();
        if ( current == platform->cursor_brush || (previous && current == previous) ) {
            SDL_SetCursor(outline ? outline : platform->cursor_brush);
        }
        if ( previous ) { SDL_FreeCursor(previous); }
        platform->cursor_brush_outline = outline;
        platform->cursor_brush_radius = radius;
        platform->cursor_brush_shape = shape;
        platform->cursor_brush_aspect = aspect;
        platform->cursor_brush_angle = angle;
        platform->cursor_brush_cached = true;
    }
    return platform->cursor_brush_outline && SDL_GetCursor() == platform->cursor_brush_outline
           && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE;
}

static void
platform_set_drawing_cursor(Milton* milton)
{
    i32 shape = 0;
    f32 aspect = 1, angle = 0;
    if ( get_outline_bitmap(milton) || get_outline_corner_radius(milton) > 0
         || get_outline_shape(milton, &shape, &aspect, &angle) ) {
        platform_cursor_hide();
    } else {
        PlatformState* platform = milton->platform;
        cursor_set_and_show(platform->cursor_brush_outline ? platform->cursor_brush_outline : platform->cursor_brush);
    }
}
#endif

static bool
eyedropper_uses_tablet(Milton* milton, const MiltonInput* input)
{
    return EasyTab && EasyTab->PenInProximity
           && (milton->current_mode == MiltonMode::EYEDROPPER || input->mode_to_set == MiltonMode::EYEDROPPER);
}

LayoutType
get_current_keyboard_layout()
{
    LayoutType layout = LayoutType_QWERTY;  // Default to QWERTY bindings.

    char keys[] = {
        (char)SDL_GetKeyFromScancode(SDL_SCANCODE_Q),
        (char)SDL_GetKeyFromScancode(SDL_SCANCODE_R),
        (char)SDL_GetKeyFromScancode(SDL_SCANCODE_Y),
        '\0',
    };

    if ( strcmp(keys, "qry") == 0 ) {
        layout = LayoutType_QWERTY;
    }
    else if ( strcmp(keys, "ary") == 0 ) {
        layout = LayoutType_AZERTY;
    }
    else if ( strcmp(keys, "qrz") == 0 ) {
        layout = LayoutType_QWERTZ;
    }
    else if ( strcmp(keys, "q,f") ) {
        layout = LayoutType_DVORAK;
    }
    else if ( strcmp(keys, "qwj") == 0 ) {
        layout = LayoutType_COLEMAK;
    }

    return layout;
}

// True while the Shift+Alt picker is up or still owns the current press.
static b32
hud_picker_active(Milton* milton)
{
    return milton->gui && (milton->gui->hud_visible || milton->gui->hud_owns_input);
}

// True when Ctrl+Alt is held and the settings allow the mouse/pen drag brush scrub.
static b32
brush_scrub_pen_chord(Milton* milton)
{
    if ( milton->settings->brush_scrub_trigger == 0 ) { return false; }
    b32 ctrl = (SDL_GetModState() & KMOD_CTRL) != 0;
    b32 alt  = (SDL_GetModState() & KMOD_ALT) != 0;
#if defined(_WIN32)
    ctrl = ctrl || (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    alt  = alt  || (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
#endif
    return ctrl && alt;
}

void
shortcut_handle_key(Milton* milton, PlatformState* platform, SDL_Event* event, MiltonInput* input, b32 is_keyup)
{
    ImGuiIO& io = ImGui::GetIO();
    SDL_Keymod m = (SDL_Keymod)event->key.keysym.mod;

    if (io.WantCaptureKeyboard) {
        int key = event->key.keysym.scancode;
        IM_ASSERT(key >= 0 && key < IM_ARRAYSIZE(io.KeysDown));
        io.KeysDown[key] = (event->type == SDL_KEYDOWN);
        io.KeyShift = ((m & KMOD_SHIFT) != 0);
        io.KeyCtrl = ((m & KMOD_CTRL) != 0);
        io.KeyAlt = ((m & KMOD_ALT) != 0);
        io.KeySuper = ((m & KMOD_GUI) != 0);
    }
    else {
        MiltonBindings* bindings = &milton->settings->bindings;

        SDL_Keycode k = event->key.keysym.sym;

        i8 active_key = 0;
        if (k >= 1 && k <= 127) {
            active_key = k;
        }
        else {
            switch (k) {
                case SDLK_F1:           { active_key = Binding::F1;  } break;
                case SDLK_F2:           { active_key = Binding::F2;  } break;
                case SDLK_F3:           { active_key = Binding::F3;  } break;
                case SDLK_F4:           { active_key = Binding::F4;  } break;
                case SDLK_F5:           { active_key = Binding::F5;  } break;
                case SDLK_F6:           { active_key = Binding::F6;  } break;
                case SDLK_F7:           { active_key = Binding::F7;  } break;
                case SDLK_F8:           { active_key = Binding::F8;  } break;
                case SDLK_F9:           { active_key = Binding::F9;  } break;
                case SDLK_F10:          { active_key = Binding::F10; } break;
                case SDLK_F11:          { active_key = Binding::F11; } break;
                case SDLK_F12:          { active_key = Binding::F12; } break;
                case SDLK_KP_0:         { active_key = Binding::KP_0; } break;
                case SDLK_KP_1:         { active_key = Binding::KP_1; } break;
                case SDLK_KP_2:         { active_key = Binding::KP_2; } break;
                case SDLK_KP_3:         { active_key = Binding::KP_3; } break;
                case SDLK_KP_4:         { active_key = Binding::KP_4; } break;
                case SDLK_KP_5:         { active_key = Binding::KP_5; } break;
                case SDLK_KP_6:         { active_key = Binding::KP_6; } break;
                case SDLK_KP_7:         { active_key = Binding::KP_7; } break;
                case SDLK_KP_8:         { active_key = Binding::KP_8; } break;
                case SDLK_KP_9:         { active_key = Binding::KP_9; } break;
                case SDLK_KP_PLUS:      { active_key = Binding::KP_PLUS; } break;
                case SDLK_KP_MINUS:     { active_key = Binding::KP_MINUS; } break;
                case SDLK_KP_PERIOD:    { active_key = Binding::KP_PERIOD; } break;
                case SDLK_KP_DIVIDE:    { active_key = Binding::KP_DIVIDE; } break;
                case SDLK_KP_MULTIPLY:  { active_key = Binding::KP_MULTIPLY; } break;
                default: {  } break;
            }
        }

        u32 active_modifiers = 0;

        if (m & KMOD_CTRL) { active_modifiers |= Modifier_CTRL; }
        if (m & KMOD_SHIFT) { active_modifiers |= Modifier_SHIFT; }
        if (m & KMOD_GUI) { active_modifiers |= Modifier_WIN; }
        if (m & KMOD_ALT) { active_modifiers |= Modifier_ALT; }
        if (platform->is_space_down || k == SDLK_SPACE) { active_modifiers |= Modifier_SPACE; }

        if (is_keyup) {

            // Switch on k again, this time catching when some of the modifiers were released.
            switch (k) {
                case SDLK_LSHIFT:
                case SDLK_RSHIFT: {
                    active_modifiers |= Modifier_SHIFT;
                } break;
                case SDLK_LALT:
                case SDLK_RALT: {
                    active_modifiers |= Modifier_ALT;
                } break;
                case SDLK_LGUI:
                case SDLK_RGUI: {
                    active_modifiers |= Modifier_WIN;
                } break;
                case SDLK_LCTRL:
                case SDLK_RCTRL: {
                    active_modifiers |= Modifier_CTRL;
                } break;
            }

            for (sz i = Action_COUNT + 1; i < Action_COUNT_WITH_RELEASE; ++i) {
                Binding* b = &bindings->bindings[i];
                if ( b->bound_key == Binding::UNBOUND && b->action != Action_DRAG_BRUSH_SIZE && b->action != Action_TRANSFORM &&
                     b->action != ActionRelease_DRAG_BRUSH_SIZE && b->action != ActionRelease_TRANSFORM ) {
                    continue;  // Unbound; only the modifier-only gestures may have no key.
                }
                if ( (!event->key.repeat || b->accepts_repeats) &&
                     active_modifiers == b->modifiers &&
                     active_key == b->bound_key &&
                     b->on_release &&
                     b->action != Action_NONE ) {
                    binding_dispatch_action(b->action, input, milton, platform->pointer);
                    platform->force_next_frame = true;
                }
            }
        }
        // keydown
        else  {
            for (sz i = 0; i < Action_COUNT; ++i) {
                Binding* b = &bindings->bindings[i];
                if ( b->bound_key == Binding::UNBOUND && b->action != Action_DRAG_BRUSH_SIZE && b->action != Action_TRANSFORM &&
                     b->action != ActionRelease_DRAG_BRUSH_SIZE && b->action != ActionRelease_TRANSFORM ) {
                    continue;  // Unbound; only the modifier-only gestures may have no key.
                }

                if ( active_modifiers == Modifier_NONE && active_key != 0
                     && (active_key == milton->settings->rotate_key
                         || active_key == milton->settings->rotate_alt_key) ) {
                    continue;  // Reserved for rotation
                }
                if ( b->action == Action_TOGGLE_PRESERVE_OPACITY
                     && milton->current_mode != MiltonMode::PEN ) {
                    continue;
                }
                if ( b->action == Action_TOGGLE_BLUR_OPACITY_SMOOTHING
                     && milton->current_mode != MiltonMode::BLUR ) {
                    continue;
                }
                if ( active_modifiers == b->modifiers && active_key == b->bound_key
                     && !b->on_release && b->action != Action_NONE ) {
                    if ( b->action == Action_TOGGLE_GUI ) {
                        // SDL has already forwarded the press to ImGui. Don't let the
                        // visibility shortcut also tab into a control as the panes reappear.
                        const int key = event->key.keysym.scancode;
                        if ( key >= 0 && key < IM_ARRAYSIZE(io.KeysDown) ) { io.KeysDown[key] = false; }
                    }
                    if ( !event->key.repeat || b->accepts_repeats ) {
                        binding_dispatch_action(b->action, input, milton, platform->pointer);
                        platform->force_next_frame = true;
                    }
                }
            }

        }
        if ( k == SDLK_SPACE && !is_keyup ) {
            platform->is_space_down = true;
        }
    }
}

#if defined(_WIN32)
// Dark or light native title bar (Windows 10 1809+/11). Silently does nothing if unsupported.
static void
window_set_dark_titlebar(SDL_Window* window, bool dark)
{
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if ( !SDL_GetWindowWMInfo(window, &info) ) { return; }
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if ( !dwm ) { return; }
    typedef HRESULT (WINAPI *SetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    SetAttrFn fn = (SetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if ( fn ) {
        BOOL v = dark ? TRUE : FALSE;
        if ( FAILED(fn(info.info.win.window, 20, &v, sizeof(v))) ) {
            fn(info.info.win.window, 19, &v, sizeof(v));
        }
    }
    FreeLibrary(dwm);
}
#endif

void
panning_update(PlatformState* platform, b32 rotating)
{
    auto reset_pan_start = [platform]() {
        platform->pan_start = VEC2L(platform->pointer);
        platform->pan_point = platform->pan_start;  // No huge pan_delta at beginning of pan.
    };

    platform->was_panning = platform->is_panning;

    // Panning and rotating never overlap: rotation cancels any pan and blocks new ones.
    if ( rotating ) {
        platform->is_panning = false;
        platform->waiting_for_pan_input = false;
        return;
    }

    // Panning from GUI menu, waiting for input
    if ( platform->waiting_for_pan_input ) {
        if ( platform->is_pointer_down ) {
            platform->waiting_for_pan_input = false;
            platform->is_panning = true;
            reset_pan_start();
        }
        // Space cancels waiting
        if ( platform->is_space_down ) {
            platform->waiting_for_pan_input = false;
        }
    }
    else {
        if ( platform->is_panning ) {
            if ( (!platform->is_pointer_down && !platform->is_space_down)
                 || !platform->is_pointer_down ) {
                platform->is_panning = false;
            }
            else {
                platform->pan_point = VEC2L(platform->pointer);
            }
        }
        else {
            // Ctrl+Space+drag is zoom, not pan.
            b32 ctrl_down = (SDL_GetModState() & KMOD_CTRL) != 0;
            if ( (platform->is_space_down && !ctrl_down && platform->is_pointer_down)
                 || platform->is_middle_button_down ) {
                platform->is_panning = true;
                reset_pan_start();
            }
        }
    }
}

MiltonInput
sdl_event_loop(Milton* milton, PlatformState* platform)
{
    MiltonInput milton_input = {};
    milton_input.mode_to_set = MiltonMode::MODE_COUNT;
    auto note_transform_input = [&]() {
        if ( platform->is_space_down || platform->is_panning || platform->is_middle_button_down
             || milton->current_mode == MiltonMode::TRANSFORM
             || milton->current_mode == MiltonMode::DRAG_ZOOM
             || milton->current_mode == MiltonMode::PEEK_OUT ) {
            milton_input.flags |= MiltonInputFlags_TRANSFORM_INPUT;
        }
    };
    note_transform_input();

    b32 pointer_up = false;
    b32 ink_stroke_ended = false;

    v2i input_point = {};

    platform->num_pressure_results = 0;
    platform->num_point_results = 0;
    platform->keyboard_layout = get_current_keyboard_layout();

    SDL_Event event;
    while ( SDL_PollEvent(&event) ) {
        ImGui_ImplSDL2_ProcessEvent(&event);

        Uint32 event_type = event.type;
        bool ink_event = false;
#if defined(_WIN32)
        ink_event = platform_is_ink_event(event);
        if ( ink_event ) { event_type = SDL_SYSWMEVENT; }
#endif
        SDL_Keymod keymod = SDL_GetModState();

#if 0
        if ( (keymod & KMOD_ALT) )
        {
            milton_input.mode_to_set = MiltonMode_EYEDROPPER;
        }
#endif


#if defined(_MSC_VER)
#pragma warning (push)
#pragma warning (disable : 4061)
#endif
        switch ( event_type ) {
            case SDL_QUIT: {
                platform_cursor_show();
                milton_try_quit(milton);
            } break;
            case SDL_SYSWMEVENT: {
                EasyTabResult er = EASYTAB_EVENT_NOT_HANDLED;
                if (!EasyTab) { break; }

                i32 bit_touch_old = (EasyTab->Buttons & EasyTab_Buttons_Pen_Touch);

#if defined(_WIN32)
                if ( ink_event ) {
                    v2i position = {};
                    er = platform_handle_ink_event(event, &position);
                    if ( er == EASYTAB_OK ) {
                        platform_point_to_pixel_i(platform, &position);
                        platform->pointer = position;
                    }
                } else
#endif
                {
                    er = platform_handle_sysevent(platform, &event.syswm);
                }

                if ( er == EASYTAB_OK ) {
                    i32 bit_touch = (EasyTab->Buttons & EasyTab_Buttons_Pen_Touch);
                    i32 bit_lower = (EasyTab->Buttons & EasyTab_Buttons_Pen_Lower);
                    i32 bit_upper = (EasyTab->Buttons & EasyTab_Buttons_Pen_Upper);

                    // Pen in use but not drawing. A contact that resized the brush stays inert after Ctrl+Alt is released.
                    if ( !bit_touch ) { platform->pen_scrub_hold = false; }
                    else if ( brush_scrub_pen_chord(milton) ) { platform->pen_scrub_hold = true; }
                    b32 scrub_chord = platform->pen_scrub_hold;
                    b32 taking_pen_input = EasyTab->PenInProximity
                                           && bit_touch
                                           && !( bit_upper || bit_lower )
                                           && !scrub_chord;

                    b32 pen_alt_pick = bit_touch && !bit_touch_old && (keymod & KMOD_ALT)
                                       && !scrub_chord && !hud_picker_active(milton) && current_mode_is_for_drawing(milton)
                                       && !selection_lasso_armed(milton);
                    if ( taking_pen_input ) {
                        if ( !bit_touch_old ) {
                            milton_input.flags |= MiltonInputFlags_PRIMARY_PRESS;
                            v2i press = platform->pointer;
                            if ( !ink_event && EasyTab->NumPackets > 0 ) {
                                press = { EasyTab->PosX[0], EasyTab->PosY[0] };
                                platform_point_to_pixel_i(platform, &press);
                            }
                            gui_background_picker_press(milton->gui, press, !pen_alt_pick);
                        }
                        platform->is_pointer_down = true;
                    }
                    if ( pen_alt_pick ) {
                        milton_input.mode_to_set = MiltonMode::EYEDROPPER;
                        if ( !ink_event && EasyTab->NumPackets > 0 ) {
                            v2i p = { EasyTab->PosX[EasyTab->NumPackets-1], EasyTab->PosY[EasyTab->NumPackets-1] };
                            platform_point_to_pixel_i(platform, &p);
                            platform->pointer = p;
                        }
                    } else if ( milton->current_mode != MiltonMode::EYEDROPPER ) {
                        // Ink release can still carry in-contact samples from before lift-off.
                        bool append_packets = taking_pen_input ||
                            (ink_event && !bit_touch && bit_touch_old && platform->is_pointer_down && !scrub_chord);
                        for ( int pi = 0; append_packets && pi < EasyTab->NumPackets; ++pi ) {
                            v2l point = { EasyTab->PosX[pi], EasyTab->PosY[pi] };

                            platform_point_to_pixel(platform, &point);

                            if ( point.x >= 0 && point.y >= 0 ) {
                                if ( platform->num_point_results < MAX_INPUT_BUFFER_ELEMS ) {
                                    int index = platform->num_point_results++;
                                    milton_input.points[index] = point;
                                    milton_input.tilt_angles[index] = EasyTab->PacketTiltAngle[pi];
                                    milton_input.tilt_valid[index] = EasyTab->PacketTiltValid[pi];
                                }
                                if ( platform->num_pressure_results < MAX_INPUT_BUFFER_ELEMS ) {
                                    milton_input.pressures[platform->num_pressure_results++] = EasyTab->Pressure[pi];
                                }
                            }
                        }
                    }

                    if ( !bit_touch && bit_touch_old ) {
                        if ( milton->current_mode == MiltonMode::EYEDROPPER || milton_input.mode_to_set == MiltonMode::EYEDROPPER
                             || milton->current_mode == MiltonMode::TRANSFORM ) {
                            milton_input.flags |= MiltonInputFlags_CLICKUP;
                        }
                        pointer_up = true;  // Wacom does not seem to send button-up messages after
                                            // using stylus buttons while stroking.
                        ink_stroke_ended = ink_event;
                        milton_input.flags |= MiltonInputFlags_PRIMARY_RELEASE;
                    }


                    if ( !ink_event && EasyTab->NumPackets > 0 ) {
                        v2i point = { EasyTab->PosX[EasyTab->NumPackets-1], EasyTab->PosY[EasyTab->NumPackets-1] };

                        platform_point_to_pixel_i(platform, &point);

                        platform->pointer = point;
                    }
                }

                if (er == EASYTAB_NEEDS_REINIT) {
                    platform_dialog("Tablet information changed. You might want to restart Milton", "Tablet info changed.");
                }
            } break;
            case SDL_MOUSEBUTTONDOWN: {
                if ( event.button.windowID != platform->window_id ) {
                    break;
                }
#if defined(_WIN32)
                // Ink handles the pen tip release. Do not finalize again on its mouse alias.
                if ( event.button.button == SDL_BUTTON_LEFT && platform_ink_in_proximity() ) {
                    break;
                }
#endif
                if ( event.button.button == SDL_BUTTON_RIGHT ) {
                    platform->is_right_button_down = true;
                }

                if (   (event.button.button == SDL_BUTTON_LEFT && ( EasyTab == NULL || !EasyTab->PenInProximity))
                     || event.button.button == SDL_BUTTON_MIDDLE
                     // Ignoring right click events for now
                     /*|| event.button.button == SDL_BUTTON_RIGHT*/ ) {

                    bool want_capture = ImGui::GetIO().WantCaptureMouse;
                    if ( event.button.button == SDL_BUTTON_LEFT ) {
                        v2i press = { event.button.x, event.button.y };
                        platform_point_to_pixel_i(platform, &press);
                        const bool picker_input = gui_picker_pointer_passthrough(milton->gui, press);
                        if ( brush_scrub_pen_chord(milton) && !hud_picker_active(milton)
                             && !ImGui::GetIO().WantCaptureMouse && current_mode_is_for_drawing(milton)
                             && !selection_lasso_armed(milton) ) {
                            platform->mouse_scrub_hold = true;
                            platform->is_pointer_down = false;
                            platform->pointer = { event.button.x, event.button.y };
                            platform_point_to_pixel_i(platform, &platform->pointer);
                            drag_brush_size_start(milton, platform->pointer);
                            if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
                                // Keep the press origin even if motion is queued in the same frame.
                                milton->drag_brush->start_point = platform->pointer;
                                milton->drag_brush->outline_point = platform->pointer;
                                milton->drag_brush->by_distance = milton->settings->brush_resize_by_distance != 0;
                            }
                            break;
                        }
                        if ( picker_input || GImGui->OpenPopupStack.Size > 0 ) {
                            if ( gui_background_picker_press(milton->gui, press, !(keymod & KMOD_ALT)) ) {
                                want_capture = false;
                            }
                        }
                        if ( picker_input ) { want_capture = false; }
                    }
                    if ( want_capture ) {
                        platform->force_next_frame = true;
                    }
                    else {
                        v2l long_point = { event.button.x, event.button.y };

                        platform_point_to_pixel(platform, &long_point);

                        v2i point = v2i{(int)long_point.x, (int)long_point.y};

                        if ( !platform->is_panning && point.x >= 0 && point.y > 0
                             && event.button.button == SDL_BUTTON_LEFT && (keymod & KMOD_ALT)
                             && !hud_picker_active(milton)
                             && current_mode_is_for_drawing(milton) && !selection_lasso_armed(milton) ) {
                            // Alt+LMB: eyedropper, sampled live until release.
                            platform->pointer = point;
                            platform->is_pointer_down = true;
                            milton_input.mode_to_set = MiltonMode::EYEDROPPER;
                        }
                        else if ( !platform->is_panning && point.x >= 0 && point.y > 0 ) {
                            milton_input.click = point;
                            if ( event.button.button == SDL_BUTTON_LEFT ) {
                                milton_input.flags |= MiltonInputFlags_PRIMARY_PRESS;
                            }

                            platform->is_pointer_down = true;
                            platform->pointer = point;
                            platform->is_middle_button_down = (event.button.button == SDL_BUTTON_MIDDLE);

                            if ( platform->num_point_results < MAX_INPUT_BUFFER_ELEMS ) {
                                milton_input.points[platform->num_point_results++] = VEC2L(point);
                            }
                            if ( platform->num_pressure_results < MAX_INPUT_BUFFER_ELEMS ) {
                                milton_input.pressures[platform->num_pressure_results++] = NO_PRESSURE_INFO;
                            }
                        }
                    }
                }
            } break;
            case SDL_MOUSEBUTTONUP: {
                if ( event.button.windowID != platform->window_id ) {
                    break;
                }
                if ( event.button.button == SDL_BUTTON_LEFT && platform->mouse_scrub_hold ) {
                    platform->mouse_scrub_hold = false;
                    break;
                }
                if ( event.button.button == SDL_BUTTON_RIGHT ) {
                    platform->is_right_button_down = false;
                    if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE ) {
                        break;  // Releasing RMB ends the brush scrub, not a stroke.
                    }
                }
                if ( milton->current_mode == MiltonMode::MEMBRANE && event.button.button == SDL_BUTTON_RIGHT ) {
                    break;
                }
                if ( event.button.button == SDL_BUTTON_LEFT
                     || event.button.button == SDL_BUTTON_MIDDLE
                     || event.button.button == SDL_BUTTON_RIGHT ) {
                    if ( event.button.button == SDL_BUTTON_MIDDLE ) {
                        platform->is_middle_button_down = false;
                    }
                    // Pen holds can generate mouse button aliases. Only the
                    // tablet's contact transition should finish that lasso.
                    if ( (selection_tracing_lasso(milton) && event.button.button != SDL_BUTTON_LEFT)
                         || (selection_lasso_armed(milton) && EasyTab && EasyTab->PenInProximity
                             && (EasyTab->Buttons & EasyTab_Buttons_Pen_Touch)) ) {
                        break;
                    }
                    if ( ImGui::GetIO().WantCaptureMouse ) {
                        // NOTE(ameen): button-click events that cause UI changes have 1 frame delay to update.
                        platform->force_next_frame = true;
                    }
                    pointer_up = true;
                    if ( event.button.button == SDL_BUTTON_LEFT ) {
                        milton_input.flags |= MiltonInputFlags_PRIMARY_RELEASE;
                    }
                    milton_input.flags |= MiltonInputFlags_CLICKUP;
                    milton_input.flags |= MiltonInputFlags_END_STROKE;
                }
            } break;
            case SDL_MOUSEMOTION: {
                if (event.motion.windowID != platform->window_id) {
                    break;
                }
                if ( eyedropper_uses_tablet(milton, &milton_input) ) { break; }

                input_point = {event.motion.x, event.motion.y};

                platform_point_to_pixel_i(platform, &input_point);

                platform->pointer = input_point;

                // In case the wacom driver craps out, or anything goes wrong (like the event queue
                // overflowing ;)) then we default to receiving WM_MOUSEMOVE. If we catch a single
                // point, then it's fine. It will get filtered out in milton_stroke_input

                if (EasyTab == NULL || !EasyTab->PenInProximity) {
                    if (platform->is_pointer_down) {
                        if (!platform->is_panning &&
                            (input_point.x >= 0 && input_point.y >= 0)) {
                            if (platform->num_point_results < MAX_INPUT_BUFFER_ELEMS) {
                                milton_input.points[platform->num_point_results++] = VEC2L(input_point);
                            }
                            if (platform->num_pressure_results < MAX_INPUT_BUFFER_ELEMS) {
                                milton_input.pressures[platform->num_pressure_results++] = NO_PRESSURE_INFO;
                            }
                        }
                    }
                }
                break;
            }
            case SDL_MOUSEWHEEL: {
                if ( event.wheel.windowID != platform->window_id ) {
                    break;
                }
                if ( !ImGui::GetIO().WantCaptureMouse ) {
                    v2i zoom_center = platform->pointer;
                    if ( milton_set_zoom_at_point(milton, zoom_center) ) {
                        milton_input.scale += event.wheel.y;
                    }
                    // ImGui has a delay of 1 frame when displaying zoom info.
                    // Force next frame to have the value up to date.
                    platform->force_next_frame = true;
                }

                break;
            }
            case SDL_KEYDOWN: {
                shortcut_handle_key(milton, platform, &event, &milton_input, /*is_keyup*/false);
            } break;
            case SDL_KEYUP: {
                if ( event.key.windowID != platform->window_id ) {
                    break;
                }

                SDL_Keycode keycode = event.key.keysym.sym;

                if ( keycode == SDLK_SPACE ) {
                    platform->is_space_down = false;
                }
                shortcut_handle_key(milton, platform, &event, &milton_input, /*is_keyup*/true);
            } break;
            case SDL_WINDOWEVENT: {
                if ( platform->window_id != event.window.windowID ) {
                    break;
                }
                switch ( event.window.event ) {
                    // Just handle every event that changes the window size.
                case SDL_WINDOWEVENT_MOVED:
                    if ( selection_tracing_lasso(milton) ) { break; }
                    platform->num_point_results = 0;
                    platform->num_pressure_results = 0;
                    platform->is_pointer_down = false;
                    platform->imgui_pointer_captured = false;
                    break;
                case SDL_WINDOWEVENT_RESIZED:
                case SDL_WINDOWEVENT_SIZE_CHANGED: {

                    v2i size = { event.window.data1, event.window.data2 };
                    platform_point_to_pixel_i(platform, &size);

                    platform->width = size.w;
                    platform->height = size.h;


                    milton_input.flags |= MiltonInputFlags_FULL_REFRESH;
                    glViewport(0, 0, platform->width, platform->height);
                    break;
                }
                case SDL_WINDOWEVENT_LEAVE:
                    if ( event.window.windowID != platform->window_id ) {
                        break;
                    }
                    if ( milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE ) {
                        platform_cursor_show();
                    }
                    break;
                    // --- A couple of events we might want to catch later...
                case SDL_WINDOWEVENT_ENTER:
                    {
                    } break;
                    break;
                case SDL_WINDOWEVENT_FOCUS_GAINED:
                    platform->force_next_frame = true;
                    break;
                case SDL_WINDOWEVENT_FOCUS_LOST:
                    milton_input.flags |= MiltonInputFlags_FOCUS_LOST;
                    if ( platform->is_pointer_down || platform->imgui_pointer_captured ) {
                        milton_input.flags |= MiltonInputFlags_END_STROKE | MiltonInputFlags_CLICKUP;
                    }
                    platform->num_point_results = 0;
                    platform->num_pressure_results = 0;
                    platform->is_pointer_down = false;
                    platform->imgui_pointer_captured = false;
                    platform->is_space_down = false;
                    platform->is_middle_button_down = false;
                    platform->is_right_button_down = false;
                    platform->mouse_scrub_hold = false;
                    platform->is_panning = false;
                    platform->force_next_frame = true;
                    if ( EasyTab ) {
                        EasyTab->Buttons = 0;
                        EasyTab->PenInProximity = EASYTAB_FALSE;
                        EasyTab->NumPackets = 0;
                    }
                    break;
                default:
                    break;
                }
            } break;
            default: {
                break;
            }
        }
#if defined(_MSC_VER)
#pragma warning (pop)
#endif
        note_transform_input();
        if ( platform->should_quit || ink_stroke_ended ) {
            break;
        }
#if defined(_WIN32)
        // Leave enough room for the next native pen batch, or process it next frame.
        static_assert(MAX_INPUT_BUFFER_ELEMS >= EASYTAB_PACKETQUEUE_SIZE, "Input buffer must fit a pen batch");
        if ( platform->num_point_results > MAX_INPUT_BUFFER_ELEMS - EASYTAB_PACKETQUEUE_SIZE ) {
            break;
        }
#endif
    }  // ---- End of SDL event loop

    if ( pointer_up ) {
        if ( !platform->is_panning && (platform->is_pointer_down || platform->imgui_pointer_captured) ) {
            milton_input.flags |= MiltonInputFlags_END_STROKE;
        }
        platform->is_pointer_down = false;

        if ( (!ink_stroke_ended && milton->current_mode != MiltonMode::MEMBRANE && !selection_tracing_lasso(milton))
             || platform->imgui_pointer_captured ) {
            platform->num_point_results = 0;
        }
        platform->imgui_pointer_captured = false;
    }

    milton_input.ctrl_down = (SDL_GetModState() & KMOD_CTRL) != 0;
    milton_input.shift_down = (SDL_GetModState() & KMOD_SHIFT) != 0;
    return milton_input;
}

static void
