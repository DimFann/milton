#pragma once

#include <vector>
#include "platform.h"
#include "bitmap_tip.h"
#include "speckle.h"

struct BrushPreset
{
    char name[32];
    i32  kind;  // BrushEnum_PEN or BrushEnum_ERASER
    i32  size;
    f32  alpha;
    f32  hardness;
    f32  pressure_opacity_min;
    i32  shape;
    i32  pressure_size;
    f32  pressure_size_min;
    f32  shape_aspect;
    f32  shape_angle;
    i32  pressure_opacity;
    i32  relative_to_canvas;
    i32  tilt_angle;
};

static constexpr size_t MAX_BRUSH_PRESETS = 64;

struct BrushPattern
{
    char name[128];
    u32 width;
    u32 height;
    std::vector<u8> coverage;
    u32 serial;  // Runtime identity for the cursor texture cache.
};

struct NamedBrushPreset : BrushPreset
{
    SpeckleMap bristles = DEFAULT_BRISTLES;
    bool bristle_overlap = false;
    i32 bitmap_pattern = 0;
    f32 bitmap_spacing = BITMAP_SPACING_DEFAULT;
    f32 corner_radius = 0.0f;
};

struct NamedSpeckleMap
{
    char name[128];
    SpeckleMap map;
};

struct BrushLibrary
{
    std::vector<NamedSpeckleMap> user_maps;
    SpeckleMap bristles = DEFAULT_BRISTLES;
    bool bristle_overlap = false;
    std::vector<NamedBrushPreset> presets;
    // Indexed by pen and eraser. Zero means Round/Rectangle, -1 means Bitmap without a pattern.
    // Positive values are one-based indices into patterns.
    i32 bitmap_patterns[2] = {};
    f32 bitmap_spacing[2] = {BITMAP_SPACING_DEFAULT, BITMAP_SPACING_DEFAULT};
    std::vector<BrushPattern> patterns;
    bool writable = true;
};

BrushLibrary brush_library_load();
BrushLibrary& user_brush_library();
bool brush_library_save(const BrushLibrary& library);
const std::vector<NamedSpeckleMap>& app_speckle_maps();
int brush_library_add_map(BrushLibrary* library, const NamedSpeckleMap& entry);
bool brush_library_import_map(const PATH_CHAR* path, NamedSpeckleMap* entry);
bool brush_pattern_load_png(const PATH_CHAR* path, BrushPattern* pattern);
bool brush_library_add_pattern(BrushLibrary* library, BrushPattern pattern);
bool brush_library_remove_pattern(BrushLibrary* library, i32 pattern);
