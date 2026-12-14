#pragma once

struct CanvasState;
struct Stroke;

// Coordinates and radii are thousandths of the master brush radius.
struct Speckle
{
    i32 x, y, radius;
    i32 minor, angle; // Zero minor means a circle; clockwise angle in degrees.
    f32 radians() const { return angle * (3.14159265f / 180.0f); }
};

static constexpr i32 MAX_BRISTLES = 64;
struct SpeckleMap
{
    i32 count;
    Speckle tips[MAX_BRISTLES];
};

static constexpr SpeckleMap DEFAULT_BRISTLES = {4, {
    {-540, -530, 170}, {470, -200, 115}, {-190, 180, 135}, {290, 590, 190}
}};

bool speckle_map_valid(const SpeckleMap& map);
bool speckle_map_equal(const SpeckleMap& a, const SpeckleMap& b);
bool speckle_map_load(const PATH_CHAR* path, SpeckleMap* map);
const SpeckleMap* canvas_speckle_map(CanvasState* canvas, const SpeckleMap& map);
bool bristle_point_fits(v2l point, i64 radius);
bool bristle_strand(const Stroke& path, const Speckle& tip, v2l* points, f32* angles, Stroke* strand);
