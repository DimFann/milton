// ---- Undo / redo

static void
sel_op_apply_transform(Milton* milton, SelOp* op, b32 use_new)
{
    Layer* l = layer::get_by_id(milton->canvas->root_layer, op->layer_id);
    if ( !l ) { return; }
    for ( i32 i = 0; i < op->n; ++i ) {
        SelOpItem* oi = &op->items[i];
        if ( oi->index >= l->strokes.count ) { continue; }
        Stroke* st = get(&l->strokes, oi->index);
        v2l* pts = use_new ? oi->new_pts : oi->old_pts;
        memcpy(st->points, pts, sizeof(v2l) * (size_t)oi->num_points);
        if ( st->angles ) {
            f32* angles = use_new ? oi->new_angles : oi->old_angles;
            memcpy(st->angles, angles, sizeof(f32) * (size_t)oi->num_points);
        }
        st->brush.radius = use_new ? oi->new_radius : oi->old_radius;
        if (auto* world=milton->canvas->infinite)
            world->restore_transform(st->points,pts,oi->num_points,st->brush.radius);
        st->brush.shape_axis_x = use_new ? oi->new_ax : oi->old_ax;
        st->brush.shape_axis_y = use_new ? oi->new_ay : oi->old_ay;
        st->mask = use_new ? oi->new_mask : oi->old_mask;
        st->bounding_rect = bounding_box_for_stroke(st);
        gpu_free_strokes(st, 1, milton->renderer);
    }
    list_refresh_bounds(l);
    Selection* s = milton->selection;
    if ( !s->active ) { s->region = s->region_orig = use_new ? op->new_region : op->old_region; }
}

b32
selection_undo_op(Milton* milton, bool* geometry_only)
{
    Selection* s = milton->selection;
    if ( s->undo.count == 0 ) { return false; }
    SelOp op = pop(&s->undo);
    if (geometry_only) *geometry_only = op.kind == SelOp_LIQUEFY || op.kind == SelOp_TRANSFORM;
    Layer* l = layer::get_by_id(milton->canvas->root_layer, op.layer_id);
    if ( op.kind == SelOp_REGION ) {
        s->region = s->region_orig = op.old_region;
    } else if ( op.kind == SelOp_LIQUEFY ) {
        liquefy_swap_geometry(milton, &op);
    } else if ( l ) {
        if ( op.kind == SelOp_DELETE ) {
            list_insert(l, op.items, op.n);
        } else if ( op.kind == SelOp_CUT ) {
            list_remove(milton, l, op.items2, op.n2);
            list_insert(l, op.items, op.n);
        } else {
            sel_op_apply_transform(milton, &op, false);
        }
    }
    push(&s->redo, op);
    milton->render_settings.do_full_redraw = true;
    return true;
}

b32
selection_redo_op(Milton* milton, bool* geometry_only)
{
    Selection* s = milton->selection;
    if ( s->redo.count == 0 ) { return false; }
    SelOp op = pop(&s->redo);
    if (geometry_only) *geometry_only = op.kind == SelOp_LIQUEFY || op.kind == SelOp_TRANSFORM;
    Layer* l = layer::get_by_id(milton->canvas->root_layer, op.layer_id);
    if ( op.kind == SelOp_REGION ) {
        s->region = s->region_orig = op.new_region;
    } else if ( op.kind == SelOp_LIQUEFY ) {
        liquefy_swap_geometry(milton, &op);
    } else if ( l ) {
        if ( op.kind == SelOp_DELETE ) {
            list_remove(milton, l, op.items, op.n);
        } else if ( op.kind == SelOp_CUT ) {
            list_remove(milton, l, op.items, op.n);
            list_insert(l, op.items2, op.n2);
        } else {
            sel_op_apply_transform(milton, &op, true);
        }
    }
    push(&s->undo, op);
    milton->render_settings.do_full_redraw = true;
    return true;
}

static void
sel_clear_auto(DArray<AutoOp>* stack)
{
    while ( stack->count > 0 ) {
        AutoOp a = pop(stack);
        sel_op_free(&a.op);
    }
}

void
selection_clear_redo(Milton* milton)
{
    if ( milton->selection ) {
        sel_clear_stack(&milton->selection->redo);
        sel_clear_auto(&milton->selection->auto_redo);
    }
}

void
selection_reset(Milton* milton)
{
    Selection* s = milton->selection;
    if ( !s ) { return; }
    liquefy_adopt_masks(milton);
    release(&s->liquefy_masks);
    release(&s->liquefy_edits);
    s->liquefy_dragging = false;
    sel_free_items(milton);
    s->region = s->region_orig = NULL;
    release(&s->temps);
    sel_clear_stack(&s->undo);
    sel_clear_stack(&s->redo);
    sel_clear_auto(&s->auto_undo);
    sel_clear_auto(&s->auto_redo);
    s->state = SelState_IDLE;
    s->armed = false;
    s->resume_lasso = false;
    free(s->bridges);
    s->bridges = NULL;
    s->bridges_serial = 0;
    s->input_rejected = false;
    s->overlay_precision_limited = false;
    s->pending = SelCmd_NONE;
    s->membrane_gesture = s->membrane_pending = false;
    reset(&s->lasso);
}

void
selection_finish(Milton* milton)
{
    liquefy_finish(milton);
    Selection* s = milton->selection;
    if ( s->active ) {
        sel_deselect(milton);
    }
    s->state = SelState_IDLE;
    s->armed = false;
    s->resume_lasso = false;
}

void
selection_prepare_history(Milton* milton)
{
    Selection* s = milton->selection;
    if ( s->active ) { sel_deselect(milton); }
    // An unfinished lasso is dropped, but the lasso tool stays active.
    reset(&s->lasso);
    s->state = SelState_IDLE;
}

