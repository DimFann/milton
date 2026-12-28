#pragma once

struct CanvasState;
struct Stroke;

#include "brushes/speckle.h"
using mlt::Speckle;
using mlt::SpeckleMap;
using mlt::DEFAULT_BRISTLES;
using mlt::MAX_BRISTLES;

bool speckle_map_valid(const SpeckleMap& map);
bool speckle_map_equal(const SpeckleMap& a, const SpeckleMap& b);
bool speckle_map_load(const PATH_CHAR* path, SpeckleMap* map);
const SpeckleMap* canvas_speckle_map(CanvasState* canvas, const SpeckleMap& map);
bool bristle_point_fits(v2l point, i64 radius);
bool bristle_strand(const Stroke& path, const Speckle& tip, v2l* points, f32* angles, Stroke* strand);
