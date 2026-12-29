// SPDX-License-Identifier: GPL-3.0-or-later

// Simulate the proposed paint order without touching strokes, undo or the
// open file. Match the writer's array order and parent-first mask ordering.
// The preview, history and unrelated document metadata aren't included.
static u64 estimated_geometry_bytes(Milton* milton,OptState* plan)
{
    auto* canvas=milton->canvas;
    auto* world=canvas->infinite;
    std::vector<Stroke*> strokes;
    std::vector<StrokeMask*> masks,chain;
    std::unordered_set<StrokeMask*> seen;
    u64 raw=0,refs=0;
    bool rounded=world!=nullptr;
    for (auto& brush:milton->brushes) rounded|=brush.corner_radius>0;
    auto include=[&](Stroke* s) {
        strokes.push_back(s);
        rounded|=s->brush.corner_radius>0 || s->bristles!=nullptr;
        raw+=u64(s->num_points)*(s->angles ? 24 : 20);
        if (!s->mask) return;
        ++refs;
        chain.clear();
        for (auto* m=s->mask;m && seen.insert(m).second;m=m->parent) {
            chain.push_back(m);
            raw+=u64(m->count)*16;
        }
        masks.insert(masks.end(),chain.rbegin(),chain.rend());
    };
    i64 layer_index=0;
    for (auto* l=canvas->root_layer;l;l=l->next) {
        rounded|=l->groups!=nullptr;
        OptLayer* edit=nullptr;
        if (plan && layer_index<plan->layers.count && plan->layers[layer_index].layer==l)
            edit=&plan->layers[layer_index++];
        i64 piece=0;
        for (i64 i=0;i<l->strokes.count;++i) {
            if (!edit || !edit->dead[i]) include(get(&l->strokes,i));
            else if (edit->dead[i]==2) {
                while (piece<edit->pieces.count && edit->pieces[piece].old_index==i)
                    include(&edit->pieces[piece++].stroke);
            }
        }
    }
    GeometryCodec codec;
    codec.compact=milton->persist && milton->persist->mlt_binary_version>=MLT_VERSION_WIDE_BRUSH &&
        (raw>=65536 || ExistingDrawing(milton->persist->mlt_file_path).compact);
    for (auto* s:strokes) {
        auto* source=world ? world->lookup(s->points,s->num_points,s->brush.radius) : nullptr;
        codec.write(nullptr,source ? source->original.data() : s->points,s->num_points);
        codec.write(nullptr,s->pressures,s->num_points);
        if (s->angles) codec.write(nullptr,s->angles,s->num_points);
    }
    for (auto* m:masks) {
        auto* source=world ? world->lookup(m->points,m->count,0) : nullptr;
        codec.write(nullptr,source ? source->original.data() : m->points,m->count);
    }
    u64 brush=rounded ? sizeof(PersistBrushV14)+4 :
        milton->persist && milton->persist->mlt_binary_version<MLT_VERSION_WIDE_BRUSH
            ? sizeof(PersistBrushV13) : sizeof(PersistBrushV14);
    u64 frame=world ? 4 : 0;
    return codec.bytes+strokes.size()*(brush+24+frame)+masks.size()*(12+frame)
        +(refs ? 16+refs*16 : 0);
}
