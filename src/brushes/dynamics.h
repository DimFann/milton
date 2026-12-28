#pragma once

#include <cmath>

namespace mlt {

inline float unit(float value)
{
    return value < 0 ? 0 : value > 1 ? 1 : value;
}

inline float stroke_pressure(float curved, float minimum, float smoothing, const float* previous)
{
    const float mapped = minimum + curved * (1.0f - minimum);
    return previous && smoothing < 1 ? *previous + smoothing * (mapped - *previous) : mapped;
}

// Monotone cubic interpolation avoids overshoot between successive control points.
inline constexpr int curve_capacity = 8;

inline float map_pressure(const float* px, const float* py, int n, float x)
{
    if (!px || !py || n < 2 || n > curve_capacity) return x;
    if ( x <= px[0] ) { return py[0]; }
    if ( x >= px[n-1] ) { return py[n-1]; }

    float delta[curve_capacity];
    float m[curve_capacity];
    for ( int i = 0; i < n-1; ++i ) {
        float h = px[i+1] - px[i];
        delta[i] = h > 1e-6f ? (py[i+1] - py[i]) / h : 0.0f;
    }
    m[0] = delta[0];
    m[n-1] = delta[n-2];
    for ( int i = 1; i < n-1; ++i ) {
        m[i] = (delta[i-1] * delta[i] <= 0.0f) ? 0.0f : 0.5f * (delta[i-1] + delta[i]);
    }
    for ( int i = 0; i < n-1; ++i ) {
        if ( delta[i] == 0.0f ) { m[i] = 0; m[i+1] = 0; continue; }
        float a = m[i] / delta[i];
        float b = m[i+1] / delta[i];
        float r = a*a + b*b;
        if ( r > 9.0f ) {
            float t = 3.0f / sqrtf(r);
            m[i] = t * a * delta[i];
            m[i+1] = t * b * delta[i];
        }
    }

    int k = 0;
    while ( k < n-2 && x > px[k+1] ) { ++k; }
    float h = px[k+1] - px[k];
    if (!(h > 0)) return x;
    float t = (x - px[k]) / h;
    float t2 = t*t, t3 = t2*t;
    float y = (2*t3 - 3*t2 + 1) * py[k] + (t3 - 2*t2 + t) * h * m[k]
            + (-2*t3 + 3*t2) * py[k+1] + (t3 - t2) * h * m[k+1];
    return unit(y);
}

// A symmetric tip repeats after a half turn, a directional tip after a full turn.
inline float smooth_angle(float previous, float target, float strength, bool directional = false)
{
    if ( strength <= 0 ) { return target; }
    constexpr float pi = 3.14159265f;
    const float period = directional ? 2.0f * pi : pi;
    const float delta = remainderf(target - previous, period);
    const float turn = unit((fabsf(delta) - pi / 90.0f) / (pi / 6.0f));
    const float adaptive = turn * turn * (3.0f - 2.0f * turn);
    const float slow_gain = 0.018f + 0.052f * adaptive;
    const float gain = powf(slow_gain, strength);
    return remainderf(previous + gain * delta, 2.0f * pi);
}

} // namespace mlt
