//  MIT License
//
//  Copyright (c) 2025 Ronald van Wijnen
//
//  Permission is hereby granted, free of charge, to any person obtaining a
//  copy of this software and associated documentation files (the "Software"),
//  to deal in the Software without restriction, including without limitation
//  the rights to use, copy, modify, merge, publish, distribute, sublicense,
//  and/or sell copies of the Software, and to permit persons to whom the
//  Software is furnished to do so, subject to the following conditions:
//
//  The above copyright notice and this permission notice shall be included in
//  all copies or substantial portions of the Software.
//
//  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//  DEALINGS IN THE SOFTWARE.

// RGB reflectance bases and D65 color matching weights reduced to seven bands
// from Spectral.js 3.0.0 (https://github.com/rvanwijnen/spectral.js).

#pragma once

#include "brushes/dynamics.h"

namespace mlt::pigment {

// CPU implementation of the seven-band pigment model used by Milton's blur shader.
struct Spectrum {
    float ks[7]{}, correction[3]{}, weight = 0, alpha = 0;
};

inline constexpr float basis[][7] = {
    {1.00111566f, 1.00080133f, 1.00010612f, 0.99975659f, 0.99981523f, 1.00019368f, 1.00047910f},
    {0.97435891f, 0.98677549f, 0.99512042f, 0.99538614f, 0.98140843f, 0.41280016f, 0.02302742f},
    {0.98928574f, 0.94022045f, 0.18731658f, 0.02352284f, 0.04734548f, 0.61619429f, 0.95906337f},
    {0.02383300f, 0.09257170f, 0.76918202f, 0.96809978f, 0.98516522f, 0.98637885f, 0.98514715f},
    {0.02731433f, 0.01371285f, 0.00488888f, 0.00457184f, 0.01837766f, 0.58744050f, 0.97727316f},
    {0.01097857f, 0.06103436f, 0.81336220f, 0.97618892f, 0.95209039f, 0.38424219f, 0.04149828f},
    {0.97667715f, 0.90870057f, 0.23040641f, 0.03158568f, 0.01481157f, 0.01382181f, 0.01525908f},
};

inline constexpr float match[][7] = {
    {0.05316852f, -0.03173027f, -0.19375722f, -0.22721152f, 0.11630960f, 0.74974683f, 0.53298905f},
    {-0.05027331f, -0.00524279f, 0.19836142f, 0.42401309f, 0.36002685f, 0.11389109f, -0.04053190f},
    {0.39310801f, 0.64453605f, 0.07604302f, -0.03375709f, -0.04601606f, -0.02917273f, -0.00573430f},
};

inline Spectrum encode(const float* rgb, float alpha)
{
    Spectrum result;
    result.alpha = alpha;
    if (alpha <= 0) return result;
    auto linear = [](float x) { return x <= 0.04045f ? x/12.92f : std::pow((x+0.055f)/1.055f, 2.4f); };
    float r = linear(rgb[0]), g = linear(rgb[1]), b = linear(rgb[2]);
    const float white = std::fmin(r, std::fmin(g,b));
    result.weight = alpha*std::sqrt(std::fmax(0.025f, 0.2126f*r + 0.7152f*g + 0.0722f*b));
    const float parts[] = {white, std::fmin(g,b)-white, std::fmin(r,b)-white, std::fmin(r,g)-white,
        unit(r-std::fmax(g,b)), unit(g-std::fmax(r,b)), unit(b-std::fmax(r,g))};
    float residual[] = {r,g,b};
    for (int i=0; i<7; ++i) {
        float value = 0;
        for (int j=0; j<7; ++j) value += parts[j]*basis[j][i];
        value = 0.005f + 0.995f*unit(value);
        result.ks[i] = result.weight*(1-value)*(1-value)/(2*value);
        for (int j=0; j<3; ++j) residual[j] -= value*match[j][i];
    }
    for (int j=0; j<3; ++j) result.correction[j] = result.weight*residual[j];
    return result;
}

inline void accumulate(Spectrum& a, const Spectrum& b, float k)
{
    for (int i=0; i<7; ++i) a.ks[i] += b.ks[i]*k;
    for (int j=0; j<3; ++j) a.correction[j] += b.correction[j]*k;
    a.weight += b.weight*k;
    a.alpha += b.alpha*k;
}

inline void decode(const Spectrum& p, float* rgb)
{
    if (p.weight <= 0.000001f) { rgb[0] = rgb[1] = rgb[2] = 0; return; }
    for (int j=0; j<3; ++j) rgb[j] = p.correction[j]/p.weight;
    for (int i=0; i<7; ++i) {
        float k = std::fmax(0.f,p.ks[i])/p.weight;
        float value = 1/(1+k+std::sqrt(k*(k+2)));
        for (int j=0; j<3; ++j) rgb[j] += value*match[j][i];
    }
    for (int j=0; j<3; ++j) {
        float x = unit(rgb[j]);
        rgb[j] = x <= 0.0031308f ? 12.92f*x : 1.055f*std::pow(x,1/2.4f)-0.055f;
    }
}

} // namespace mlt::pigment
