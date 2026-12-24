#include "localization.h"

static Language active_language;
static const char* messages[TXT_Count][2];
static char command_labels[TXT_Count][256];
static char window_titles[TXT_Count][256];

void init_localization()
{
    static_assert(TXT_Count - TXT_Action_FIRST == Action_COUNT - Action_FIRST, "Action catalog mismatch");
#define ENTRY(id, en, es) messages[id][0] = en; messages[id][1] = es;
#include "messages.inl"
#undef ENTRY
}

Language current_language() { return active_language; }

void set_language(Language language, bool save)
{
    active_language = language;
    memset(command_labels, 0, sizeof(command_labels));
    if (!save) return;
    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("language.txt");
    platform_fname_at_config(path, MAX_PATH);
    if (FILE* file = platform_fopen(path, TO_PATH_STR("wb"))) {
        fputs(language == Language::Spanish ? "es" : "en", file);
        fclose(file);
    }
}

void load_language()
{
    PATH_CHAR path[MAX_PATH] = TO_PATH_STR("language.txt");
    platform_fname_at_config(path, MAX_PATH);
    char code[4] = {};
    if (FILE* file = platform_fopen(path, TO_PATH_STR("rb"))) {
        if (fread(code, 1, 3, file) != 2) code[0] = 0;
        fclose(file);
    }
    set_language(strcmp(code, "es") == 0 ? Language::Spanish : Language::English, false);
}

static const char* translated(Texts id)
{
    if ((unsigned)id >= TXT_Count) return "?";
    const char* text = messages[id][(int)active_language];
    return text ? text : (messages[id][0] ? messages[id][0] : "?");
}

char* loc(Texts id)
{
    if ((unsigned)id < TXT_Count && command_labels[id][0]) return command_labels[id];
    return const_cast<char*>(translated(id));
}

const char* loc_window(Texts id)
{
    snprintf(window_titles[id], sizeof(window_titles[id]), "%s###window_%d", translated(id), (int)id);
    return window_titles[id];
}

void localization_bindings(const MiltonBindings* bindings)
{
    auto hint = [&](Texts id, BindableAction action) {
        const Binding* binding = &bindings->bindings[action];
        command_labels[id][0] = 0;
        if (binding->bound_key == Binding::UNBOUND) return;
        char key[64];
        hotkey_label(binding, key, sizeof(key));
        snprintf(command_labels[id], sizeof(command_labels[id]), "%s - [%s]", translated(id), key);
    };
    hint(TXT_export_to_image_DOTS, Action_EXPORT);
    hint(TXT_quit, Action_QUIT);
    hint(TXT_toggle_gui_visibility, Action_TOGGLE_GUI);
    hint(TXT_brush, Action_MODE_PEN);
    hint(TXT_eraser, Action_MODE_ERASER);
    hint(TXT_undo, Action_UNDO);
    hint(TXT_redo, Action_REDO);
    hint(TXT_zoom_in, Action_ZOOM_IN);
    hint(TXT_zoom_out, Action_ZOOM_OUT);
    hint(TXT_decrease_brush_size, Action_DECREASE_BRUSH_SIZE);
    hint(TXT_increase_brush_size, Action_INCREASE_BRUSH_SIZE);
    hint(TXT_eye_dropper, Action_MODE_EYEDROPPER);
    hint(TXT_switch_to_brush, Action_MODE_PEN);
    hint(TXT_switch_to_primitive_line, Action_MODE_PRIMITIVE_LINE);
    hint(TXT_switch_to_primitive_rectangle, Action_MODE_PRIMITIVE_RECTANGLE);
    hint(TXT_switch_to_primitive_grid, Action_MODE_PRIMITIVE_GRID);
    hint(TXT_switch_to_eraser, Action_MODE_ERASER);
    hint(TXT_peek_out, Action_PEEK_OUT);
    hint(TXT_ui_save_milton_canvas, Action_SAVE);
    for (Texts id : {TXT_move_canvas, TXT_stop_moving_canvas}) {
        snprintf(command_labels[id], sizeof(command_labels[id]), "%s - [%s]", translated(id),
                 active_language == Language::Spanish ? "Espacio" : "Space");
    }
}
