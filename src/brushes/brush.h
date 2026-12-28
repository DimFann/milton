#pragma once

#include <cstdint>
#include "dynamics.h"
#include "speckle.h"
#include <memory>

namespace mlt {

inline float pressure_factor(float pressure, float minimum, bool enabled)
{
    if (!enabled) return 1.0f;
    const float base = minimum < 0 ? 0 : minimum > 1 ? 1 : minimum;
    return base + (1.0f - base) * pressure;
}

enum class Tip : std::uint32_t { round, rectangle, bristle, speckle };

enum class PaintMode : std::uint32_t { paint, erase, cut, blur, spectral_blur, fill, smooth_opacity };

struct Brush {
    Tip tip = Tip::round;
    std::int64_t radius = 6144;
    std::uint32_t rgba = 0x223344ff;
    float minimum_size = 0.15f;
    float aspect = 0.5f;
    bool pressure_size = true;
    PaintMode mode = PaintMode::paint;
    float hardness = 1;
    float minimum_opacity = 1;
    float corner = 0;
    bool preserve_opacity = false;

    std::shared_ptr<const SpeckleMap> bristles;

    // Continuous pressure path with one independent coverage field per tip.
    bool continuous = false;
    bool isolated = false;

    bool valid() const
    {
        return (!bristles || (tip == Tip::bristle && valid_speckles(*bristles)))
            && radius > 0 && tip <= Tip::speckle && mode <= PaintMode::smooth_opacity
            && minimum_size >= 0 && minimum_size <= 1 && aspect > 0 && aspect <= 1
            && hardness >= 0 && hardness <= 1 && minimum_opacity >= 0
            && minimum_opacity <= 1 && corner >= 0 && corner <= 1;
    }
};

} // namespace mlt
