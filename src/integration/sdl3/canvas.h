#pragma once

#include "canvas/raster.h"
#include "input/sdl3_pen.h"

namespace mlt {

// Render into the caller's current target. The caller owns clearing and presentation.
class SDLCanvas {
public:
    using Paint = bool (*)(SDL_Renderer*, const Viewport&, const Stroke&);
    Paint custom = nullptr;
    // One instance per view. Release before destroying the renderer, or when
    // SDL reports a device reset. The next draw will rebuild the texture.
    void release()
    {
        texture.reset();
        owner = nullptr;
        cache = {};
        uploaded = 0;
    }

    std::size_t uploaded_pixels() const { return uploaded; }

    bool present(SDL_Renderer* renderer, const Frame& frame) const
    {
        if (!frame.source.scene || frame.width <= 0 || frame.height <= 0
            || frame.pixels.size() != std::size_t(frame.width)*frame.height*4) return false;
        auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                          frame.width, frame.height);
        if (!texture) return false;
        const bool ok = SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)
            && SDL_UpdateTexture(texture, nullptr, frame.pixels.data(), frame.width*4)
            && SDL_RenderTexture(renderer, texture, nullptr, nullptr);
        SDL_DestroyTexture(texture);
        return ok;
    }

    bool draw(SDL_Renderer* renderer, const Viewport& viewport, const Document& doc) const
    {
        uploaded = 0;
        int width, height;
        if (!SDL_GetCurrentRenderOutputSize(renderer, &width, &height)) return false;
        auto scene = doc.snapshot();
        bool composite = scene.scene->layers.size() > 1;
        for (auto& l : scene.scene->layers) composite |= l.blur || l.opacity != 1;
        for (auto& s : scene.scene->strokes) {
            auto& b = s->brush;
            composite |= b.mode != PaintMode::paint || !s->masks.empty() || b.hardness < 1
                || b.minimum_opacity < 1 || b.corner > 0 || (b.rgba & 255) != 255;
        }
        if (!custom && composite) {
            return draw_composite(renderer,scene,viewport,width,height);
        }
        return scene.visit([&](const Stroke& stroke) {
            if (custom) return custom(renderer, viewport, stroke);
            const auto rgba = stroke.brush.rgba;
            SDL_FColor color{float(rgba >> 24) / 255, float((rgba >> 16) & 255) / 255,
                             float((rgba >> 8) & 255) / 255, float(rgba & 255) / 255};
            return sample_stroke(stroke, viewport, width, height, [&](const Dab& d) {
                return dab(renderer, stroke.brush, color, d);
            });
        });
    }

private:
    struct DestroyTexture {
        void operator()(SDL_Texture* value) const { SDL_DestroyTexture(value); }
    };
    mutable std::unique_ptr<SDL_Texture,DestroyTexture> texture;
    mutable SDL_Renderer* owner = nullptr;
    mutable Frame cache;
    mutable std::size_t uploaded = 0;

    bool draw_composite(SDL_Renderer* renderer, const Snapshot& snapshot, const Viewport& view,
                        int width, int height) const
    {
        bool changed = !cache.matches(snapshot,view,width,height);
        if (changed && !render(snapshot,view,width,height,cache)) return false;
        SDL_Rect area{};
        if (!texture || owner != renderer || texture->w != width || texture->h != height) {
            texture.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                            width,height));
            if (!texture || !SDL_SetTextureBlendMode(texture.get(),SDL_BLENDMODE_BLEND)) {
                texture.reset();
                return false;
            }
            owner = renderer;
            area = {0,0,width,height};
        } else if (changed && cache.rendered_tiles) {
            const auto& u = cache.update;
            area = {u.left,u.top,u.right-u.left,u.bottom-u.top};
        }
        if (area.w && area.h) {
            const auto* data = cache.pixels.data()+4*(std::size_t(area.y)*width+area.x);
            if (!SDL_UpdateTexture(texture.get(),&area,data,width*4)) {
                texture.reset();
                return false;
            }
            uploaded = std::size_t(area.w)*area.h;
        }
        return SDL_RenderTexture(renderer,texture.get(),nullptr,nullptr);
    }

    static bool dab(SDL_Renderer* renderer, const Brush& brush, SDL_FColor color,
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
            float v = rect ? (i < 2 ? -radius : radius)*brush.aspect : radius*d.aspect*std::sin(t);
            vertices[i+1] = {{x + u*c - v*s, y + u*s + v*c}, color, {}};
            indices[3*i] = 0;
            indices[3*i+1] = i+1;
            indices[3*i+2] = 1 + (i+1)%sides;
        }
        return SDL_RenderGeometry(renderer, nullptr, vertices, sides+1, indices, 3*sides);
    }
};

} // namespace mlt
