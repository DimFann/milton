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

                if ( active_modifiers == Modifier_NONE && milton->settings->rotate_key != 0 &&
                     active_key == milton->settings->rotate_key ) {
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
                if ( (!event->key.repeat || b->accepts_repeats) &&
                     active_modifiers == b->modifiers &&
                     active_key == b->bound_key &&
                     !b->on_release &&
                     b->action != Action_NONE ) {
                    binding_dispatch_action(b->action, input, milton, platform->pointer);
                    platform->force_next_frame = true;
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

                    if ( event.button.button == SDL_BUTTON_LEFT ) {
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
                        v2i press = { event.button.x, event.button.y };
                        platform_point_to_pixel_i(platform, &press);
                        if ( gui_background_picker_press(milton->gui, press, !(keymod & KMOD_ALT)) ) {
                            ImGui::GetIO().WantCaptureMouse = false;
                        }
                    }
                    if ( ImGui::GetIO().WantCaptureMouse ) {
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
                if ( event.button.button == SDL_BUTTON_LEFT
                     || event.button.button == SDL_BUTTON_MIDDLE
                     || event.button.button == SDL_BUTTON_RIGHT ) {
                    if ( event.button.button == SDL_BUTTON_MIDDLE ) {
                        platform->is_middle_button_down = false;
                    }
                    if ( ImGui::GetIO().WantCaptureMouse ) {
                        // NOTE(ameen): button-click events that cause UI changes have 1 frame delay to update.
                        platform->force_next_frame = true;
                    }
                    pointer_up = true;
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

        if ( !ink_stroke_ended || platform->imgui_pointer_captured ) {
            platform->num_point_results = 0;
        }
        platform->imgui_pointer_captured = false;
    }

    milton_input.ctrl_down = (SDL_GetModState() & KMOD_CTRL) != 0;
    milton_input.shift_down = (SDL_GetModState() & KMOD_SHIFT) != 0;
    return milton_input;
}

static void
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
    // Note: Possible crash regarding SDL_main entry point.
    // Note: Event handling, File I/O and Threading are initialized by default
    milton_log("Initializing SDL... ");
    SDL_Init(SDL_INIT_VIDEO);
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
                SDL_DisplayMode dm;
                SDL_GetDesktopDisplayMode(0, &dm);

                window_width = dm.w;
                window_height = dm.h;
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

    Uint32 sdl_window_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI;

    if (is_fullscreen) {
        sdl_window_flags |= SDL_WINDOW_FULLSCREEN;
    }
    else {
        sdl_window_flags |= SDL_WINDOW_RESIZABLE;
    }

    window = SDL_CreateWindow("Milton",
                              SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                              window_width, window_height,
                              sdl_window_flags);

    if ( !window ) {
        milton_log("SDL Error: %s\n", SDL_GetError());
        milton_die_gracefully("SDL could not create window\n");
    }

    platform.window = window;

    // Milton works in pixels, but macOS works distinguishing "points" and
    // "pixels", with most APIs working in points.

    v2l size_px = { window_width, window_height };
    platform_point_to_pixel(&platform, &size_px);

    platform.width = size_px.w;
    platform.height = size_px.h;

    SDL_GLContext gl_context = SDL_GL_CreateContext(window);

    if ( !gl_context ) {
        milton_die_gracefully("Could not create OpenGL context\n");
    }

    if ( !gl::load() ) {
        milton_die_gracefully("Milton could not load the necessary OpenGL functionality. Exiting.");
    }

    // Init ImGUI
    ImGui::CreateContext();


#if USE_GL_3_2
    const char* gl_version = "#version 330 \n";
#else
    const char* gl_version = "#version 120 \n";
#endif

    ImGui_ImplSDL2_InitForOpenGL(window, &gl_context);
    ImGui_ImplOpenGL3_Init(gl_version);

    SDL_GL_SetSwapInterval(1);

    int actual_major = 0;
    int actual_minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &actual_major);
    glGetIntegerv(GL_MINOR_VERSION, &actual_minor);
    if ( !(actual_major == 0 && actual_minor == 0)
         && (actual_major < gl_version_major
             || (actual_major == gl_version_major && actual_minor < gl_version_minor)) ) {
        milton_die_gracefully("This graphics driver does not support OpenGL 2.1+");
    }
    milton_log("Created OpenGL context with version %s\n", glGetString(GL_VERSION));
    milton_log("    and GLSL %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));

    // ==== Initialize milton

    Milton* milton = arena_bootstrap(Milton, root_arena, 1024*1024);

    // Ask for native events to poll tablet events.
    SDL_EventState(SDL_SYSWMEVENT, SDL_ENABLE);

    SDL_SysWMinfo sysinfo;
    SDL_VERSION(&sysinfo.version);

    // Platform-specific setup
#if defined(_MSC_VER)
#pragma warning (push, 0)
#endif
    if ( SDL_GetWindowWMInfo( window, &sysinfo ) ) {
        platform_init(&platform, &sysinfo);
    }
    else {
        milton_die_gracefully("Can't get system info!\n");
    }
#if defined(_MSC_VER)
#pragma warning (pop)
#endif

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
    milton->gui->menu_visible = true;
    if ( is_fullscreen ) {
        milton->gui->menu_visible = false;
    }

    milton_resize_and_pan(milton, {}, {platform.width, platform.height});
    if ( !gpu_start_canvas_worker(milton->renderer, window) ) {
        platform_dialog("Background canvas rendering is unavailable. Using foreground rendering; see the log.", "Rendering error");
    }

    platform.window_id = SDL_GetWindowID(window);

    i32 display_hz = platform_monitor_refresh_hz();

    platform_setup_cursor(&milton->root_arena, &platform);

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
        platform.cursor_default   = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
        platform.cursor_hand      = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND);
        platform.cursor_crosshair = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
        platform.cursor_sizeall   = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);

        platform.cursor_pick = platform.cursor_crosshair;
        SDL_Surface* surf = pick_cursor_surface(1, false, 0);
        if ( surf ) {
            SDL_Cursor* cur = SDL_CreateColorCursor(surf, 15, 15);
            if ( cur ) { platform.cursor_pick = cur; }
            else { milton_log("Cannot create pick crosshair: %s\n", SDL_GetError()); }
            SDL_FreeSurface(surf);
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
        if ( EasyTab != NULL && EasyTab->PenInProximity ) {
            static int previous_orientation = 0;

            // TODO: This logic needs to handle primitives, not just eraser/pen
            bool changed = false;
            if ( EasyTab->Orientation.Altitude < 0 && previous_orientation >= 0 ) {
                milton_input.mode_to_set = MiltonMode::ERASER;
                changed = true;
            }
            else if ( EasyTab->Orientation.Altitude > 0 && previous_orientation <= 0 ) {
                milton_input.mode_to_set = MiltonMode::PEN;
                changed = true;
            }
            if ( changed ) {
                previous_orientation = EasyTab->Orientation.Altitude;
            }
        }

        // Shift+Alt shows a translucent picker centered on the cursor for as long as the chord is held.
        {
            SDL_Keymod mods = SDL_GetModState();
            b32 shift = (mods & KMOD_SHIFT) != 0;
            b32 alt = (mods & KMOD_ALT) != 0;
            b32 ctrl = (mods & KMOD_CTRL) != 0;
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
            b32 touching = EasyTab != NULL && EasyTab->PenInProximity && (EasyTab->Buttons & EasyTab_Buttons_Pen_Touch);
            b32 alt_down = (SDL_GetModState() & KMOD_ALT) != 0;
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
            b32 in_proximity = EasyTab != NULL && EasyTab->PenInProximity;
            b32 pen_touching = in_proximity && (EasyTab->Buttons & EasyTab_Buttons_Pen_Touch);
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
            b32 rmb_scrub = trigger != 1 && (SDL_GetModState() & KMOD_ALT) && platform.is_right_button_down;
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

        // Holding the rotate key (W by default) + LMB drag rotates the canvas around the screen center.
        {
            static b32 rotating_by_key = false;
            b32 want_rotate = false;
            char rk = milton->settings->rotate_key;
            if ( rk != 0 && !ImGui::GetIO().WantCaptureKeyboard &&
                 !(SDL_GetModState() & (KMOD_CTRL | KMOD_ALT | KMOD_SHIFT | KMOD_GUI)) ) {
                const Uint8* keys = SDL_GetKeyboardState(NULL);
                want_rotate = keys[SDL_GetScancodeFromKey((SDL_Keycode)rk)] != 0;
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
            b32 want_zoom = (SDL_GetModState() & KMOD_CTRL) && platform.is_space_down;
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
            SDL_GetMouseState(&x, &y);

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
                    int gmx = 0, gmy = 0, wx = 0, wy = 0, ww = 0, wh = 0;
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
                    else if ( (SDL_GetModState() & KMOD_CTRL)
                              && milton_perspective_control_hovered(milton, {x, y}) ) {
                        cursor_set_and_show(platform.cursor_sizeall);
                    }
                    else if ( milton->current_mode == MiltonMode::EXPORTING ) {
                        cursor_set_and_show(platform.cursor_crosshair);
                        was_exporting = true;
                    }
                    else if ( was_exporting ) {
                        cursor_set_and_show(platform.cursor_default);
                        was_exporting = false;
                    }
                    else if ( milton->current_mode == MiltonMode::EYEDROPPER
                              || (current_mode_is_for_drawing(milton) && (SDL_GetModState() & KMOD_ALT)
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
                    else if ( current_mode_is_for_drawing(milton) && selection_cursor(milton) == 1 ) {
                        cursor_set_and_show(platform.cursor_pick);
                    }
                    else if ( current_mode_is_for_drawing(milton) && selection_cursor(milton) == 2 ) {
                        cursor_set_and_show(platform.cursor_default);
                    }
                    else if ( milton->current_mode == MiltonMode::PEN ||
                              milton->current_mode == MiltonMode::ERASER ||
                              milton->current_mode == MiltonMode::BLUR ||
                              mode_is_for_primitives(milton->current_mode) ) {
                        #if MILTON_HARDWARE_BRUSH_CURSOR
                            cursor_set_and_show(platform.cursor_brush_outline
                                                ? platform.cursor_brush_outline : platform.cursor_brush);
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

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame(window);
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
        suppress_imgui_pointer_input(&platform, ImGui::GetIO().WantCaptureMouse, &input_flags);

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
            b32 shift = (SDL_GetModState() & KMOD_SHIFT) != 0;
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
        milton_update_and_render(milton, &milton_input);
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
            SDL_GL_MakeCurrent(window, gl_context);
            PUSH_GRAPHICS_GROUP("ImGui");
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            POP_GRAPHICS_GROUP();
            gpu_render_hud_picker(milton->renderer);
        }
        PROFILE_GRAPH_END(GL);
        PROFILE_GRAPH_BEGIN(system);
        {
            static i32 applied_vsync = -1;
            i32 want = milton->settings->vsync_off ? 0 : 1;
            if ( want != applied_vsync ) { SDL_GL_SetSwapInterval(want); applied_vsync = want; }
        }
        SDL_GL_SwapWindow(window);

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
        SDL_FreeCursor(platform.cursor_eyedropper);
    }
#if MILTON_HARDWARE_BRUSH_CURSOR
    if ( platform.cursor_brush_outline ) {
        SDL_SetCursor(platform.cursor_default);
        SDL_FreeCursor(platform.cursor_brush_outline);
    }
#endif
    platform_deinit(&platform);

    arena_free(&milton->root_arena);

    // Save preferences.
    v2l size =  { platform.width,platform.height };
    platform_pixel_to_point(&platform, &size);

    prefs.width  = size.w;
    prefs.height = size.h;
    platform_settings_save(&prefs);

    SDL_Quit();

    return 0;
}
