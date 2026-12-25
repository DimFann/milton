// A stationary bristle stroke used to force a blank background throughout
// a drag. Exercise the live foreground and the worker's cut canvas together.
template <typename Frame,typename Read,typename Wait,typename Check>
static void test_selection_drag(Milton* milton,Layer* drawing_layer,Frame frame,Read read,Wait wait,
                                Check check,u8* actual,u8* expected)
{
    auto* r=milton->renderer;
    auto* view=milton->view;
    auto* worker=r->canvas_worker;
    frame();
    read(expected);
    Selection move{};
    SelItem item{};
    item.index=i32(drawing_layer->strokes.count);
    move.items=&item;
    move.n=1;
    move.layer_id=drawing_layer->id;
    move.active=true;
    auto* saved_selection=milton->selection;
    milton->selection=&move;
    Stroke dot{};
    v2l point=raster_to_canvas(view,{96,80});
    float pressure=1;
    dot.points=&point;
    dot.pressures=&pressure;
    dot.num_points=1;
    dot.brush=default_brush();
    dot.brush.color={1,0,1,1};
    dot.brush.radius=12*view->scale;
    dot.layer_id=drawing_layer->id;
    dot.id=milton->canvas->stroke_id_count++;
    dot.bounding_rect=bounding_box_for_stroke(&dot);
    Stroke* piece=layer::layer_push_stroke(drawing_layer,dot);
    frame();
    check(wait(&worker->completed,worker->requested_generation),"selection source must finish");
    frame();
    int previous_flags=r->flags;
    r->flags=RenderBackendFlags_SELECTION_TRANSFORMING | RenderBackendFlags_LOCAL_STROKE_HISTORY;
    gpu_prepare_selection(milton,true);
    SDL_SetAtomicInt(&worker->hold,1);
    read(actual);
    frame();
    std::vector<u8> held(size_t(r->width)*r->height*4);
    read(held.data());
    check(!memcmp(actual,held.data(),held.size()),"keep the last complete canvas while the cut is queued");
    SDL_SetAtomicInt(&worker->hold,0);
    int cut=worker->requested_generation;
    check(wait(&worker->completed,cut),"cut canvas must finish");
    for (int x : {160,190,220}) {
        point=raster_to_canvas(view,{x,80});
        piece->bounding_rect=bounding_box_for_stroke(piece);
        gpu_free_strokes(piece,1,r);
        list_refresh_bounds(drawing_layer);
        frame();
        read(actual);
        check(worker->requested_generation==cut && r->moving_visible
              && !memcmp(actual,expected,size_t(r->width)*r->height*4),"drag must keep the same full cut canvas");
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,r->helper_texture,0);
        glReadPixels(0,0,r->width,r->height,GL_RGBA,GL_UNSIGNED_BYTE,actual);
        auto* color=actual+4*((r->height-81)*r->width+x);
        bool intact=true;
        for (int row=0;row<r->height;++row) {
            if (abs(r->height-81-row)<20) continue;
            auto offset=size_t(row)*r->width*4;
            if (memcmp(actual+offset,expected+offset,r->width*4)) intact=false;
        }
        check(intact,"floating composite must preserve the surrounding artwork");
        check(color[0]>200 && color[1]<60 && color[2]>200,"dragged ink must appear over the cut canvas");
        const u8* pixels=nullptr;
        check(!gpu_preview_source(milton,&pixels),"never save the cut canvas as a document preview");
    }
    gpu_prepare_selection(milton,false);
    r->flags=RenderBackendFlags_LOCAL_STROKE_HISTORY;
    frame();
    check(wait(&worker->completed,worker->requested_generation),"release must restore normal rendering");
    frame();
    check(!r->moving_visible && !r->moving_texture,"release must retire the floating texture");
    gpu_free_strokes(piece,1,r);
    pop(&drawing_layer->strokes);
    milton->selection=saved_selection;
    r->flags=previous_flags;
    frame();
    check(wait(&worker->completed,worker->requested_generation),"selection cleanup must finish");
    frame();
}
