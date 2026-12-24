#pragma once

#include <vector>
#include "platform.h"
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

struct NamedBrushPreset : BrushPreset
{
    SpeckleMap bristles = DEFAULT_BRISTLES;
    bool bristle_overlap = false;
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
    bool writable = true;
};

BrushLibrary brush_library_load();
BrushLibrary& user_brush_library();
bool brush_library_save(const BrushLibrary& library);
const std::vector<NamedSpeckleMap>& app_speckle_maps();
int brush_library_add_map(BrushLibrary* library, const NamedSpeckleMap& entry);
bool brush_library_import_map(const PATH_CHAR* path, NamedSpeckleMap* entry);
