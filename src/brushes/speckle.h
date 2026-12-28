#pragma once
#include <cstdint>

namespace mlt {

// Coordinates and radii are thousandths of the master brush radius.
struct Speckle
{
    std::int32_t x, y, radius;
    std::int32_t minor, angle; // Zero minor means a circle; clockwise angle in degrees.
    float radians() const { return angle * (3.14159265f / 180.0f); }
};

static constexpr std::int32_t MAX_BRISTLES = 64;
struct SpeckleMap
{
    std::int32_t count;
    Speckle tips[MAX_BRISTLES];
};

static constexpr SpeckleMap DEFAULT_BRISTLES = {4, {
    {-540, -530, 170}, {470, -200, 115}, {-190, 180, 135}, {290, 590, 190}
}};

inline bool valid_speckles(const SpeckleMap& map)
{
    if ( map.count < 1 || map.count > MAX_BRISTLES ) { return false; }
    for ( std::int32_t i = 0; i < map.count; ++i ) {
        const Speckle& s = map.tips[i];
        if ( s.radius < 1 || s.radius > 1000 || s.x < -1000 || s.x > 1000 || s.y < -1000 || s.y > 1000
             || s.minor < 0 || s.minor > s.radius || (s.minor && s.minor * 20 < s.radius)
             || s.angle < -360 || s.angle > 360 || (!s.minor && s.angle)
             || s.x*s.x + s.y*s.y > (1000 - s.radius)*(1000 - s.radius) ) { return false; }
    }
    return true;
}

} // namespace mlt
