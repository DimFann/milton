// Portions from upstream src/sdl_milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#define IMGUI_IMPL_OPENGL_LOADER_CUSTOM "gl.h"
#include <imgui.h>
#include "imgui_impl_sdl3.h"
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
icon_cursor_surface(const u8* png, int size, float scale)
{
    int source_width = 0, source_height = 0;
    u8* icon = stbi_load_from_memory(png, size,
                                     &source_width, &source_height, NULL, 4);
    if ( !icon ) { return NULL; }

    const int width = max(1, (int)roundf(source_width*scale));
    const int height = max(1, (int)roundf(source_height*scale));
    SDL_Surface* surface = SDL_CreateSurface(width + 2, height + 2, SDL_PIXELFORMAT_RGBA32);
    if ( surface ) {
        SDL_FillSurfaceRect(surface, NULL, 0);
        const u32 white = SDL_MapSurfaceRGBA(surface, 255, 255, 255, 255);
        const u32 black = SDL_MapSurfaceRGBA(surface, 0, 0, 0, 255);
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
create_icon_cursor(const u8* png, int size, float scale)
{
    SDL_Surface* surface = icon_cursor_surface(png, size, scale);
    if ( !surface ) { return NULL; }
    SDL_Cursor* cursor = SDL_CreateColorCursor(surface, surface->w/2, surface->h/2);
    SDL_DestroySurface(surface);
    return cursor;
}

// Native and tablet cursors use the same crosshair, hotspot and preview geometry.
template <typename Fill>
static void
pick_cursor_rects(bool swatch, u32 white, u32 black, u32 color, Fill fill)
{
    for ( int t : {2, 0} ) {
        const u32 value = t ? white : black;
        for ( int start : {1, 19} ) {
            fill(start, 15 - t, 12, 2 + 2*t, value);
            fill(15 - t, start, 2 + 2*t, 12, value);
        }
    }
    if ( swatch ) {
        fill(33, 33, 16, 16, black);
        fill(34, 34, 14, 14, white);
        fill(35, 35, 12, 12, color);
    }
}

static SDL_Surface*
pick_cursor_surface(i32 unit, bool swatch, u32 color)
{
    const int size = (swatch ? 49 : 32) * unit;
    SDL_Surface* surface = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_RGBA32);
    if ( !surface ) {
        milton_log("Cannot allocate native eyedropper cursor: %s\n", SDL_GetError());
        return NULL;
    }
    SDL_FillSurfaceRect(surface, NULL, 0);
    auto fill = [&](int x, int y, int w, int h, u32 value) {
        SDL_Rect rect = {x * unit, y * unit, w * unit, h * unit};
        SDL_FillSurfaceRect(surface, &rect, value);
    };
    const v4i c = color_u32_to_v4i(color);
    pick_cursor_rects(swatch, SDL_MapSurfaceRGBA(surface, 255, 255, 255, 255),
                      SDL_MapSurfaceRGBA(surface, 0, 0, 0, 255),
                      SDL_MapSurfaceRGBA(surface, (u8)c.r, (u8)c.g, (u8)c.b, 255), fill);
    return surface;
}

void
platform_update_eyedropper_cursor(PlatformState* platform, v3f rgb, f32 scale)
{
    if ( platform->tablet.proximity ) { return; } // The pen preview samples the picker directly.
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
        SDL_DestroySurface(surface);
    }
    SDL_Cursor* current = SDL_GetCursor();
    if ( current == platform->cursor_pick || (previous && current == previous) ) {
        cursor_set_and_show(cursor ? cursor : platform->cursor_pick);
    }
    if ( previous ) { SDL_DestroyCursor(previous); }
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
    SDL_Surface* surface = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_RGBA32);
    if ( !surface ) {
        milton_log("Cannot allocate native brush cursor: %s\n", SDL_GetError());
        return NULL;
    }
    SDL_FillSurfaceRect(surface, NULL, 0);
    float c = cosf(angle * 3.14159265f / 180), s = sinf(angle * 3.14159265f / 180);
    u32 black = SDL_MapSurfaceRGBA(surface, 0, 0, 0, 255);
    u32 white = SDL_MapSurfaceRGBA(surface, 255, 255, 255, 255);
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
    // A native cursor follows the system mouse, which can be parked far
    // from the tablet tip. Let the canvas draw the pen outline instead.
    if ( platform->tablet.proximity ) { return false; }
    if ( !platform->cursor_brush_cached || platform->cursor_brush_radius != radius
         || platform->cursor_brush_shape != shape || platform->cursor_brush_aspect != aspect
         || platform->cursor_brush_angle != angle ) {
        SDL_Cursor* previous = platform->cursor_brush_outline;
        SDL_Cursor* outline = NULL;
        SDL_Surface* surface = brush_cursor_surface(radius, shape, aspect, angle);
        if ( surface ) {
            outline = SDL_CreateColorCursor(surface, surface->w / 2, surface->h / 2);
            if ( !outline ) { milton_log("Cannot create native brush cursor: %s; using the native tip and canvas footprint.\n", SDL_GetError()); }
            SDL_DestroySurface(surface);
        }
        SDL_Cursor* current = SDL_GetCursor();
        if ( current == platform->cursor_brush || (previous && current == previous) ) {
            SDL_SetCursor(outline ? outline : platform->cursor_brush);
        }
        if ( previous ) { SDL_DestroyCursor(previous); }
        platform->cursor_brush_outline = outline;
        platform->cursor_brush_radius = radius;
        platform->cursor_brush_shape = shape;
        platform->cursor_brush_aspect = aspect;
        platform->cursor_brush_angle = angle;
        platform->cursor_brush_cached = true;
    }
    return platform->cursor_brush_outline && SDL_GetCursor() == platform->cursor_brush_outline
           && SDL_CursorVisible();
}

static void
platform_set_drawing_cursor(Milton* milton)
{
    i32 shape = 0;
    f32 aspect = 1, angle = 0;
    if ( milton->platform->tablet.proximity || get_outline_corner_radius(milton) > 0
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
    return ((milton->platform && milton->platform->tablet.proximity) || (EasyTab && EasyTab->PenInProximity))
           && (milton->current_mode == MiltonMode::EYEDROPPER || input->mode_to_set == MiltonMode::EYEDROPPER);
}

LayoutType
get_current_keyboard_layout()
{
    LayoutType layout = LayoutType_QWERTY;  // Default to QWERTY bindings.

    char keys[] = {
        (char)SDL_GetKeyFromScancode(SDL_SCANCODE_Q, SDL_KMOD_NONE, false),
        (char)SDL_GetKeyFromScancode(SDL_SCANCODE_R, SDL_KMOD_NONE, false),
        (char)SDL_GetKeyFromScancode(SDL_SCANCODE_Y, SDL_KMOD_NONE, false),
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
    else if ( strcmp(keys, "q,f") == 0 ) {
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
    b32 ctrl = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    b32 alt  = (SDL_GetModState() & SDL_KMOD_ALT) != 0;
#if defined(_WIN32)
    ctrl = ctrl || (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    alt  = alt  || (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
#endif
    return ctrl && alt;
}

static bool
finish_held_actions(Milton* milton, PlatformState* platform, MiltonInput* input, const SDL_KeyboardEvent* key)
{
    return platform->held.finish(key,[&](int action) {
        binding_dispatch_action(BindableAction(action),input,milton,platform->pointer);
        platform->force_next_frame = true;
    });
}

static bool animation_contact_active(const PlatformState* p)
{
    return p->is_pointer_down || p->is_middle_button_down || p->is_right_button_down ||
           p->tablet.down || p->pen_zoom_hold || p->pen_scrub_hold || p->mouse_scrub_hold ||
           p->imgui_pointer_captured || p->is_panning || p->waiting_for_pan_input || ImGui::IsAnyMouseDown();
}

// Use event time so a queued press and release retain their actual duration.
// Space still enters the normal navigation path immediately. A contact cancels
// the tap for the whole press, even if it ends before Space comes up.
static void animation_space_event(Milton* m, PlatformState* p, const SDL_Event& e)
{
    auto& start = p->space_tap_start_ns;
    if (!start && (e.type != SDL_EVENT_KEY_DOWN || e.key.key != SDLK_SPACE)) return;
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP ||
        (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.state) || e.type == SDL_EVENT_MOUSE_WHEEL ||
        e.type == SDL_EVENT_PEN_DOWN || e.type == SDL_EVENT_PEN_UP ||
        e.type == SDL_EVENT_PEN_BUTTON_DOWN || e.type == SDL_EVENT_FINGER_DOWN ||
        e.type == SDL_EVENT_FINGER_MOTION || e.type == SDL_EVENT_PINCH_UPDATE ||
        e.type == SDL_EVENT_WINDOW_FOCUS_LOST || e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE ||
        animation_contact_active(p) || ImGui::GetIO().WantCaptureKeyboard || ImGui::GetIO().WantTextInput ||
        !animation_shortcuts_active(m) || !m->settings->space_tap_playback) {
        start = 0;
        return;
    }
    if (e.type != SDL_EVENT_KEY_DOWN && e.type != SDL_EVENT_KEY_UP) return;
    if (e.key.key != SDLK_SPACE || e.key.windowID != p->window_id ||
        (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        start = 0;
        return;
    }
    const u64 now = e.key.timestamp ? e.key.timestamp : SDL_GetTicksNS();
    if (e.type == SDL_EVENT_KEY_DOWN) {
        if (!p->is_space_down && !e.key.repeat) start = now;
    } else {
        if (start && p->is_space_down && now >= start &&
            now-start <= u64(m->settings->space_tap_ms)*1000000) {
            animation_shortcut(m,Action_ANIMATION_PLAY);
            p->force_next_frame = true;
        }
        start = 0;
    }
}

bool
shortcut_handle_key(Milton* milton, PlatformState* platform, SDL_Event* event, MiltonInput* input, b32 is_keyup)
{
    ImGuiIO& io = ImGui::GetIO();
    bool consumed = false;
    SDL_Keymod m = (SDL_Keymod)event->key.mod;

    if (is_keyup) return finish_held_actions(milton,platform,input,&event->key);
    if (!io.WantCaptureKeyboard) {
        MiltonBindings* bindings = &milton->settings->bindings;

        SDL_Keycode k = event->key.key;

        i8 active_key = i8(mlt::shortcut_key(k));
        u32 active_modifiers = 0;

        if (m & SDL_KMOD_CTRL) { active_modifiers |= Modifier_CTRL; }
        if (m & SDL_KMOD_SHIFT) { active_modifiers |= Modifier_SHIFT; }
        if (m & SDL_KMOD_GUI) { active_modifiers |= Modifier_WIN; }
        if (m & SDL_KMOD_ALT) { active_modifiers |= Modifier_ALT; }
        if (platform->is_space_down || k == SDLK_SPACE) { active_modifiers |= Modifier_SPACE; }

        {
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
                if (b->action >= Action_ANIMATION_PREVIOUS && b->action <= Action_ANIMATION_PLAY &&
                    (!animation_shortcuts_active(milton) || io.WantTextInput || animation_contact_active(platform))) continue;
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
                    consumed = true;
                    if ( !event->key.repeat || b->accepts_repeats ) {
                        if (b->action >= Action_PEEK_OUT && b->action <= Action_TRANSFORM) {
                            static_assert(Action_TRANSFORM-Action_PEEK_OUT == ActionRelease_TRANSFORM-ActionRelease_PEEK_OUT);
                            platform->held.press(event->key,ActionRelease_PEEK_OUT+(b->action-Action_PEEK_OUT));
                        }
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
    return consumed;
}

#if defined(_WIN32)
// Dark or light native title bar (Windows 10 1809+/11). Silently does nothing if unsupported.
static void
window_set_dark_titlebar(SDL_Window* window, bool dark)
{
    HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    if ( !hwnd ) { return; }
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if ( !dwm ) { return; }
    typedef HRESULT (WINAPI *SetAttrFn)(HWND, DWORD, LPCVOID, DWORD);
    SetAttrFn fn = (SetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if ( fn ) {
        BOOL v = dark ? TRUE : FALSE;
        if ( FAILED(fn(hwnd, 20, &v, sizeof(v))) ) {
            fn(hwnd, 19, &v, sizeof(v));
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
            b32 ctrl_down = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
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
    b32 pen_stroke_ended = false;

    v2i input_point = {};

    platform->num_pressure_results = 0;
    platform->num_point_results = 0;
    platform->keyboard_layout = get_current_keyboard_layout();

    platform->pen_pressed = false;
    int native_point = -1;
    Uint64 native_time = 0;
    auto& tablet = platform->tablet;
    if (EasyTab) mlt::legacy_tablet_frame(*EasyTab, 0, tablet);
    SDL_Event event;
    while (true) {
        // Leave a batch queued intact when a slow frame fills the buffer.
        // Finish the last motion's pressure and tilt before yielding, even
        // if SDL inserts a mouse alias between motion and axis events.
        static_assert(MAX_INPUT_BUFFER_ELEMS >= mlt::TabletFrame::capacity);
        if (platform->num_point_results > MAX_INPUT_BUFFER_ELEMS - mlt::TabletFrame::capacity) {
            SDL_Event next{};
            bool queued = SDL_PeepEvents(&next,1,SDL_PEEKEVENT,SDL_EVENT_FIRST,SDL_EVENT_LAST)==1;
            bool axis = queued && next.type==SDL_EVENT_PEN_AXIS && native_point>=0
                     && next.common.timestamp==native_time && next.paxis.which==platform->pen.sample.device
                     && next.paxis.x==platform->pen.sample.x && next.paxis.y==platform->pen.sample.y;
            bool alias = queued && next.type==SDL_EVENT_MOUSE_MOTION && next.motion.which==SDL_PEN_MOUSEID;
            if (!axis && !alias) {
                platform->force_next_frame = true;
                SDL_FlushEvent(SDL_EVENT_POLL_SENTINEL);
                break;
            }
        }
        if (!SDL_PollEvent(&event)) break;
        animation_space_event(milton,platform,event);
        if (event.type != SDL_EVENT_KEY_DOWN && ImGui::GetIO().BackendPlatformUserData)
            ImGui_ImplSDL3_ProcessEvent(&event);

        // Let ImGui receive the synthesized mouse stream, but paint from pen events only.
        if ( (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which == SDL_PEN_MOUSEID)
             || ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP)
                 && event.button.which == SDL_PEN_MOUSEID) ) { continue; }
        constexpr Uint32 tablet_event = SDL_EVENT_LAST + 1;
        bool native_pen = !platform->legacy_tablet && platform->pen.process(event, platform->window_id);
        bool history = platform->pen_history_event && event.type == platform->pen_history_event;
        Uint32 event_type = native_pen || history || (platform->legacy_event && platform->legacy_event == event.type)
                            ? tablet_event : event.type;
        bool ink_event = false;
#if defined(_WIN32)
        ink_event = platform_is_ink_event(event);
        if ( ink_event ) { event_type = tablet_event; }
#endif
        SDL_Keymod keymod = SDL_GetModState();

#if 0
        if ( (keymod & SDL_KMOD_ALT) )
        {
            milton_input.mode_to_set = MiltonMode_EYEDROPPER;
        }
#endif


#if defined(_MSC_VER)
#pragma warning (push)
#pragma warning (disable : 4061)
#endif
        switch ( event_type ) {
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (event.window.windowID != platform->window_id) break;
                [[fallthrough]];
            case SDL_EVENT_QUIT: {
                platform_cursor_show();
                milton_try_quit(milton);
            } break;
            case tablet_event: {
                EasyTabResult er = EASYTAB_EVENT_NOT_HANDLED;
                const bool bit_touch_old = tablet.down;
                if (history) {
                    auto* batch = static_cast<mlt::TabletFrame*>(event.user.data1);
                    // A focus change or missing down must never start a
                    // stroke from supplementary samples alone.
                    if (tablet.down && tablet.proximity && platform->pen.sample.proximity
                        && event.user.windowID == platform->window_id) {
                        tablet.count = batch->count;
                        for (int i=0;i<tablet.count;++i) tablet.points[i] = batch->points[i];
                        er = EASYTAB_OK;
                    }
                    SDL_free(batch);
                    native_point = -1;
                } else if (native_pen) {
                    platform->pen.frame(event.type, tablet);
                    // SDL supplies position before pressure and tilt. Fold
                    // axes from the same packet into its existing point so
                    // the smoothing filter runs once per hardware sample.
                    if (event.type == SDL_EVENT_PEN_AXIS && native_point >= 0
                        && event.common.timestamp == native_time && tablet.down) {
                        v2l point = {i64(event.paxis.x),i64(event.paxis.y)};
                        platform_point_to_pixel(platform,&point);
                        if (milton_input.points[native_point] == point) {
                            if (tablet.count) milton_input.pressures[native_point] = tablet.points[0].pressure;
                            milton_input.tilt_angles[native_point] = tablet.tilt_degrees;
                            milton_input.tilt_valid[native_point] = tablet.has_tilt;
                            tablet.count = 0;
                        }
                    } else native_point = -1;
                    er = EASYTAB_OK;
                } else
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
                    er = platform_handle_sysevent(platform, event);
                }

                if ( er == EASYTAB_OK ) {
                    if (!native_pen && !history && EasyTab)
                        mlt::legacy_tablet_frame(*EasyTab, event.common.timestamp, tablet);
                    const bool bit_touch = tablet.down;
                    if (bit_touch || bit_touch_old) platform->space_tap_start_ns = 0;
                    const bool bit_lower = tablet.lower;
                    const bool bit_upper = tablet.upper;

                    // Remember both ends even when down and motion arrive in
                    // the same poll. Tilt-only events must not move the tip.
                    if (bit_touch && (ink_event || tablet.count)) {
                        auto position = [&](int index) {
                            if (ink_event) return platform->pointer;
                            v2i p = {tablet.points[index].x,tablet.points[index].y};
                            platform_point_to_pixel_i(platform,&p);
                            return p;
                        };
                        if (!bit_touch_old) {
                            platform->pen_start = position(0);
                            platform->pen_pressed = true;
                        }
                        platform->pen_point = position(tablet.count-1);
                    }
                    if (!bit_touch) platform->pen_zoom_hold = false;
                    else if (milton->current_mode == MiltonMode::DRAG_ZOOM
                             || (platform->is_space_down && (keymod & SDL_KMOD_CTRL)))
                        platform->pen_zoom_hold = true;

                    // Pen in use but not drawing. A contact that resized the brush stays inert after Ctrl+Alt is released.
                    if ( !bit_touch ) { platform->pen_scrub_hold = false; }
                    else if ( brush_scrub_pen_chord(milton) ) { platform->pen_scrub_hold = true; }
                    b32 scrub_chord = platform->pen_scrub_hold || platform->pen_zoom_hold;
                    b32 taking_pen_input = tablet.proximity
                                           && bit_touch
                                           && !( bit_upper || bit_lower )
                                           && !scrub_chord;

                    b32 pen_alt_pick = bit_touch && !bit_touch_old && (keymod & SDL_KMOD_ALT)
                                       && !scrub_chord && !hud_picker_active(milton) && current_mode_is_for_drawing(milton)
                                       && !selection_lasso_armed(milton);
                    if ( taking_pen_input ) {
                        if ( !bit_touch_old ) {
                            milton_input.flags |= MiltonInputFlags_PRIMARY_PRESS;
                            v2i press = platform->pointer;
                            if ( !ink_event && tablet.count > 0 ) {
                                press = { tablet.points[0].x, tablet.points[0].y };
                                platform_point_to_pixel_i(platform, &press);
                            }
                            gui_background_picker_press(milton->gui, press, !pen_alt_pick);
                        }
                        platform->is_pointer_down = true;
                    }
                    if ( pen_alt_pick ) {
                        milton_input.mode_to_set = MiltonMode::EYEDROPPER;
                        if ( !ink_event && tablet.count > 0 ) {
                            v2i p = { tablet.points[tablet.count-1].x, tablet.points[tablet.count-1].y };
                            platform_point_to_pixel_i(platform, &p);
                            platform->pointer = p;
                        }
                    } else if ( milton->current_mode != MiltonMode::EYEDROPPER ) {
                        // Ink release can still carry in-contact samples from before lift-off.
                        bool append_packets = taking_pen_input ||
                            (ink_event && !bit_touch && bit_touch_old && platform->is_pointer_down && !scrub_chord);
                        for ( int pi = 0; append_packets && pi < tablet.count; ++pi ) {
                            v2l point = { tablet.points[pi].x, tablet.points[pi].y };

                            platform_point_to_pixel(platform, &point);

                            if ( point.x >= 0 && point.y >= 0 ) {
                                if ( platform->num_point_results < MAX_INPUT_BUFFER_ELEMS ) {
                                    int index = platform->num_point_results++;
                                    if (native_pen) {
                                        native_point = index;
                                        native_time = event.common.timestamp;
                                    }
                                    milton_input.points[index] = point;
                                    milton_input.tilt_angles[index] = tablet.points[pi].tilt_degrees;
                                    milton_input.tilt_valid[index] = tablet.points[pi].has_tilt;
                                }
                                if ( platform->num_pressure_results < MAX_INPUT_BUFFER_ELEMS ) {
                                    milton_input.pressures[platform->num_pressure_results++] = tablet.points[pi].pressure;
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
                        pen_stroke_ended = ink_event || native_pen || platform->legacy_tablet;
                        milton_input.flags |= MiltonInputFlags_PRIMARY_RELEASE;
                    }


                    if ( !ink_event && tablet.count > 0 ) {
                        v2i point = { tablet.points[tablet.count-1].x, tablet.points[tablet.count-1].y };

                        platform_point_to_pixel_i(platform, &point);

                        platform->pointer = point;
                    }
                }

                if (er == EASYTAB_NEEDS_REINIT) {
                    platform_dialog(loc(TXT_dialog_tablet_information_changed_you_might_want_to_restart), loc(TXT_dialog_tablet_info_changed));
                }
            } break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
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

                if (   (event.button.button == SDL_BUTTON_LEFT && ( !tablet.proximity))
                     || event.button.button == SDL_BUTTON_MIDDLE
                     // Ignoring right click events for now
                     /*|| event.button.button == SDL_BUTTON_RIGHT*/ ) {

                    bool want_capture = ImGui::GetIO().WantCaptureMouse;
                    if ( event.button.button == SDL_BUTTON_LEFT ) {
                        v2i press = { (int)event.button.x, (int)event.button.y };
                        platform_point_to_pixel_i(platform, &press);
                        const bool picker_input = gui_picker_pointer_passthrough(milton->gui, press);
                        if ( brush_scrub_pen_chord(milton) && !hud_picker_active(milton)
                             && !ImGui::GetIO().WantCaptureMouse && current_mode_is_for_drawing(milton)
                             && !selection_lasso_armed(milton) ) {
                            platform->mouse_scrub_hold = true;
                            platform->is_pointer_down = false;
                            platform->pointer = { (int)event.button.x, (int)event.button.y };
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
                            if ( gui_background_picker_press(milton->gui, press, !(keymod & SDL_KMOD_ALT)) ) {
                                want_capture = false;
                            }
                        }
                        if ( picker_input ) { want_capture = false; }
                    }
                    if ( want_capture ) {
                        platform->force_next_frame = true;
                    }
                    else {
                        v2l long_point = { (int)event.button.x, (int)event.button.y };

                        platform_point_to_pixel(platform, &long_point);

                        v2i point = v2i{(int)long_point.x, (int)long_point.y};

                        if ( !platform->is_panning && point.x >= 0 && point.y > 0
                             && event.button.button == SDL_BUTTON_LEFT && (keymod & SDL_KMOD_ALT)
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
            case SDL_EVENT_MOUSE_BUTTON_UP: {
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
                         || (selection_lasso_armed(milton) && tablet.proximity
                             && tablet.down) ) {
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
            case SDL_EVENT_MOUSE_MOTION: {
                if (event.motion.windowID != platform->window_id) {
                    break;
                }
                // Some drivers also report ordinary mouse motion on tip
                // release. Only pen packets should reposition a hovering tip.
                if ( (tablet.proximity && !platform->is_middle_button_down)
                     || eyedropper_uses_tablet(milton, &milton_input) ) { break; }

                input_point = {(int)event.motion.x, (int)event.motion.y};

                platform_point_to_pixel_i(platform, &input_point);

                platform->pointer = input_point;

                // In case the wacom driver craps out, or anything goes wrong (like the event queue
                // overflowing ;)) then we default to receiving WM_MOUSEMOVE. If we catch a single
                // point, then it's fine. It will get filtered out in milton_stroke_input

                if (!tablet.proximity) {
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
            case SDL_EVENT_PINCH_UPDATE: {
                if (canvas_infinite_enabled(milton) && !ImGui::GetIO().WantCaptureMouse
                    && event.pinch.scale>0 && milton_set_zoom_at_point(milton,platform->pointer)
                    && canvas_normalize_zoom(milton,double(milton->view->scale)/event.pinch.scale)) {
                    milton_update_brushes(milton);
                    gpu_update_scale(milton->renderer,milton->view->scale);
                    milton->render_settings.do_full_redraw = true;
                    platform->force_next_frame = true;
                }
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: {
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
            case SDL_EVENT_KEY_DOWN: {
                if (!shortcut_handle_key(milton, platform, &event, &milton_input, false)
                    && ImGui::GetIO().BackendPlatformUserData)
                    ImGui_ImplSDL3_ProcessEvent(&event);
            } break;
            case SDL_EVENT_KEY_UP: {
                if ( event.key.windowID != platform->window_id ) {
                    break;
                }

                SDL_Keycode keycode = event.key.key;

                if ( keycode == SDLK_SPACE ) {
                    platform->is_space_down = false;
                }
                shortcut_handle_key(milton, platform, &event, &milton_input, /*is_keyup*/true);
            } break;
            case SDL_EVENT_WINDOW_MOVED:
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            case SDL_EVENT_WINDOW_MOUSE_ENTER:
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
            case SDL_EVENT_WINDOW_FOCUS_LOST: {
                if ( platform->window_id != event.window.windowID ) {
                    break;
                }
                switch ( event.type ) {
                    // Just handle every event that changes the window size.
                case SDL_EVENT_WINDOW_MOVED:
                    if ( selection_tracing_lasso(milton) ) { break; }
                    platform->num_point_results = 0;
                    platform->num_pressure_results = 0;
                    platform->is_pointer_down = false;
                    platform->imgui_pointer_captured = false;
                    break;
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {

                    v2i size = { event.window.data1, event.window.data2 };
                    if (event.type == SDL_EVENT_WINDOW_RESIZED) platform_point_to_pixel_i(platform, &size);

                    platform->width = size.w;
                    platform->height = size.h;


                    milton_input.flags |= MiltonInputFlags_FULL_REFRESH;
                    if (!vulkan_presenter.renderer) glViewport(0, 0, platform->width, platform->height);
                    break;
                }
                case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                    if ( event.window.windowID != platform->window_id ) {
                        break;
                    }
                    if ( milton->current_mode != MiltonMode::DRAG_BRUSH_SIZE ) {
                        platform_cursor_show();
                    }
                    break;
                    // --- A couple of events we might want to catch later...
                case SDL_EVENT_WINDOW_MOUSE_ENTER:
                    {
                    } break;
                    break;
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                    platform->force_next_frame = true;
                    break;
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    finish_held_actions(milton,platform,&milton_input,nullptr);
                    platform->pen = {};
                    ImGui::GetIO().ClearInputKeys();
                    ImGui::GetIO().ClearInputMouse();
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
                    platform->pen_zoom_hold = platform->pen_scrub_hold = platform->pen_pressed = false;
                    platform->is_panning = false;
                    platform->force_next_frame = true;
                    tablet = {};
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
        if ( platform->should_quit || pen_stroke_ended ) {
            // An early return must not leave a poll boundary ahead of the next frame.
            SDL_FlushEvent(SDL_EVENT_POLL_SENTINEL);
            break;
        }
    }  // ---- End of SDL event loop

    if ( pointer_up ) {
        if ( !platform->is_panning && (platform->is_pointer_down || platform->imgui_pointer_captured) ) {
            milton_input.flags |= MiltonInputFlags_END_STROKE;
        }
        platform->is_pointer_down = false;

        if ( (!pen_stroke_ended && milton->current_mode != MiltonMode::MEMBRANE && !selection_tracing_lasso(milton))
             || platform->imgui_pointer_captured ) {
            platform->num_point_results = 0;
        }
        platform->imgui_pointer_captured = false;
    }

    milton_input.ctrl_down = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    milton_input.shift_down = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
    return milton_input;
}
