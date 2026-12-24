#pragma once

#include "brushes/sampler.h"
#include "input/sdl3_pen.h"

namespace mlt {

// Render into the caller's current target. The caller owns clearing and presentation.
class SDLCanvas {
public:
    using Paint = bool (*)(SDL_Renderer*, const Viewport&, const Stroke&);
    Paint custom = nullptr;

    bool draw(SDL_Renderer* renderer, const Viewport& viewport, const Document& doc) const
    {
        return doc.visit([&](const Stroke& stroke) {
            if (custom) return custom(renderer, viewport, stroke);
            const auto rgba = stroke.brush.rgba;
            SDL_FColor color{float(rgba >> 24) / 255, float((rgba >> 16) & 255) / 255,
                             float((rgba >> 8) & 255) / 255, float(rgba & 255) / 255};
            int width, height;
            if (!SDL_GetCurrentRenderOutputSize(renderer, &width, &height)) return false;
            return sample_stroke(stroke, viewport, width, height, [&](const Dab& d) {
                return dab(renderer, stroke.brush, color, d);
            });
        });
    }

private:
    static bool dab(SDL_Renderer* renderer, Brush brush, SDL_FColor color,
                    const Dab& d)
    {
        const float c = std::cos(d.angle), s = std::sin(d.angle);
        const float x = d.x, y = d.y, radius = d.radius;
        const bool rect = d.tip == Tip::rectangle;
        const int sides = rect ? 4 : 32;
        SDL_Vertex vertices[34] = {};
        int indices[96];
        vertices[0] = {{x,y}, color, {}};
        for (int i = 0; i < sides; ++i) {
            const float t = 6.283185307f * i / sides;
            float u = rect ? (i == 0 || i == 3 ? -radius : radius) : radius*std::cos(t);
            float v = rect ? (i < 2 ? -radius : radius)*brush.aspect : radius*std::sin(t);
            vertices[i+1] = {{x + u*c - v*s, y + u*s + v*c}, color, {}};
            indices[3*i] = 0;
            indices[3*i+1] = i+1;
            indices[3*i+2] = 1 + (i+1)%sides;
        }
        return SDL_RenderGeometry(renderer, nullptr, vertices, sides+1, indices, 3*sides);
    }
};

} // namespace mlt
