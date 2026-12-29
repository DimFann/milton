// SPDX-License-Identifier: GPL-3.0-or-later
// Compare the real selection commit with an exact world-space affine map.
// The optional input is read-only. Save and reload a separate test file.
static bool test_deep_transform(const char* input=nullptr)
{
    init_localization();
    Milton m{};
    milton_init(&m,320,320,1,nullptr,MiltonInit_FOR_TEST);
    milton_reset_canvas_and_set_default(&m);
    PATH_CHAR path[MAX_PATH]{};
    if (input) {
#if defined(_WIN32)
        if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input,-1,path,MAX_PATH)) return false;
#else
        if (strlen(input)>=MAX_PATH) return false;
        strcpy(path,input);
#endif
        m.persist->mlt_file_path=path;
        milton_load(&m,false,false);
        if (!(m.flags&MiltonStateFlags_JUST_SAVED) || !m.canvas->infinite || !canvas_enter_frame(&m,0)) return false;
    } else {
        auto* w=m.canvas->infinite=new InfiniteCanvas;
        auto* l=m.canvas->working_layer;
        for (int level:{0,-1,-2,-100}) {
            auto origin=w->frames[0].at({31,-11});
            origin.x.add(level,1537);
            auto id=w->intern({origin,level});
            for (int i=0;i<3;++i) {
                Stroke st{};
                st.id=m.canvas->stroke_id_count++;
                st.layer_id=l->id;
                st.brush=default_brush();
                st.brush.radius=91;
                st.num_points=2;
                st.pressures=arena_alloc_array(&m.canvas->arena,2,f32);
                st.pressures[0]=st.pressures[1]=1;
                st.points=arena_alloc_array(&m.canvas->arena,2,v2l);
                st.points[0]={4095*i-2000,128};
                st.points[1]={4095*i+2200,249};
                v2l box[]={{-3000,-3000},{13000,-3000},{13000,4000},{-3000,4000}};
                st.mask=stroke_mask_create(box,4);
                push(&m.canvas->masks,st.mask);
                w->mask(*st.mask,id,0);
                w->stroke(st,id,0);
                if (level && i==2) st=sel_copy_clipped(&m,&st,st.mask);
                push(&l->strokes,st);
            }
        }
    }
    auto* w=m.canvas->infinite;
    struct Expected {
        InfiniteCanvas::Frame frame;
        std::vector<v2l> points;
        i64 radius;
    };
    std::vector<Expected> expected;
    int checked=0,failed=0;
    double worst=0;
    for (auto* l=m.canvas->root_layer;l;l=l->next) {
        if (!l->strokes.count) continue;
        m.canvas->working_layer=l;
        auto* s=m.selection;
        if (!input) {
            v2l outline[]={{-50000,-50000},{50000,-50000},{50000,50000},{-50000,50000}};
            auto* area=stroke_mask_create(outline,4);
            push(&m.canvas->masks,area);
            m.view->scale=MINIMUM_SCALE;
            for (bool whole:{true,false}) {
                m.settings->lasso_whole=whole;
                s->region=area;
                sel_pick_from_region(&m,true);
                if (!s->active || s->n!=l->strokes.count) return false;
                if (whole) sel_deselect(&m);
            }
        } else {
            s->active=true;
            s->layer_id=l->id;
            s->n=(i32)l->strokes.count;
            s->items=(SelItem*)calloc(s->n,sizeof(SelItem));
            for (int i=0;i<s->n;++i) s->items[i].index=i;
            sel_snapshot(&m);
            if (!s->active) continue;
        }
        s->sx=1.375;
        s->sy=.875;
        s->theta=.23;
        s->cx+=17.25;
        s->cy-=8.5;
        auto pivot=w->frames[0].at({s->origin.x,s->origin.y});
        using Axis=InfiniteCanvas::Axis;
        auto offset=[](double x) { Axis one; one.add(0,1); return one.scaled(x); };
        auto center=pivot,destination=pivot;
        center.x=center.x+offset(s->c0x);
        center.y=center.y+offset(s->c0y);
        destination.x=destination.x+offset(s->cx);
        destination.y=destination.y+offset(s->cy);
        double cs=cos(s->theta),sn=sin(s->theta);
        double xx=cs*s->sx,xy=-sn*s->sy,yx=sn*s->sx,yy=cs*s->sy;
        std::map<v2l*,InfiniteCanvas::Source> old;
        auto remember=[&](v2l* points) {
            auto it=w->sources.find(points);
            if (it!=w->sources.end() && w->frames[it->second.frame].level<0)
                old.try_emplace(points,it->second);
        };
        for (int i=0;i<s->n;++i) {
            auto* st=get(&l->strokes,i);
            remember(st->points);
            for (auto* mask=st->mask;mask;mask=mask->parent) remember(mask->points);
        }
        if (!sel_apply(&m)) return false;
        sel_commit_xform(&m);
        auto verify=[&](v2l* before,v2l* after,int n,i64 radius) {
            auto it=old.find(before);
            if (it==old.end()) return;
            auto& source=it->second;
            auto& a=w->frames[source.frame];
            if (a.level>=0) return;
            ++checked;
            auto* out=w->lookup(after,n,radius);
            if (!out || w->frames[out->frame].level!=a.level) { ++failed; return; }
            expected.push_back({w->frames[out->frame],out->original,out->radius});
            for (int k:{0,n-1}) {
                auto p=source.original[k],q=out->original[k];
                auto from=a.at({p.x,p.y}),to=w->frames[out->frame].at({q.x,q.y});
                auto dx=from.x-center.x,dy=from.y-center.y;
                double x=(to.x-destination.x-dx.scaled(xx)-dy.scaled(xy)).relative(a.level);
                double y=(to.y-destination.y-dx.scaled(yx)-dy.scaled(yy)).relative(a.level);
                worst=max(worst,max(fabs(x),fabs(y)));
                if (fabs(x)>.501 || fabs(y)>.501) ++failed;
            }
        };
        int count=s->n;
        sel_deselect(&m);
        if (!selection_undo_op(&m) || !selection_redo_op(&m)) return false;
        auto& op=s->undo[s->undo.count-1];
        for (int i=0;i<count;++i) {
            auto* st=get(&l->strokes,i);
            verify(st->points,st->points,st->num_points,st->brush.radius);
            auto* a=op.items[i].old_mask;
            for (auto* b=st->mask;a && b;a=a->parent,b=b->parent)
                verify(a->points,b->points,a->count,0);
        }
    }
    printf("Checked %d deep buffers, %d failures, worst error %.9g native units\n",checked,failed,worst);
    if (failed || !checked || (!input && checked!=18)) return false;
    PATH_CHAR temp[MAX_PATH]{};
    PATH_SNPRINTF(temp,MAX_PATH,TO_PATH_STR("TEST_deep_transform_%d.mlt"),(int)getpid());
    if (persist_path_exists(temp)) return false;
    m.persist->mlt_file_path=temp;
    if (!milton_save(&m) || (m.flags&MiltonStateFlags_LAST_SAVE_FAILED)) return false;
    m.flags&=~MiltonStateFlags_JUST_SAVED;
    milton_load(&m,false,false);
    persist_remove_file(temp);
    w=m.canvas->infinite;
    if (!(m.flags&MiltonStateFlags_JUST_SAVED) || !w) return false;
    size_t index=0;
    auto intact=[&](v2l* points,int n,i64 radius) {
        auto* source=w->lookup(points,n,radius);
        if (!source || w->frames[source->frame].level>=0) return true;
        if (index==expected.size()) return false;
        auto& saved=expected[index++];
        auto& frame=w->frames[source->frame];
        return saved.frame.level==frame.level && saved.frame.origin==frame.origin
            && saved.points==source->original && saved.radius==source->radius;
    };
    for (auto* l=m.canvas->root_layer;l;l=l->next) {
        for (i64 i=0;i<l->strokes.count;++i) {
            auto* st=get(&l->strokes,i);
            if (!intact(st->points,st->num_points,st->brush.radius)) return false;
            for (auto* mask=st->mask;mask;mask=mask->parent)
                if (!intact(mask->points,mask->count,0)) return false;
        }
    }
    printf("Reloaded %zu of %zu deep buffers exactly\n",index,expected.size());
    return index==expected.size();
}
