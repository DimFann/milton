// Cache complete, overlay-free views. Moving the texture avoids an extra
// render pass and preserves ordering between SDL and explicit GPU commands.
struct PortableHistory {
    struct Image {
        mlt::Frame frame;
        SDL_Texture* texture = nullptr;
        bool gpu = false;
        v3f background{};
        ~Image() { if (texture) SDL_DestroyTexture(texture); }

        u64 bytes() const {
            return u64(frame.width)*frame.height*4 + frame.pixels.capacity()
                + frame.precise.capacity()*sizeof(uint16_t)
                + frame.source.scene->strokes.capacity()*sizeof(mlt::StrokeRef);
        }
    };
    std::vector<std::unique_ptr<Image>> images;
    u64 bytes = 0;
    unsigned hits = 0;

    void trim(u64 budget) {
        while (!images.empty() && (bytes>budget || images.size()>64)) {
            bytes -= images.front()->bytes();
            images.erase(images.begin());
        }
    }

    static bool same_scene(const mlt::Frame& frame,const mlt::Snapshot& scene) {
        if (frame.source.scene==scene.scene) return true;
        mlt::Bounds ignored;
        return frame.source.scene && frame.source.scene->strokes==scene.scene->strokes
            && mlt::raster::changes(*frame.source.scene,*scene.scene,ignored);
    }

    // Compare the actual padded footprint in the cached camera. A new
    // filter may increase the dependency radius, a removed one decrease it.
    static bool unaffected(const mlt::Frame& frame,const mlt::Snapshot& scene) {
        if (frame.source.scene==scene.scene) return true;
        mlt::Bounds dirty;
        if (!frame.source.scene || !mlt::raster::changes(*frame.source.scene,*scene.scene,dirty)) return false;
        if (dirty.low.x>dirty.high.x) return true;
        constexpr int limit=1000000;
        int pad=max(mlt::raster::padding(*frame.source.scene,frame.view,limit),
                    mlt::raster::padding(*scene.scene,frame.view,limit));
        if (pad>=limit) return false;
        pad+=2;
        mlt::Bounds region{{INT64_MAX,INT64_MAX},{INT64_MIN,INT64_MIN}};
        for (int x:{-pad,frame.width+pad}) for (int y:{-pad,frame.height+pad}) {
            mlt::Point p;
            if (!frame.view.to_canvas({x,y},p)) return false;
            region.extend(p);
        }
        return !region.overlaps(dirty);
    }

    // Changing the wheel pivot rebases the same image around another
    // canvas point. Accept only an exactly identical pixel transform.
    static bool same_pixels(const mlt::Frame& frame,const mlt::Viewport& view,int w,int h) {
        if (frame.same_view(view,w,h)) return true;
        auto& old=frame.view;
        if (frame.width!=w || frame.height!=h || old.rotation!=view.rotation ||
            old.mirrored!=view.mirrored || old.units_per_pixel!=view.units_per_pixel) return false;
        double x,y;
        return old.project(view.center,x,y) && x==view.anchor.x && y==view.anchor.y;
    }

    std::unique_ptr<Image> take(const mlt::Snapshot& scene,const mlt::Viewport& view,v3f bg,int w,int h) {
        for (size_t i=images.size();i>0;--i) {
            const auto& image = *images[i-1];
            if (image.background!=bg || !same_pixels(image.frame,view,w,h) || !unaffected(image.frame,scene)) continue;
            bytes -= image.bytes();
            auto found = std::move(images[i-1]);
            images.erase(images.begin()+i-1);
            found->frame.source=scene;
            found->frame.view=view;
            ++hits;
            return found;
        }
        return {};
    }

    bool store(mlt::Frame& frame,bool gpu,v3f bg,u64 budget) {
        auto& v = vulkan_presenter;
        SDL_Texture*& active = gpu ? v.computed : v.canvas;
        if (!active || u64(v.width)*v.height*4>budget) return false;
        auto image = std::make_unique<Image>();
        image->frame = std::move(frame);
        image->background = bg;
        image->gpu = gpu;
        auto cost = image->bytes();
        if (cost>budget) {
            frame = std::move(image->frame);
            return false;
        }
        auto* replacement = SDL_CreateTexture(v.renderer,SDL_PIXELFORMAT_RGBA32,
            gpu ? SDL_TEXTUREACCESS_STATIC : SDL_TEXTUREACCESS_STREAMING,v.width,v.height);
        if (!replacement || !SDL_SetTextureBlendMode(replacement,SDL_BLENDMODE_NONE)) {
            if (replacement) SDL_DestroyTexture(replacement);
            frame = std::move(image->frame);
            return false;
        }
        image->texture = active;
        active = replacement;
        frame = {};
        bytes += cost;
        images.emplace_back(std::move(image));
        trim(budget);
        return true;
    }

    // Transform in the old camera's local coordinates, then into the new
    // camera. Subtract the 64-bit origins before converting to floating point.
    static bool project(const mlt::Frame& frame, SDL_Texture* texture,const mlt::Viewport& view) {
        const auto& old = frame.view;
        auto& v = vulkan_presenter;
        double ratio = double(old.units_per_pixel)/view.units_per_pixel;
        if (!texture || ratio>4096) return false;
        double dx = mlt::distance_axis(old.center.x,view.center.x)/view.units_per_pixel;
        double dy = mlt::distance_axis(old.center.y,view.center.y)/view.units_per_pixel;
        double c = cos(view.rotation), s = sin(view.rotation);
        double x = dx*c+dy*s, y = dy*c-dx*s;
        double a = cos(old.rotation-view.rotation), b = sin(old.rotation-view.rotation);
        VulkanPresenter::Projection quad{texture};
        float left=FLT_MAX,top=FLT_MAX,right=-FLT_MAX,bottom=-FLT_MAX;
        for (int i=0;i<4;++i) {
            float u = float(i==1 || i==2), t = float(i>=2);
            double px = (u*frame.width-old.anchor.x)*ratio*(old.mirrored ? -1 : 1);
            double py = (t*frame.height-old.anchor.y)*ratio;
            float sx = float(view.anchor.x+(x+px*a-py*b)*(view.mirrored ? -1 : 1));
            float sy = float(view.anchor.y+y+px*b+py*a);
            quad.vertices[i] = {{sx,sy},{1,1,1,1},{u,t}};
            left=min(left,sx); right=max(right,sx);
            top=min(top,sy); bottom=max(bottom,sy);
        }
        if (right<=0 || bottom<=0 || left>=v.width || top>=v.height) return false;
        quad.scale_error=canvas_scale_error(old.units_per_pixel,view.units_per_pixel);
        // Invert the rotation for all four viewport corners. A bounding
        // box test alone would leave gaps during rotation.
        quad.covers_screen=true;
        for (int i=0;i<4;++i) {
            double tx=((i&1 ? v.width : 0)-double(view.anchor.x))*(view.mirrored ? -1 : 1)-x;
            double ty=(i&2 ? v.height : 0)-double(view.anchor.y)-y;
            double u=(tx*a+ty*b)/ratio*(old.mirrored ? -1 : 1)+old.anchor.x;
            double t=(ty*a-tx*b)/ratio+old.anchor.y;
            if (u<0 || t<0 || u>frame.width || t>frame.height) quad.covers_screen=false;
        }
        v.projections.push_back(quad);
        return true;
    }
};
