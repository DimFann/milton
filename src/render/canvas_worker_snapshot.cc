// Included by renderer.cc. Only GPU-complete, immutable textures cross GL contexts.

struct CanvasSnapshotStroke
{
    SDL_AtomicInt refs;
    TileStrokeKey key;
    Stroke data;
};

struct CanvasSnapshotLayer
{
    Layer* source;
    i32 id, flags;
    float alpha;
    DArray<CanvasSnapshotStroke*> strokes;
    DArray<ReplayCacheEffect> effects;
    struct Group
    {
        i32 id, span;
        float alpha;
        i64 first_effect, effect_count;
    };
    DArray<Group> groups;
    DArray<ReplayCacheEffect> group_effects;
};

struct CanvasSnapshot
{
    SDL_AtomicInt refs;
    DArray<CanvasSnapshotLayer> layers;
    CanvasSnapshotStroke* working;
};

struct CanvasWorkerLayer
{
    Layer layer;
    Layer* source;
    bool used;
    i64 slots;
    DArray<CanvasSnapshotStroke*> previous;
    DArray<LayerEffect> effects;
    DArray<LayerGroup> groups;
    DArray<LayerEffect> group_effects;
};

struct CanvasRasterPreview
{
    GLuint texture;
    CanvasView view;
    u64 touched;
    bool preview, selected;
    u8 peripheral;
};

struct CanvasPeripheralFrame
{
    GLuint texture;
    CanvasView view;
    u64 scene;
};

#if defined(TESTING)
struct CanvasWorkerProfile
{
    double install_ms, render_ms, publish_ms;
    int builds, composites, batches, replay_hits, blur_runs;
};

static double
canvas_profile_elapsed(u64 start)
{
    return 1000.0 * (SDL_GetPerformanceCounter() - start) / SDL_GetPerformanceFrequency();
}
#endif

struct CanvasWorker
{
    SDL_Window* window;
    SDL_GLContext context;
    SDL_Thread* thread;
    SDL_Mutex* mutex;
    SDL_Condition* condition;
    SDL_AtomicInt generation, minimum_generation, stop, status, result_ready, rendering;
    Uint32 wake_event;
    CanvasSnapshot* pending;
    CanvasView pending_view;
    int pending_generation;
    bool pending_preview, pending_complete_only;
    u64 pending_scene;
    u64 pending_stroke_budget;
    GLuint result;
    u8* result_pixels;
    u8* spare_pixels;
    size_t spare_bytes;
    int result_generation;
    CanvasView result_view;
    bool result_preview;
    bool result_partial;
    u64 result_scene;
    CanvasPeripheralFrame peripheral[2];
    CanvasSnapshot* scene;           // Main-thread-owned reference and request state.
    CanvasView requested_view;
    int requested_generation;
    bool requested;
    bool requested_preview;
    bool requested_local_history, requested_liquefy;
    GLuint front;
    int front_generation;
    GLuint preview;
    GLuint refinement;
    CanvasView refinement_view;
    int refinement_generation;
    CanvasView preview_view;
    CanvasView front_view;
    u64 scene_revision, front_scene, preview_scene;
    DArray<CanvasRasterPreview> history;
    DArray<u8> coverage;
    u64 history_bytes, history_clock;
    CanvasView initial_view;
    GLint color_format;
#if defined(TESTING)
    SDL_AtomicInt hold, entered, completed, render_thread, hold_after_completion, reference_only;
    SDL_AtomicInt single_tile_batches, hold_after_partial, partial_completed, peripheral_completed;
    SDL_AtomicInt disable_peripheral;
    CanvasWorkerProfile profile;
#endif
};

static u64
canvas_raster_bytes(const CanvasView& view, u64 pixel_bytes = 4)
{
    return (u64)view.screen_size.w * view.screen_size.h * pixel_bytes;
}

static void
canvas_worker_recycle_pixels(CanvasWorker* worker, u8* pixels, size_t bytes)
{
    if ( !pixels ) { return; }
    SDL_LockMutex(worker->mutex);
    swap(pixels, worker->spare_pixels);
    worker->spare_bytes = bytes;
    SDL_UnlockMutex(worker->mutex);
    free(pixels);
}

static void
canvas_raster_remove(CanvasWorker* worker, i64 index)
{
    CanvasRasterPreview& frame = worker->history[index];
    worker->history_bytes -= canvas_raster_bytes(frame.view, gl::color_texture_bytes_per_pixel(worker->color_format));
    glDeleteTextures(1, &frame.texture);
    for ( i64 i = index + 1; i < worker->history.count; ++i ) {
        worker->history[i - 1] = worker->history[i];
    }
    --worker->history.count;
}

static void
canvas_raster_trim(CanvasWorker* worker, u64 budget)
{
    while ( worker->history_bytes > budget ) {
        i64 oldest = 0;
        for ( i64 i = 1; i < worker->history.count; ++i ) {
            if ( (!worker->history[i].peripheral && worker->history[oldest].peripheral)
                 || (!!worker->history[i].peripheral == !!worker->history[oldest].peripheral
                     && worker->history[i].touched < worker->history[oldest].touched) ) { oldest = i; }
        }
        canvas_raster_remove(worker, oldest);
    }
}

static void
canvas_raster_retain(RenderBackend* r, GLuint* texture, const CanvasView& view, bool preview, u64 scene, u8 peripheral = 0)
{
    CanvasWorker* worker = r->canvas_worker;
    u64 bytes = canvas_raster_bytes(view, gl::color_texture_bytes_per_pixel(worker->color_format));
    if ( !*texture ) { return; }
    if ( scene != worker->scene_revision || bytes > r->navigation_cache_budget ) {
        glDeleteTextures(1, texture);
    } else {
        for ( i64 i = worker->history.count; i-- > 0; ) {
            if ( (peripheral && worker->history[i].peripheral == peripheral)
                 || memcmp(&worker->history[i].view, &view, sizeof(view)) == 0 ) {
                if ( preview && !worker->history[i].preview ) {
                    glDeleteTextures(1, texture); *texture = 0;
                    return;
                }
                canvas_raster_remove(worker, i);
            }
        }
        canvas_raster_trim(worker, r->navigation_cache_budget - bytes);
        CanvasRasterPreview frame = {*texture, view, ++worker->history_clock, preview, false, peripheral};
        push(&worker->history, frame);
        worker->history_bytes += bytes;
    }
    *texture = 0;
}

void
gpu_set_replay_options(RenderBackend* r, u64 stroke_bytes, bool minimum_animation)
{
    r->stroke_budget = stroke_bytes;
    r->minimum_open_animation = minimum_animation;
}

void
gpu_set_navigation_cache_budget(RenderBackend* r, u64 bytes)
{
    r->navigation_cache_budget = bytes;
    if ( r->canvas_worker ) { canvas_raster_trim(r->canvas_worker, bytes); }
}

// Fully covered screen blocks need no older textures. Test pixel centers so
// rotated/mirrored edges never claim pixels outside their actual raster.
static bool
canvas_raster_cover(RenderBackend* r, const CanvasView& view, int columns, int* remaining)
{
    if ( !*remaining ) { return false; }
    CanvasWorker* worker = r->canvas_worker;
    float vertices[16];
    gpu_view_texture_vertices(r, view, vertices);
    v2f points[4];
    float left = (float)r->width, right = 0, bottom = (float)r->height, top = 0;
    for ( int i = 0; i < 4; ++i ) {
        points[i] = {(vertices[4 * i] + 1) * r->width / 2,
                     (vertices[4 * i + 1] + 1) * r->height / 2};
        left = min(left, points[i].x); right = max(right, points[i].x);
        bottom = min(bottom, points[i].y); top = max(top, points[i].y);
    }
    if ( right <= 0 || left >= r->width || top <= 0 || bottom >= r->height ) { return false; }
    const int block = 32;
    int x0 = (int)(max(0.0f, left) / block);
    int x1 = (int)(min((float)r->width - 1, right) / block);
    int y0 = (int)(max(0.0f, bottom) / block);
    int y1 = (int)(min((float)r->height - 1, top) / block);
    bool needed = false;
    for ( int y = y0; y <= y1; ++y ) {
        for ( int x = x0; x <= x1; ++x ) {
            if ( worker->coverage[y * columns + x] ) { continue; }
            needed = true;
            bool inside = true;
            for ( int corner = 0; corner < 4 && inside; ++corner ) {
                v2f p = {corner & 1 ? min((x + 1) * block, r->width) - 0.5f : x * block + 0.5f,
                         corner & 2 ? min((y + 1) * block, r->height) - 0.5f : y * block + 0.5f};
                bool positive = false, negative = false;
                for ( int edge = 0; edge < 4; ++edge ) {
                    v2f a = points[edge], b = points[(edge + 1) % 4];
                    float cross = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
                    positive |= cross > 0; negative |= cross < 0;
                }
                inside = !(positive && negative);
            }
            if ( inside ) { worker->coverage[y * columns + x] = 1; --*remaining; }
        }
    }
    return needed;
}

// Only completed textures of this exact scene are eligible. A projected
// preview can cover the screen without matching the target pixel grid.
static bool canvas_raster_restore(RenderBackend* r)
{
    auto* worker=r->canvas_worker;
    for (i64 i=worker->history.count;i-- > 0;) {
        auto& entry=worker->history[i];
        if (entry.preview || memcmp(&entry.view,&r->tile_view,sizeof(CanvasView))) continue;
        GLuint texture=entry.texture;
        entry.texture=0;
        canvas_raster_remove(worker,i);
        canvas_raster_retain(r,&worker->front,worker->front_view,false,worker->front_scene);
        worker->front=texture;
        worker->front_view=r->tile_view;
        worker->front_scene=worker->scene_revision;
        worker->front_generation=worker->requested_generation;
        // The texture is authoritative. Read back only on a sampling or save request.
        canvas_worker_recycle_pixels(worker,r->sampling_pixels,(size_t)canvas_raster_bytes(r->sampling_view));
        r->sampling_pixels=nullptr;
        r->sampling_view=r->tile_view;
#if defined(TESTING)
        SDL_SetAtomicInt(&worker->completed,worker->requested_generation);
#endif
        return true;
    }
    return false;
}

static bool canvas_sample_restored(RenderBackend* r)
{
    auto* worker=r->canvas_worker;
    if (!worker || !worker->front || worker->front_scene!=worker->scene_revision ||
        worker->front_view.screen_size.w!=r->width || worker->front_view.screen_size.h!=r->height ||
        memcmp(&worker->front_view,&r->sampling_view,sizeof(CanvasView))) return false;
    GLint previous=0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING,&previous);
    GLuint fbo=gl::new_fbo(worker->front,0,GL_TEXTURE_2D);
    if (fbo) {
        glBindFramebufferEXT(GL_FRAMEBUFFER,fbo);
        r->sampling_pixels=gpu_read_sampling_pixels(r);
        glDeleteFramebuffersEXT(1,&fbo);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER,previous);
    return r->sampling_pixels!=nullptr;
}

static void
canvas_raster_present(RenderBackend* r)
{
    CanvasWorker* worker = r->canvas_worker;
    CanvasTileCache* cache = r->tiles;
    int columns = (r->width + 31) / 32, rows = (r->height + 31) / 32;
    reset(&worker->coverage);
    for ( int i = 0; i < columns * rows; ++i ) { push(&worker->coverage, (u8)0); }
    int remaining = columns * rows;
    ++worker->history_clock;
    CanvasRasterPreview captured{cache->navigation_texture,cache->navigation_view};
    std::vector<CanvasRasterPreview*> full;
    if (cache->navigation_valid) full.push_back(&captured);
    for (i64 i=worker->history.count;i-- > 0;) {
        auto& frame=worker->history[i];
        if (!frame.preview) full.push_back(&frame);
    }
    canvas_order_views(full,[&](const auto* a,const auto* b) {
        return canvas_scale_error(a->view.scale,r->tile_view.scale)
             < canvas_scale_error(b->view.scale,r->tile_view.scale);
    });
    for (auto* frame:full)
        frame->selected=canvas_raster_cover(r,frame->view,columns,&remaining);
    bool preview = worker->preview && canvas_raster_cover(r, worker->preview_view, columns, &remaining);
    for ( int kind = 0; kind <= 2; ++kind ) {
        for ( i64 i = worker->history.count; i-- > 0; ) {
            CanvasRasterPreview& frame = worker->history[i];
            if ( frame.preview && frame.peripheral == kind ) {
                frame.selected = canvas_raster_cover(r, frame.view, columns, &remaining);
            }
        }
    }
    for ( int kind = 2; kind >= 0; --kind ) {
        for ( CanvasRasterPreview& frame : worker->history ) {
            if ( frame.selected && frame.preview && frame.peripheral == kind ) {
                gpu_draw_view_texture(r, frame.texture, frame.view);
            }
        }
    }
    if ( preview ) { gpu_draw_view_texture(r, worker->preview, worker->preview_view); }
    for (size_t i=full.size();i-- > 0;)
        if (full[i]->selected) gpu_draw_view_texture(r,full[i]->texture,full[i]->view);
    for (auto& frame:worker->history)
        if (frame.selected) frame.touched=worker->history_clock;
}

static void
canvas_snapshot_stroke_release(CanvasSnapshotStroke* stroke)
{
    if ( stroke && SDL_AtomicDecRef(&stroke->refs) ) {
        free(stroke->data.points);
        free(stroke->data.pressures);
        free(stroke->data.angles);
        stroke_mask_free(stroke->data.mask);
#if STROKE_DEBUG_VIZ
        free(stroke->data.debug_flags);
#endif
        free(stroke);
    }
}

static void
canvas_snapshot_release(CanvasSnapshot* scene)
{
    if ( !scene || !SDL_AtomicDecRef(&scene->refs) ) { return; }
    for ( CanvasSnapshotLayer& layer : scene->layers ) {
        for ( CanvasSnapshotStroke* stroke : layer.strokes ) { canvas_snapshot_stroke_release(stroke); }
        release(&layer.strokes);
        release(&layer.effects);
        release(&layer.groups);
        release(&layer.group_effects);
    }
    release(&scene->layers);
    canvas_snapshot_stroke_release(scene->working);
    free(scene);
}

static bool
canvas_snapshot_stroke_matches(CanvasSnapshotStroke* previous, Stroke* stroke, i64 position, bool working)
{
    if ( !previous || !tile_key_equal(previous->key, tile_stroke_key(stroke, position)) ) { return false; }
    return !working || (memcmp(previous->data.points, stroke->points, stroke->num_points * sizeof(v2l)) == 0
                        && memcmp(previous->data.pressures, stroke->pressures, stroke->num_points * sizeof(f32)) == 0
                        && (!!previous->data.angles == !!stroke->angles)
                        && (!stroke->angles || memcmp(previous->data.angles, stroke->angles, stroke->num_points * sizeof(f32)) == 0));
}

static CanvasSnapshotStroke*
canvas_snapshot_stroke(Stroke* stroke, i64 position, CanvasSnapshotStroke* previous, bool working = false)
{
    if ( canvas_snapshot_stroke_matches(previous, stroke, position, working) ) {
        SDL_AtomicIncRef(&previous->refs);
        return previous;
    }
    Stroke local{};
    Stroke* master = stroke;
    if ((stroke->large_dab || (stroke->mask && stroke->mask->render_clip)) && &local_dab_geometry(*stroke,local)==&local) stroke=&local;
    const size_t extra = stroke->bristles ? sizeof(SpeckleMap) : 0;
    CanvasSnapshotStroke* copy = (CanvasSnapshotStroke*)calloc(1, sizeof(*copy) + extra);
    if ( !copy ) { milton_die_gracefully(loc(TXT_fatal_stroke_snapshot)); }
    SDL_SetAtomicInt(&copy->refs, 1);
    copy->key = tile_stroke_key(master, position);
    copy->data = *stroke;
    copy->data.large_dab = nullptr; // Derived geometry belongs to the editor thread.
    if ( stroke->bristles ) {
        SpeckleMap* map = reinterpret_cast<SpeckleMap*>(copy + 1);
        *map = *stroke->bristles;
        copy->data.bristles = map;
    }
    copy->data.render_handle = 0;
    size_t count = (size_t)stroke->num_points;
    copy->data.points = (v2l*)calloc(count, sizeof(v2l));
    copy->data.pressures = (f32*)calloc(count, sizeof(f32));
    if ( !copy->data.points || !copy->data.pressures ) {
        milton_die_gracefully(loc(TXT_fatal_sample_snapshot));
    }
    memcpy(copy->data.points, stroke->points, count * sizeof(v2l));
    memcpy(copy->data.pressures, stroke->pressures, count * sizeof(f32));
    copy->data.angles = NULL;
    if ( stroke->angles ) {
        copy->data.angles = (f32*)calloc(count, sizeof(f32));
        if ( !copy->data.angles ) { milton_die_gracefully(loc(TXT_fatal_angle_snapshot)); }
        memcpy(copy->data.angles, stroke->angles, count * sizeof(f32));
    }
    copy->data.mask = stroke_mask_copy(stroke->mask);
#if STROKE_DEBUG_VIZ
    copy->data.debug_flags = (int*)calloc(count, sizeof(int));
    if ( !copy->data.debug_flags ) { milton_die_gracefully(loc(TXT_fatal_debug_copy)); }
    if ( stroke->debug_flags ) { memcpy(copy->data.debug_flags, stroke->debug_flags, count * sizeof(int)); }
#endif
    return copy;
}

static bool
canvas_snapshot_groups_match(const CanvasSnapshotLayer& old, LayerGroup* groups,
                             i64* index, i64* effect_index)
{
    for ( LayerGroup* group = groups; group; group = group->next ) {
        if ( *index >= old.groups.count ) { return false; }
        const CanvasSnapshotLayer::Group& key = old.groups.data[(*index)++];
        if ( key.id != group->id || key.span != group->span || key.alpha != group->alpha
             || key.first_effect != *effect_index ) { return false; }
        i64 start = *effect_index;
        for ( LayerEffect* effect = group->effects; effect; effect = effect->next ) {
            if ( *effect_index >= old.group_effects.count ) { return false; }
            ReplayCacheEffect value = {effect->type, effect->enabled, effect->blur.original_scale, effect->blur.kernel_size};
            if ( memcmp(&value, &old.group_effects.data[(*effect_index)++], sizeof(value)) != 0 ) { return false; }
        }
        if ( key.effect_count != *effect_index - start ) { return false; }
    }
    return true;
}

static void
canvas_snapshot_copy_groups(CanvasSnapshotLayer* snapshot, LayerGroup* groups)
{
    for ( LayerGroup* group = groups; group; group = group->next ) {
        CanvasSnapshotLayer::Group key = {};
        key.id = group->id; key.span = group->span; key.alpha = group->alpha;
        key.first_effect = snapshot->group_effects.count;
        for ( LayerEffect* effect = group->effects; effect; effect = effect->next ) {
            push(&snapshot->group_effects, ReplayCacheEffect{effect->type, effect->enabled,
                                                           effect->blur.original_scale, effect->blur.kernel_size});
        }
        key.effect_count = snapshot->group_effects.count - key.first_effect;
        push(&snapshot->groups, key);
    }
}

static bool
canvas_snapshot_matches(CanvasSnapshot* scene, RenderBackend* r)
{
    if ( !scene ) { return false; }
    i64 index = 0;
    for ( Layer* layer = onion_layer(r,nullptr,r->tile_root); layer; layer = onion_layer(r,layer,layer->next), ++index ) {
        if ( index >= scene->layers.count ) { return false; }
        CanvasSnapshotLayer& old = scene->layers[index];
        if ( old.source != layer || old.id != layer->id || old.flags != layer->flags
             || old.alpha != layer->alpha ) { return false; }
        StrokeIterator iterator = {};
        i64 position = 0;
        int selected=0;
        for ( Stroke* stroke = stroke_iter_init(&layer->strokes, &iterator); stroke;
              stroke = stroke_iter_next(&iterator) ) {
            if (!layer->shows(*stroke) || moving_stroke(r->moving,layer,iterator.i,selected)) continue;
            if (position>=old.strokes.count
                || !canvas_snapshot_stroke_matches(old.strokes[position],stroke,position,false)) return false;
            ++position;
        }
        if (position!=old.strokes.count) return false;
        i64 effect_index = 0;
        for ( LayerEffect* effect = layer->effects; effect; effect = effect->next, ++effect_index ) {
            if ( effect_index >= old.effects.count ) { return false; }
            ReplayCacheEffect key = {effect->type, effect->enabled, effect->blur.original_scale, effect->blur.kernel_size};
            if ( memcmp(&key, &old.effects[effect_index], sizeof(key)) != 0 ) { return false; }
        }
        if ( effect_index != old.effects.count ) { return false; }
        i64 group_index = 0, group_effect = 0;
        if ( !canvas_snapshot_groups_match(old, layer->groups, &group_index, &group_effect)
             || group_index != old.groups.count || group_effect != old.group_effects.count ) { return false; }
    }
    if ( index != scene->layers.count ) { return false; }
    return r->tile_working->num_points
        ? canvas_snapshot_stroke_matches(scene->working, r->tile_working, 0, true)
        : scene->working == NULL;
}

static CanvasSnapshot*
canvas_snapshot_create(RenderBackend* r, CanvasSnapshot* previous)
{
    CanvasSnapshot* scene = (CanvasSnapshot*)calloc(1, sizeof(*scene));
    if ( !scene ) { milton_die_gracefully(loc(TXT_fatal_canvas_snapshot)); }
    SDL_SetAtomicInt(&scene->refs, 1);
    for ( Layer* source = onion_layer(r,nullptr,r->tile_root); source; source = onion_layer(r,source,source->next) ) {
        CanvasSnapshotLayer layer = {};
        layer.source = source; layer.id = source->id; layer.flags = source->flags; layer.alpha = source->alpha;
        CanvasSnapshotLayer* old = NULL;
        if ( previous ) {
            for ( CanvasSnapshotLayer& candidate : previous->layers ) {
                if ( candidate.source == source && candidate.id == source->id ) { old = &candidate; break; }
            }
        }
        StrokeIterator iterator = {};
        int selected=0;
        for ( Stroke* stroke = stroke_iter_init(&source->strokes, &iterator); stroke;
              stroke = stroke_iter_next(&iterator) ) {
            if (moving_stroke(r->moving,source,iterator.i,selected)) continue;
            if (!source->shows(*stroke)) continue;
            i64 position=layer.strokes.count;
            CanvasSnapshotStroke* prior = old && position < old->strokes.count ? old->strokes[position] : NULL;
            push(&layer.strokes, canvas_snapshot_stroke(stroke, position, prior));
        }
        for ( LayerEffect* effect = source->effects; effect; effect = effect->next ) {
            push(&layer.effects, ReplayCacheEffect{effect->type, effect->enabled,
                                                  effect->blur.original_scale, effect->blur.kernel_size});
        }
        canvas_snapshot_copy_groups(&layer, source->groups);
        push(&scene->layers, layer);
    }
    if ( r->tile_working->num_points ) {
        scene->working = canvas_snapshot_stroke(r->tile_working, 0, previous ? previous->working : NULL, true);
    }
    return scene;
}

static bool
canvas_same_layout(CanvasSnapshotLayer& old,CanvasSnapshotLayer& next)
{
    if ( old.source != next.source || old.id != next.id || old.flags != next.flags
         || old.alpha != next.alpha || old.effects.count != next.effects.count
         || old.groups.count != next.groups.count || old.group_effects.count != next.group_effects.count ) { return false; }
    for ( i64 j = 0; j < old.effects.count; ++j ) {
        if ( memcmp(&old.effects[j], &next.effects[j], sizeof(ReplayCacheEffect)) != 0 ) { return false; }
    }
    for ( i64 j = 0; j < old.groups.count; ++j ) {
        const CanvasSnapshotLayer::Group& a = old.groups[j];
        const CanvasSnapshotLayer::Group& b = next.groups[j];
        if ( a.id != b.id || a.span != b.span || a.alpha != b.alpha
             || a.first_effect != b.first_effect || a.effect_count != b.effect_count ) { return false; }
    }
    for ( i64 j = 0; j < old.group_effects.count; ++j ) {
        if ( memcmp(&old.group_effects[j], &next.group_effects[j], sizeof(ReplayCacheEffect)) != 0 ) { return false; }
    }
    return true;
}

// History images are immutable. Keep only those outside both the old
// and new paint footprints, including downstream sampling dependencies.
static void
canvas_raster_edit(CanvasWorker* worker,CanvasSnapshot* next)
{
    if (!worker->history.count) return;
    auto* old=worker->scene;
    if (!old || old->layers.count!=next->layers.count) return canvas_raster_trim(worker,0);
    Rect dirty=rect_without_size();
    double units=0,pixels=4;
    auto include=[&](CanvasSnapshotStroke* item,bool changed) {
        if (!item) return;
        auto& st=item->data;
        if (changed) {
            auto bounds=sel_paint_box(&st);
            if (st.bristles) bounds=rect_enlarge(bounds,st.brush.radius);
            dirty=rect_union(dirty,rect_union(bounds,item->key.bounds));
        }
        if (st.flags & (StrokeFlag_BLUR|StrokeFlag_OPACITY_SMOOTH|StrokeFlag_SPECTRAL_BLUR)) {
            units+=double(st.brush.radius);
            pixels+=5;
        }
    };
    include(old->working,true);
    include(next->working,true);
    for (i64 i=0;i<old->layers.count;++i) {
        auto& a=old->layers[i];
        auto& b=next->layers[i];
        if (!canvas_same_layout(a,b)) return canvas_raster_trim(worker,0);
        for (auto* effects:{&a.effects,&a.group_effects}) for (auto& fx:*effects) {
            if (fx.enabled && fx.type==LayerEffectType_BLUR) {
                units+=3.*fx.kernel*fx.scale;
                pixels+=3;
            }
        }
        for (i64 j=0;j<max(a.strokes.count,b.strokes.count);++j) {
            auto* before=j<a.strokes.count ? a.strokes[j] : nullptr;
            auto* after=j<b.strokes.count ? b.strokes[j] : nullptr;
            include(before,before!=after);
            if (before!=after) include(after,true);
        }
    }
    for (i64 i=worker->history.count;i-->0;) {
        auto& view=worker->history[i].view;
        double border=pixels+ceil(units/view.scale);
        if (!(border<1000000)) return canvas_raster_trim(worker,0);
        int pad=int(border);
        Rect box{};
        if (!try_raster_to_canvas_bounding_rect(&view,-pad,-pad,view.screen_size.x+2*pad,
                view.screen_size.y+2*pad,view.scale,&box) ||
            (box.left<=dirty.right && box.right>=dirty.left &&
             box.top<=dirty.bottom && box.bottom>=dirty.top)) canvas_raster_remove(worker,i);
    }
}

static bool
canvas_snapshot_continues_drawing(CanvasSnapshot* previous, CanvasSnapshot* scene)
{
    if ( !previous || previous->layers.count != scene->layers.count ) { return false; }
    bool committed = false;
    for ( i64 i = 0; i < scene->layers.count; ++i ) {
        CanvasSnapshotLayer& old = previous->layers[i];
        CanvasSnapshotLayer& next = scene->layers[i];
        if (!canvas_same_layout(old,next) || next.strokes.count<old.strokes.count) return false;
        for ( i64 j = 0; j < old.strokes.count; ++j ) {
            if ( old.strokes[j] != next.strokes[j] ) { return false; }
        }
        if ( next.strokes.count != old.strokes.count ) {
            if ( previous->working ) {
                if ( committed || previous->working->data.layer_id != next.id
                     || next.strokes.count != old.strokes.count + 1 ) { return false; }
                Stroke& stroke = next.strokes[old.strokes.count]->data;
                Stroke& working = previous->working->data;
                if ( stroke.flags != working.flags
                     || (!!stroke.bristles != !!working.bristles)
                     || (stroke.bristles && !speckle_map_equal(*stroke.bristles, *working.bristles))
                     || !brush_equal(stroke.brush, working.brush) ) { return false; }
            }
            committed = true;
        }
    }
    if ( !committed && previous->working && scene->working ) {
        Stroke& old = previous->working->data;
        Stroke& next = scene->working->data;
        if ( old.layer_id != next.layer_id || old.flags != next.flags || next.num_points < old.num_points
             || (!!old.bristles != !!next.bristles)
             || (old.bristles && !speckle_map_equal(*old.bristles, *next.bristles))
             || !brush_equal(old.brush, next.brush) ) { return false; }
    }
    // Removing an uncommitted stroke must discard frames that still contain it.
    return committed || scene->working != NULL;
}

static void
canvas_worker_cancel(CanvasWorker* worker)
{
    if ( !worker->requested ) { return; }
    int generation = SDL_AddAtomicInt(&worker->generation, 1) + 1;
    SDL_SetAtomicInt(&worker->minimum_generation, generation);
    worker->requested = false;
    SDL_LockMutex(worker->mutex);
    CanvasSnapshot* pending = worker->pending;
    worker->pending = NULL;
    SDL_UnlockMutex(worker->mutex);
    canvas_snapshot_release(pending);
}

static void
canvas_worker_invalidate(RenderBackend* r, bool preserve_previews)
{
    if ( !r->canvas_worker ) { return; }
    CanvasWorker* worker = r->canvas_worker;
    canvas_worker_cancel(worker);
    ++worker->scene_revision;
    if (!preserve_previews) canvas_raster_trim(worker, 0);
    canvas_snapshot_release(worker->scene);
    worker->scene = NULL;
}

static bool
