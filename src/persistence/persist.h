// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once

#include "platform.h"

struct Milton;
struct MiltonSettings;

// MLT versions describe bytes on disk, independently of application releases.
static constexpr u32 MLT_VERSION_TILT = 13;
// Standalone older drawings can still be read. Compact and animation wrappers
// require at least the per-stroke angle count introduced with tilt.
static constexpr u32 MLT_MIN_BASE_VERSION = MLT_VERSION_TILT;
static constexpr u32 MLT_VERSION_WIDE_BRUSH = 14;
static constexpr u32 MLT_VERSION_BITMAP_TIPS = 15;
static constexpr u32 MLT_VERSION_BITMAP_CONTROLS = 16;
static constexpr u32 MLT_VERSION_BITMAP_DRAW_SCALE = 17;
static constexpr u32 MLT_VERSION_ROUNDED_RECT = 18;
static constexpr u32 MLT_VERSION_SPECKLE_MAPS = 19;
static constexpr u32 MLT_VERSION_MERGE_PROGRAM = 20;
static constexpr u32 MLT_VERSION_FRAMES = 21;
static constexpr u32 MLT_VERSION_COMPACT = 22;
static constexpr u32 MLT_VERSION_ANIMATION = 23;
static constexpr u32 MLT_RESOLUTION_LEGACY = 1;
// Deep documents use this many canvas units for each legacy unit.
static constexpr u32 MLT_RESOLUTION_DEEP = 256;

struct MiltonPersist
{
    // Persistence
    PATH_CHAR*  mlt_file_path;
    u32         mlt_binary_version;
    u32         coordinate_resolution;
    WallTime    last_save_time;
    i64         last_save_stroke_count; // This is a workaround to MoveFileEx failing occasionally, particularly
                                        // when the mlt file gets large.
                                        // Check that all the strokes are saved at quit time in case
                                        // the last MoveFileEx failed.
    float target_MB_per_sec;

    sz bytes_to_last_block;
};

PATH_CHAR* milton_get_last_canvas_fname();

// upgrade_resolution: offer (or, without confirmation, apply) the deep-zoom upgrade to legacy files.
void milton_load(Milton* milton, b32 confirm_upgrade = true, b32 upgrade_resolution = true);
u64 milton_save(Milton* milton);


b32  platform_settings_load(PlatformSettings* prefs);
void platform_settings_save(PlatformSettings* prefs);

b32 milton_settings_load(MiltonSettings* settings);
void milton_settings_save(MiltonSettings* settings);


