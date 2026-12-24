// Portions from upstream src/milton.cc. Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

transform_start(Milton* milton, v2i pointer)
{
    if (milton->current_mode != MiltonMode::TRANSFORM) {
        if ( !milton_set_zoom_at_screen_center(milton) ) { return; }
        milton_enter_mode(milton, MiltonMode::TRANSFORM);
        milton->transform->fsm = TransformModeFSM::START;
    }
}

void
transform_stop(Milton* milton)
{
    if (milton->current_mode == MiltonMode::TRANSFORM) {
        milton_leave_mode(milton);
    }
}

static void
transform_tick(Milton* milton, MiltonInput const* input)
{
    TransformMode* t = milton->transform;

    if (input->input_count > 0) {
        v2f point = v2l_to_v2f(input->points[ input->input_count - 1 ]);
        if (t->fsm == TransformModeFSM::START) {
            t->fsm = TransformModeFSM::ROTATING;
            t->last_point = point;
        }
        else if (t->fsm == TransformModeFSM::ROTATING) {
            // Rotate!
            const v2f center = v2i_to_v2f(milton->view->screen_size / 2);
            const v2f a = point - center;
            const v2f b = t->last_point - center;
            const f32 lena = magnitude(a);
            const f32 lenb = magnitude(b);
            if (lena > 0.0f && lenb > 0.0f) {
                const f32 cos_angle = clamp(DOT(b, a) / (lena * lenb), 0.0f, 1.0f);
                const f32 sign = orientation(center, t->last_point, point) > 0 ? -1.0f : 1.0f;
                // Near the center a tiny motion sweeps a huge angle; damp it inside a minimum radius.
                const f32 min_radius = 120.0f * milton->gui->scale;
                const f32 damp = clamp(min(lena, lenb) / min_radius, 0.0f, 1.0f);
                milton->view->angle += (milton->view->flipped ? -sign : sign) * acosf(cos_angle) * damp;
                t->last_point = point;
                gpu_update_canvas(milton->renderer, milton->canvas, milton->view);
            }
        }
    }
    if (input->flags & MiltonInputFlags_CLICKUP) {
        t->fsm = TransformModeFSM::START;
    }
}

static bool
brush_resize_active(Milton* milton, u32 now)
{
    RenderSettings* settings = &milton->render_settings;
    if ( milton->working_stroke.num_points > 0 ) {
        settings->brush_resize_pending = false;
        return false;
    }
    if ( milton->current_mode == MiltonMode::DRAG_BRUSH_SIZE
         || (milton->gui->flags & MiltonGuiFlags_SHOWING_PREVIEW) ) {
        settings->brush_resize_pending = true;
        settings->brush_resize_changed_at = now;
    }
    if ( settings->brush_resize_pending && (u32)(now - settings->brush_resize_changed_at) < 120 ) {
        return true;
    }
    settings->brush_resize_pending = false;
    return false;
}

static bool
