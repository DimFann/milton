// Postfix records live in the document arena. Spans count records, not
// strokes, so selection edits can split, move or delete individual strokes.
static void
merge_compact_groups(Layer* layer)
{
    if (!layer->groups) return;
    int maximum = 0;
    for (auto* g = layer->groups; g; g = g->next) maximum = max(maximum,g->id);
    std::vector<int> order(maximum+1);
    std::vector<bool> used(maximum+1);
    int rank = 0;
    bool plain = true;
    for (auto* g = layer->groups; g; g = g->next) {
        order[g->id] = ++rank;
        if (g->alpha != 1 || g->effects) plain = false;
    }
    order[0] = ++rank;
    int previous = 0;
    StrokeIterator it = {};
    for (auto* s = stroke_iter_init(&layer->strokes,&it); s; s = stroke_iter_next(&it)) {
        used[s->group_id] = true;
        if (order[s->group_id] < previous || !merge_plain_paint(*s)) plain = false;
        previous = order[s->group_id];
    }
    std::vector<int> prefix(1,0);
    LayerGroup** tail = &layer->groups;
    int count = 0;
    for (auto* g = layer->groups; g; g = g->next) {
        if (!plain && (used[g->id] || g->effects || g->alpha != 1)) {
            g->span = count - prefix[prefix.size()-1-g->span];
            *tail = g;
            tail = &g->next;
            order[g->id] = ++count;
            g->id = count;
        }
        prefix.push_back(count);
    }
    *tail = nullptr;
    order[0] = 0;
    for (auto* s = stroke_iter_init(&layer->strokes,&it); s; s = stroke_iter_next(&it))
        s->group_id = plain ? 0 : order[s->group_id];
}

static void
merge_programs(Milton* m, Layer* lower, Layer* upper)
{
    LayerGroup** tail = &lower->groups;
    int count = 0;
    for (Layer* layer : {lower,upper}) {
        const int base = count;
        *tail = layer->groups;
        for (auto* g = layer->groups; g; g = g->next) {
            g->id = ++count;
            tail = &g->next;
        }
        bool isolate = layer->effects || layer->alpha != 1;
        StrokeIterator it = {};
        for (auto* s = stroke_iter_init(&layer->strokes,&it); s; s = stroke_iter_next(&it)) {
            if (!s->group_id) isolate = true;
            s->group_id = s->group_id ? base+s->group_id : count+1;
            s->layer_id = lower->id;
        }
        if (isolate) {
            auto* op = arena_alloc_elem(&m->canvas->arena,LayerGroup);
            *op = {count+1,layer->alpha,layer->effects,count-base,nullptr};
            *tail = op;
            tail = &op->next;
            ++count;
        }
    }
    lower->alpha = 1;
    lower->effects = nullptr;
}

// Each step finishes one stroke range in a physical accumulator. When
// one operand dominates, evaluate it in place and composite earlier
// operands underneath. Every additional live slot then represents at
// most half the remaining program, even on a right-heavy merge chain.
struct MergeStep {
    LayerGroup* op;
    unsigned depth;
    bool keep, under;
};

static std::vector<MergeStep>
merge_schedule(LayerGroup* groups)
{
    std::vector<LayerGroup*> ops;
    for (auto* g = groups; g; g = g->next) ops.push_back(g);
    struct Task { int index; unsigned depth; bool keep, under, finish; };
    std::vector<Task> pending{{int(ops.size()),0,false,false,false}};
    std::vector<MergeStep> steps;
    std::vector<int> children;
    while (!pending.empty()) {
        Task t = pending.back();
        pending.pop_back();
        auto* op = t.index == int(ops.size()) ? nullptr : ops[t.index];
        int span = op ? op->span : t.index;
        if (!span || t.finish) {
            steps.push_back({op,t.depth,t.keep,t.under});
            continue;
        }
        t.finish = true;
        pending.push_back(t);
        children.clear();
        int heavy = -1;
        for (int i = t.index-1; i >= t.index-span; i -= ops[i]->span+1) {
            if (ops[i]->span && ops[i]->span+1 > span/2) heavy = int(children.size());
            children.push_back(i);
        }
        if (heavy < 0) {
            for (int i : children) pending.push_back({i,t.depth+1,false,false,false});
        } else {
            for (int j = 0; j < heavy; ++j) pending.push_back({children[j],t.depth+1,false,false,false});
            for (int j = int(children.size())-1; j > heavy; --j)
                pending.push_back({children[j],t.depth+1,false,true,false});
            pending.push_back({children[heavy],t.depth,true,false,false});
        }
    }
    return steps;
}
