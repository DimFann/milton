// Portions from upstream src/persist.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

platform_settings_load(PlatformSettings* prefs)
{
    b32 loaded = false;
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("platform_settings.bin");
    platform_fname_at_config(fname, MAX_PATH);

    milton_log("Prefs file: %s\n", fname);

    *prefs = {};

    if ( FILE* fd = platform_fopen(fname, TO_PATH_STR("rb")) ) {
        if ( !ferror(fd) ) {
            u16 prefs_size = 0;
            fread(&prefs_size, sizeof(u16), 1, fd);

            if (prefs_size <= sizeof(*prefs)) {
                loaded = fread(prefs, prefs_size, 1, fd);
                if ( prefs->layout_version != 3 ) {
                    prefs->brush_window_left = prefs->brush_window_top = 0;
                    prefs->brush_window_width = prefs->brush_window_height = 0;
                    prefs->layer_window_left = prefs->layer_window_top = 0;
                    prefs->layer_window_width = prefs->layer_window_height = 0;
                    prefs->layout_version = 3;
                }
            }
        }
        else {
            milton_log("Error writing to prefs file...\n");
        }
        fclose(fd);
    }
    else {
        milton_log("Could not open file for writing prefs\n");
    }

    return loaded;
}

void
platform_settings_save(PlatformSettings* prefs)
{
    PATH_CHAR fname[MAX_PATH] = TO_PATH_STR("platform_settings.bin");
    platform_fname_at_config(fname, MAX_PATH);
    FILE* fd = platform_fopen(fname, TO_PATH_STR("wb"));
    if ( fd && !ferror(fd) ) {
        prefs->layout_version = 3;
        u16 prefs_size = sizeof(PlatformSettings);
        fwrite(&prefs_size, sizeof(u16), 1, fd);
        fwrite(prefs, sizeof(*prefs), 1, fd);
        fclose(fd);
    }
    else {
        milton_log("Could not open file for writing prefs :(\n");
    }
}

static bool
read_milton_settings(MiltonSettings* settings, FILE* fd)
{
    u16 struct_size = 0;
    if ( fread(&struct_size, sizeof(struct_size), 1, fd) != 1 ) { return false; }

    // New press actions occupy the old sentinel and release slots.
    const long start = ftell(fd);
    constexpr long liquefy_slot = offsetof(MiltonSettings, bindings) + Action_MODE_LIQUEFY * sizeof(Binding);
    Binding liquefy_entry = {}, invert_entry = {}, previous_entry = {};
    if ( start < 0 || struct_size < liquefy_slot + 3 * sizeof(Binding)
         || fseek(fd, liquefy_slot, SEEK_CUR) != 0 || fread(&liquefy_entry, sizeof(liquefy_entry), 1, fd) != 1
         || fread(&invert_entry, sizeof(invert_entry), 1, fd) != 1
         || fread(&previous_entry, sizeof(previous_entry), 1, fd) != 1
         || fseek(fd, start, SEEK_SET) != 0 ) { return false; }
    const bool pre_liquefy = liquefy_entry.action != Action_MODE_LIQUEFY || liquefy_entry.on_release;
    const bool pre_invert = pre_liquefy || invert_entry.action != Action_SELECT_INVERT || invert_entry.on_release;
    const bool pre_animation = pre_invert || previous_entry.action != Action_ANIMATION_PREVIOUS || previous_entry.on_release;
    const int trailing_missing = (int)pre_liquefy + (int)pre_invert + (pre_animation ? 3 : 0);
    const size_t comparable_size = struct_size + trailing_missing * sizeof(Binding);

    // Express the cutoffs in the file layouts before the trailing press actions were added.
    constexpr size_t pre_fill_max_size = offsetof(MiltonSettings, fill_opacity) - 2 * sizeof(Binding);
    constexpr size_t pre_blur_max_size = offsetof(MiltonSettings, navigation_cache_mb) - 3 * sizeof(Binding);
    constexpr size_t legacy_max_size = pre_blur_max_size - sizeof(Binding);
    constexpr size_t pre_contextual_max_size = offsetof(MiltonSettings, perspective_upward_bias) - 2 * sizeof(Binding);
    constexpr size_t pre_membrane_max_size = offsetof(MiltonSettings, high_precision_canvas) - sizeof(Binding);
    constexpr size_t bindings_end = offsetof(MiltonSettings, pressure_smoothing);
    int missing = comparable_size < legacy_max_size ? 3
                : comparable_size < pre_blur_max_size ? 2
                : comparable_size < pre_fill_max_size ? 1 : 0;
    if ( comparable_size <= pre_contextual_max_size ) {
        missing += 2;  // Contextual blur toggle and Membrane.
    } else if ( comparable_size <= pre_membrane_max_size ) {
        // Older full settings and newer settings missing optional tail fields can
        // overlap in size. The previous layout has its action sentinel in this slot.
        constexpr long slot = offsetof(MiltonSettings, bindings) + Action_MODE_MEMBRANE * sizeof(Binding);
        Binding entry = {};
        if ( start < 0 || fseek(fd, slot, SEEK_CUR) != 0 || fread(&entry, sizeof(entry), 1, fd) != 1
             || fseek(fd, start, SEEK_SET) != 0 ) { return false; }
        if ( entry.action != Action_MODE_MEMBRANE ) { ++missing; }
    }
    missing += trailing_missing;
    const BindableAction first_new = (BindableAction)(Action_COUNT - missing);
    const size_t new_binding_offset = offsetof(MiltonSettings, bindings) + first_new * sizeof(Binding);
    if ( struct_size < bindings_end - missing * sizeof(Binding) ) { return false; }
    if ( struct_size + missing * sizeof(Binding) > sizeof(MiltonSettings) ) {
        milton_log("Rejecting settings larger than the supported layout.\n");
        return false;
    }

    MiltonSettings loaded = *settings;
    loaded.blur_smoothing_unbound_migrated = 0; // Older files lack this trailing flag.
    if ( missing ) {
        // Press actions are inserted before the sentinel and release bindings.
        auto* bytes = reinterpret_cast<u8*>(&loaded);
        if ( fread(bytes, 1, new_binding_offset, fd) != new_binding_offset ||
             fread(bytes + new_binding_offset + missing * sizeof(Binding), 1, struct_size - new_binding_offset, fd)
                 != struct_size - new_binding_offset ) {
            return false;
        }
        for ( int i = ActionRelease_PEEK_OUT; i < Action_COUNT_WITH_RELEASE; ++i ) {
            Binding& release = loaded.bindings.bindings[i];
            if ( release.action == i - missing ) { release.action = (BindableAction)i; }
        }

        for ( int action = first_new; action < Action_COUNT; ++action ) {
            if (action >= Action_ANIMATION_PREVIOUS && action <= Action_ANIMATION_PLAY) {
                MiltonBindings defaults{};
                set_default_bindings(&defaults);
                Binding b = defaults.bindings[action];
                bool taken = loaded.rotate_key == b.bound_key || loaded.rotate_alt_key == b.bound_key;
                for (int i=Action_FIRST; i<action; ++i) {
                    const auto& existing = loaded.bindings.bindings[i];
                    taken |= existing.modifiers == Modifier_NONE && existing.bound_key == b.bound_key;
                }
                if (taken) b.bound_key = Binding::UNBOUND;
                loaded.bindings.bindings[action] = b;
                continue;
            }
            if ( action == Action_MODE_MEMBRANE ) {
                Binding& menu = loaded.bindings.bindings[Action_TOGGLE_MENU];
                if ( menu.bound_key == 'm' && menu.modifiers == Modifier_NONE ) { menu.bound_key = Binding::UNBOUND; }
                bool in_use = loaded.rotate_key == 'm';
                for ( int i = Action_FIRST; i < Action_MODE_MEMBRANE; ++i ) {
                    const Binding& existing = loaded.bindings.bindings[i];
                    in_use |= existing.bound_key == 'm' && existing.modifiers == Modifier_NONE;
                }
                binding(&loaded.bindings, Modifier_NONE, in_use ? (i8)Binding::UNBOUND : 'm', Action_MODE_MEMBRANE);
                continue;
            }
            if ( action == Action_TOGGLE_BLUR_OPACITY_SMOOTHING ) {
                binding(&loaded.bindings, Modifier_NONE, Binding::UNBOUND,
                        Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
                continue;
            }
            if ( action == Action_TOGGLE_PRESERVE_OPACITY ) {
                loaded.bindings.bindings[action] = {};  // Assigned below.
                continue;
            }
            i8 key = action == Action_SELECT_INVERT ? 'i' : action == Action_MODE_LIQUEFY ? 'q' : 'f';
            if ( action == Action_MODE_FILL ) {
                // Fill always gets Shift+F; an older action on that chord loses it.
                for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
                    Binding& existing = loaded.bindings.bindings[i];
                    if ( i != Action_MODE_FILL && existing.bound_key == key && existing.modifiers == Modifier_SHIFT ) {
                        existing.bound_key = Binding::UNBOUND;
                    }
                }
                binding(&loaded.bindings, Modifier_SHIFT, key, Action_MODE_FILL);
                continue;
            }
            ModifierFlags mods = action == Action_SELECT_INVERT ? Modifier_CTRL : Modifier_NONE;
            bool in_use = mods == Modifier_NONE && loaded.rotate_key == key;
            for ( int i = Action_FIRST; i < action; ++i ) {
                const Binding& existing = loaded.bindings.bindings[i];
                in_use |= existing.bound_key == key && existing.modifiers == mods;
            }
            binding(&loaded.bindings, mods, in_use ? (i8)Binding::UNBOUND : key, (BindableAction)action);
        }
    } else {
        size_t n = min((size_t)struct_size, sizeof(loaded));
        if ( fread(&loaded, 1, n, fd) != n ) { return false; }
    }
    if ( struct_size + missing * sizeof(Binding)
         <= offsetof(MiltonSettings, perspective_upward_bias) ) {
        loaded.perspective_upward_bias = 0.5f;
        loaded.perspective_snap_sample_index = 1;
    }
    // Settings saved while Preserve opacity was retired left its slot cleared; restore A when free.
    if ( loaded.bindings.bindings[Action_TOGGLE_PRESERVE_OPACITY].action != Action_TOGGLE_PRESERVE_OPACITY ) {
        bool in_use = loaded.rotate_key == 'a';
        for ( int i = Action_FIRST; i < Action_COUNT; ++i ) {
            const Binding& existing = loaded.bindings.bindings[i];
            in_use |= i != Action_TOGGLE_PRESERVE_OPACITY
                   && i != Action_TOGGLE_BLUR_OPACITY_SMOOTHING
                   && existing.bound_key == 'a' && existing.modifiers == Modifier_NONE;
        }
        binding(&loaded.bindings, Modifier_NONE, in_use ? (i8)Binding::UNBOUND : 'a', Action_TOGGLE_PRESERVE_OPACITY);
    }
    const Binding& smoothing = loaded.bindings.bindings[Action_TOGGLE_BLUR_OPACITY_SMOOTHING];
    if ( smoothing.action != Action_TOGGLE_BLUR_OPACITY_SMOOTHING
         || (!loaded.blur_smoothing_unbound_migrated && smoothing.bound_key == 'a'
             && smoothing.modifiers == Modifier_NONE) ) {
        binding(&loaded.bindings, Modifier_NONE, Binding::UNBOUND, Action_TOGGLE_BLUR_OPACITY_SMOOTHING);
    }
    loaded.blur_smoothing_unbound_migrated = 1;
    int valid_binding_actions = 0;
    for ( int action = Action_FIRST; action < Action_COUNT; ++action ) {
        valid_binding_actions +=
            loaded.bindings.bindings[action].action == (BindableAction)action;
    }
    if ( valid_binding_actions < Action_COUNT - Action_FIRST - 4 ) {
        milton_log("Rejecting settings with an invalid binding layout.\n");
        return false;
    }
    loaded.ffmpeg_path[array_count(loaded.ffmpeg_path) - 1] = 0;
    if ( !(loaded.perspective_gradient_transparency >= 0.0f
           && loaded.perspective_gradient_transparency <= 1.0f) ) {
        loaded.perspective_gradient_transparency = 0.125f;
    }
    if ( !(loaded.perspective_upward_bias >= 0.0f
           && loaded.perspective_upward_bias <= 1.0f) ) {
        loaded.perspective_upward_bias = 0.5f;
    }
    loaded.perspective_snap_sample_index =
        clamp(loaded.perspective_snap_sample_index, 0, 3);
    loaded.reserved_brush_byte = 0;
    if ( struct_size + missing * sizeof(Binding) <= offsetof(MiltonSettings, liquefy_fast_preview) ) {
        loaded.liquefy_fast_preview = 1;
    }
    if ( struct_size + missing * sizeof(Binding) <= offsetof(MiltonSettings, rotate_alt_key) ) {
        // Keep existing custom shortcuts when adding the alternate rotation key.
        bool r_in_use = loaded.rotate_key == 'r';
        for ( int action = Action_FIRST; action < Action_COUNT; ++action ) {
            if ( action == Action_MODE_PRIMITIVE_RECTANGLE && !loaded.unbound_prims_migrated ) { continue; }
            const Binding& existing = loaded.bindings.bindings[action];
            r_in_use |= existing.modifiers == Modifier_NONE && existing.bound_key == 'r';
        }
        loaded.rotate_alt_key = r_in_use ? 0 : 'r';
    }
    if ( struct_size + missing * sizeof(Binding) <= offsetof(MiltonSettings, custom_background_color) ) {
        // Older settings always stored a color. White was the built-in default.
        loaded.custom_background_color = loaded.background_color != v3f{1, 1, 1};
    }
    loaded.tilt_smoothing_percent = min(loaded.tilt_smoothing_percent, (u8)100);
    const i32 preview = loaded.brush_preview_size;
    if ( preview != 0 && preview != BRUSH_PREVIEW_FIT && preview != 48 && preview != 64 ) {
        loaded.brush_preview_size = 48;
    }
    if (loaded.infinite_zoom_policy>ZoomBounded) loaded.infinite_zoom_policy=ZoomAskExisting;
    if (struct_size + missing * sizeof(Binding) <= offsetof(MiltonSettings,space_tap_playback)) {
        loaded.space_tap_playback = 1;
        loaded.space_tap_ms = 250;
    }
    if (loaded.space_tap_ms < 1 || loaded.space_tap_ms > 1000) loaded.space_tap_ms = 250;
    *settings = loaded;
    return true;
}

b32
milton_settings_load(MiltonSettings* settings)
{
    PATH_CHAR settings_fname[MAX_PATH] = TO_PATH_STR("user_settings.bin"); {
        platform_fname_at_config(settings_fname, MAX_PATH);
    }

    b32 ok = false;
    auto* fd = platform_fopen(settings_fname, TO_PATH_STR("rb"));
    if ( fd ) {
        ok = read_milton_settings(settings, fd);
        fclose(fd);
        if ( !ok ) {
            PATH_CHAR backup[MAX_PATH] = TO_PATH_STR("user_settings.invalid.bin");
            platform_fname_at_config(backup, MAX_PATH);
            if ( !platform_move_file(settings_fname, backup) ) {
                milton_die_gracefully(loc(TXT_fatal_settings_backup));
            }
            platform_dialog(loc(TXT_settings_invalid), loc(TXT_settings_recovery));
        }
    } else if ( errno != ENOENT ) {
        milton_die_gracefully(loc(TXT_fatal_settings_open));
    }
    if ( !ok ) {
        milton_log("Warning: Failed to read settings file\n");
    }

    return ok;
}

void milton_settings_save(MiltonSettings* settings)
{
    PATH_CHAR settings_fname[MAX_PATH] = TO_PATH_STR("user_settings.bin"); {
        platform_fname_at_config(settings_fname, MAX_PATH);
    }

    b32 ok = false;
    PATH_CHAR temporary_fname[MAX_PATH] = TO_PATH_STR("user_settings.tmp.bin");
    platform_fname_at_config(temporary_fname, MAX_PATH);
    auto* fd = platform_fopen(temporary_fname, TO_PATH_STR("wb"));
    if ( fd ) {
        mlt_assert( sizeof(*settings) < 1<<16 );
        u16 sz = sizeof(*settings);
        if ( fwrite(&sz, sizeof(sz), 1, fd) ) {
            if ( fwrite(settings, sizeof(*settings), 1, fd) ) {
                ok = true;
            }
        }
        if ( fclose(fd) != 0 ) { ok = false; }
        if ( ok ) { ok = platform_move_file(temporary_fname, settings_fname); }
    }
    if ( !ok ) {
        milton_log("Warning: could not correctly save settings file\n");
        platform_dialog(loc(TXT_dialog_could_not_save_user_settings_the_previous_settings), loc(TXT_dialog_settings_save_error));
    }
}
