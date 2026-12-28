// SPDX-License-Identifier: GPL-3.0-or-later
static bool selection_frame_ready(Milton* m)
{
    auto* s = m->selection;
    if (!s) return true;
    return s->state==SelState_IDLE && !s->liquefy_dragging && !s->membrane_gesture && !s->membrane_pending;
}

static void selection_change_frame(Milton* m, u32 from, u32 to)
{
    auto* s = m->selection;
    if (!s) return;
    auto* world = m->canvas->infinite;
    auto project = [&](SelOp& op) {
        for (i32 i=0; i<op.n; ++i) {
            auto& item = op.items[i];
            if (op.kind == SelOp_TRANSFORM) {
                world->project(item.old_pts,item.num_points,item.old_radius,from,to);
                world->project(item.new_pts,item.num_points,item.new_radius,from,to);
            } else world->stroke(item.stroke,from,to);
        }
        for (i32 i=0; i<op.n2; ++i) world->stroke(op.items2[i].stroke,from,to);
    };
    for (auto& op : s->undo) project(op);
    for (auto& op : s->redo) project(op);
    for (auto& op : s->auto_undo) project(op.op);
    for (auto& op : s->auto_redo) project(op.op);
    s->bridges_serial = 0;
}
