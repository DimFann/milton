#pragma once

#include "segments.h"
#include "pigment.h"
#include <atomic>

namespace mlt {

struct Pixel {
    float rgb[3]{};
    float alpha = 0;

    void over(const Pixel& source, float coverage, bool preserve = false)
    {
        const float a = source.alpha*coverage;
        const float out = a + alpha*(1-a);
        if (out <= 0) return;
        for (int i=0; i<3; ++i) rgb[i] += (source.rgb[i]-rgb[i])*(a/out);
        alpha = preserve ? std::fmax(alpha, a) : out;
    }

    static Pixel from_rgba(std::uint32_t rgba)
    {
        return {{float(rgba>>24)/255, float((rgba>>16)&255)/255, float((rgba>>8)&255)/255},
                float(rgba&255)/255};
    }
};

namespace composite {

// Keep tap support separate from the per-submission scratch budget.
constexpr int filter_support=512;

// Match the editor's brush sigma of one sixth of the tip radius.
// Layer effects retain box weights, including fractional edge taps.
inline int kernel(std::int64_t radius, const Viewport& view, bool brush = false)
{
    double pixels = double(radius)/view.units_per_pixel;
    if (brush && pixels<0.9) return 0; // adjacent Gaussian weight below 1e-9
    return int(std::ceil(std::fmin(double(filter_support),pixels*(brush ? 0.5 : 1.))));
}

inline std::vector<float> weights(std::int64_t radius,const Viewport& view,bool brush)
{
    const int n = kernel(radius,view,brush);
    const double pixels = double(radius)/view.units_per_pixel;
    std::vector<float> taps(n+1,1.f);
    double total = 1;
    for (int i=1;i<=n;++i) {
        double t = i/pixels;
        taps[i] = float(brush ? std::exp(-18*t*t) : std::fmin(1.,pixels-i+1));
        total += 2*taps[i];
    }
    for (auto& value : taps) value = float(value/total);
    return taps;
}

// Separable filter. Store premultiplied RGB or pigment absorption
// while filtering so transparent pixels contribute no color.
inline bool blur(std::vector<Pixel>& pixels, int w, int h, int radius, bool spectral,
                 const std::vector<float>* mask = nullptr, float opacity = 1, bool smooth_opacity = false,
                 const float* weights = nullptr, const std::atomic_bool* cancel = nullptr)
{
    using pigment::Spectrum;
    auto encode = [spectral](const Pixel& p) {
        if (spectral) return pigment::encode(p.rgb, p.alpha);
        Spectrum s;
        s.alpha = p.alpha;
        for (int i=0; i<3; ++i) s.correction[i] = p.rgb[i]*p.alpha;
        return s;
    };
    std::vector<Spectrum> horizontal(pixels.size());
    const float step = 1.f/(2*radius+1);
    std::vector<Spectrum> row;
    int left=w,right=0,top=h,bottom=0;
    if (weights && mask) {
        for (int i=0;i<w*h;++i) if ((*mask)[i]>0) {
            int x=i%w, y=i/w;
            if (x<left) left=x;
            if (x>=right) right=x+1;
            if (y<top) top=y;
            if (y>=bottom) bottom=y+1;
        }
    } else { left=top=0; right=w; bottom=h; }
    if (weights) row.resize(w);
    for (int y=0; y<h; ++y) {
        if (cancel && cancel->load()) return false;
        if (weights) {
            if (y<top-radius || y>=bottom+radius) continue;
            for (int x=left>radius ? left-radius : 0;x<w && x<right+radius;++x)
                row[x] = encode(pixels[y*w+x]);
            for (int x=left;x<right;++x)
                for (int j=-radius;j<=radius;++j)
                    if (x+j>=0 && x+j<w) accumulate(horizontal[y*w+x],row[x+j],weights[std::abs(j)]);
            continue;
        }
        Spectrum sum;
        for (int x=-radius; x<w; ++x) {
            if (x+radius < w) accumulate(sum, encode(pixels[y*w+x+radius]), step);
            if (x>radius) accumulate(sum, encode(pixels[y*w+x-radius-1]), -step);
            if (x>=0) horizontal[y*w+x] = sum;
        }
    }
    for (int x=left; x<right; ++x) {
        if (cancel && cancel->load()) return false;
        Spectrum sum;
        for (int y=-radius; y<h; ++y) {
            if (weights) {
                if (y<0 || (mask && !(*mask)[y*w+x])) continue;
                sum = {};
                for (int j=-radius;j<=radius;++j)
                    if (y+j>=0 && y+j<h) accumulate(sum,horizontal[(y+j)*w+x],weights[std::abs(j)]);
            } else {
                if (y+radius < h) accumulate(sum, horizontal[(y+radius)*w+x], step);
                if (y>radius) accumulate(sum, horizontal[(y-radius-1)*w+x], -step);
            }
            if (y<0) continue;
            int index = y*w+x;
            float a = mask ? (*mask)[index]*opacity : 1.f;
            if (a <= 0) continue;
            Pixel& p = pixels[index];
            if (smooth_opacity) {
                if (p.alpha > 0.0001f)
                    p.alpha += a*(std::fmin(.95f,std::fmax(.05f,sum.alpha))-p.alpha);
                continue;
            }
            Spectrum result;
            accumulate(result, sum, a);
            if (a<1) accumulate(result, encode(p), 1-a);
            p.alpha = unit(result.alpha);
            if (p.alpha < 0.000001f) p = {};
            else if (spectral) pigment::decode(result, p.rgb);
            else for (int j=0; j<3; ++j) p.rgb[j] = unit(result.correction[j]/p.alpha);
        }
    }
    return true;
}

inline float coverage(const Dab& d, const Brush& brush, float dx, float dy)
{
    float distance = std::hypot(dx,dy)-d.radius;
    float extent = d.radius;
    if (d.aspect != 1) {
        const float c = std::cos(d.angle), s = std::sin(d.angle);
        distance = (std::hypot(dx*c+dy*s,(dy*c-dx*s)/d.aspect)-d.radius)*d.aspect;
        extent *= d.aspect;
    }
    if (d.tip == Tip::rectangle) {
        const float c = std::cos(d.angle), s = std::sin(d.angle);
        const float qx=dx*c+dy*s, qy=dy*c-dx*s;
        const float hx=d.hx*c+d.hy*s, hy=d.hy*c-d.hx*s;
        auto at=[&](float t) {
            float r=d.radius+t*d.dr, minor=r*brush.aspect;
            float x=std::abs(qx-t*hx), y=std::abs(qy-t*hy);
            float profile=std::fmax(x/r,y/minor);
            float corner=minor*brush.corner;
            x=x-r+corner;
            y=y-minor+corner;
            float edge=std::hypot(std::fmax(x,0.f),std::fmax(y,0.f))
                     + std::fmin(std::fmax(x,y),0.f)-corner;
            if (corner>0) profile=std::fmax(profile,1.f+edge/minor);
            float core=brush.hardness*brush.hardness;
            float u=unit((profile-core)/std::fmax(1.f-core,0.0001f));
            float feather=brush.hardness>=1 ? 1.f : (std::exp(-4.f*u*u)-std::exp(-4.f))/(1.f-std::exp(-4.f));
            return (d.opacity+t*d.da)*unit(0.5f-edge)*feather;
        };
        float kx=brush.aspect*((hx>0)-(hx<0)), ky=float((hy>0)-(hy<0));
        float t=(qx*kx+qy*ky)/std::fmax(hx*kx+hy*ky,1e-20f);
        float value=at(std::fmax(-1.f,std::fmin(t,1.f)));
        if (brush.corner && (hx || hy)) {
            // Also test the projection onto the moving rounded corner.
            float r=d.radius+std::fmax(-1.f,std::fmin(t,1.f))*d.dr;
            float c=r*brush.aspect*brush.corner;
            float side=(qx*hy-qy*hx)>=0 ? 1.f : -1.f;
            float x=qx-side*std::copysign(r-c,hy);
            float y=qy+side*std::copysign(r*brush.aspect-c,hx);
            float u=(x*hx+y*hy)/(hx*hx+hy*hy);
            value=std::fmax(value,at(std::fmax(-1.f,std::fmin(u,1.f))));
        }
        if (d.dr || d.da || brush.corner) value=std::fmax(value,std::fmax(at(-1),at(1)));
        if (d.da && value<d.opacity+std::abs(d.da)) {
            float dir=d.da>0 ? 1.f : -1.f;
            float end=1.f;
            // Follow increasing opacity to the last fully covered
            // position, accounting for both feather and antialiasing.
            auto limit=[&](float scale,float inset) {
                auto side=[&](float q,float h,float extent) {
                    float rate=dir*(h-extent*d.dr);
                    if (rate>0) end=std::fmin(end,(q+extent*d.radius-inset)/rate);
                };
                side(qx,hx,scale);
                side(-qx,-hx,scale);
                side(qy,hy,scale*brush.aspect);
                side(-qy,-hy,scale*brush.aspect);
            };
            float core=brush.hardness*brush.hardness;
            limit(core,0);
            if ((d.radius-std::abs(d.dr))*brush.aspect*(1-core)<0.5f) limit(1,0.5f);
            value=std::fmax(value,at(dir*std::fmax(-1.f,end)));
        }
        return value;
    }
    return d.opacity * unit((0.5f-distance)/std::fmax(1.f,extent*(1-brush.hardness)));
}

#include "segment_reference.inl"

inline bool paint(const Stroke& stroke, const Viewport& view, int w, int h,
                  std::vector<Pixel>& layer, std::vector<float>& mask,
                  const std::atomic_bool* cancel = nullptr)
{
    const auto& brush = stroke.brush;
    const auto mode = brush.mode;
    segments::Path path;
    mask.assign(layer.size(), mode == PaintMode::fill ? 1.f : 0.f);
    if (path.project(stroke,view)) {
        if (!paint_segments(stroke,path,view,w,h,layer,mask,cancel)) return false;
        if (mode==PaintMode::paint || mode==PaintMode::erase) return true;
    } else if (mode != PaintMode::fill && !sample_path<true>(stroke, view, w, h, [&](const Dab& d) {
        if (cancel && cancel->load()) return false;
        const float margin = (d.radius+std::abs(d.dr))*1.5f+1+std::fmax(std::abs(d.hx),std::abs(d.hy));
        const int left = int(std::fmin(float(w),std::fmax(0.f,d.x-margin)));
        const int top = int(std::fmin(float(h),std::fmax(0.f,d.y-margin)));
        const int right = int(std::fmax(0.f,std::fmin(float(w),std::ceil(d.x+margin))));
        const int bottom = int(std::fmax(0.f,std::fmin(float(h),std::ceil(d.y+margin))));
        for (int y=top; y<bottom; ++y) for (int x=left; x<right; ++x) {
            float& m = mask[y*w+x];
            m = std::fmax(m, coverage(d,brush,x-d.x,y-d.y));
        }
        return true;
    })) return false;

    Pixel ink = Pixel::from_rgba(brush.rgba);
    const bool soften = mode == PaintMode::smooth_opacity || mode == PaintMode::blur || mode == PaintMode::spectral_blur;
    bool any = false;
    for (int i=0; i<w*h; ++i) {
        if (cancel && (i&63)==0 && cancel->load()) return false;
        float& a = mask[i];
        if (a == 0) continue;
        if (!stroke.accepts(view,{i%w,i/w})) { a=0; continue; }
        any = true;
        if (mode == PaintMode::cut) layer[i] = {};
        else if (mode == PaintMode::erase) layer[i].alpha *= 1-a*ink.alpha;
        else if (!soften) layer[i].over(ink,a,brush.preserve_opacity);
    }
    if (any && soften) {
        auto taps = weights(brush.radius,view,true);
        if (taps.size()>1 || mode==PaintMode::smooth_opacity)
            return blur(layer,w,h,int(taps.size())-1,mode==PaintMode::spectral_blur,
                 &mask,ink.alpha,mode==PaintMode::smooth_opacity,taps.data(),cancel);
    }
    return true;
}

} // namespace composite
} // namespace mlt
