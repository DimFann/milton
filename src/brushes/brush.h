#pragma once

#include <cstdint>
#include "dynamics.h"

namespace mlt {

inline float pressure_factor(float pressure, float minimum, bool enabled)
{
    if (!enabled) return 1.0f;
    const float base = minimum < 0 ? 0 : minimum > 1 ? 1 : minimum;
    return base + (1.0f - base) * pressure;
}

enum class Tip : std::uint32_t { round, rectangle, bristle };

struct Brush {
    Tip tip = Tip::round;
    std::int64_t radius = 6144;
    std::uint32_t rgba = 0x223344ff;
    float minimum_size = 0.15f;
    float aspect = 0.5f;
    bool pressure_size = true;
};

} // namespace mlt
