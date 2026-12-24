// Legacy BTP1 fixtures exercise migration without an interactive dialog.
static bool test_bitmap_brush()
{
    for (u32 version : {15u,16u,17u,19u}) {
        CanvasState canvas{};
        auto a = std::make_unique<Layer>(), b = std::make_unique<Layer>();
        canvas.root_layer = a.get();
        a->next = b.get();
        a->id = 3;
        b->id = 7;
        for (int i=0; i<4; ++i) {
            Stroke s{};
            s.id = i;
            s.brush.shape_axis_x = 1;
            push(&a->strokes,s);
        }
        push(&b->strokes,Stroke{});
        auto& h = canvas.history;
        push(&h,HistoryElement{HistoryElement_STROKE_ADD,3});
        push(&h,HistoryElement{HistoryElement_BACKGROUND_COLOR,0});
        push(&h,HistoryElement{HistoryElement_STROKE_ADD,7});
        push(&h,HistoryElement{HistoryElement_STROKE_ADD,3});
        push(&h,HistoryElement{HistoryElement_STROKE_ADD_JOINED,3});
        FILE* file = tmpfile();
        if (!file) return false;
        auto write = [&](auto v) { return fwrite(&v,sizeof(v),1,file)==1; };
        bool ok = write(1u) && write(1u) && write(1u) && write(u8(255)) && write(u64(2));
        for (i64 index : {2,1})
            ok &= write(3) && write(index) && write(0u) && write(0.5)
                && (version<16 || write(10.f)) && (version<17 || write(i64(32)));
        rewind(file);
        RetiredStrokes retired;
        ok &= read_retired_tips(&canvas,file,version,retired);
        fclose(file);
        if (!ok) return false;
        drop_retired_strokes(&canvas,retired);
        ok = a->strokes.count==2 && get(&a->strokes,0)->id==0 && get(&a->strokes,1)->id==3
            && b->strokes.count==1 && h.count==3 && h[0].type==HistoryElement_BACKGROUND_COLOR
            && h[1].layer_id==7 && h[2].type==HistoryElement_STROKE_ADD && h[2].layer_id==3;
        release(&h);
        if (!ok) return false;
    }
    return true;
}
