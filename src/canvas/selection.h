// Marching-ants selection area that clips new strokes. Ctrl+T picks the working layer's strokes inside it
// (whole or split at the edge) for free transform; Delete removes them.
// All edits are recorded as history elements of type HistoryElement_SELECTION_OP.

#pragma once

struct Milton;
struct MiltonInput;
struct StrokeMask;

bool liquefy_active(const Milton* milton);
bool liquefy_target_valid(const Milton* milton);
u64 liquefy_refresh_deadline(const Milton* milton);
bool liquefy_finish(Milton* milton);
void liquefy_input(Milton* milton, const MiltonInput* input);

enum SelectionCommand
{
    SelCmd_NONE,
    SelCmd_ARM_LASSO,       // Activate drawing a new selection area
    SelCmd_DELETE,
    SelCmd_DESELECT,
    SelCmd_INVERT,
    SelCmd_TRANSFORM,       // Free-transform the strokes in the area, or apply the transform
    SelCmd_COMMIT,          // Enter: apply the free transform
    SelCmd_CANCEL,          // Esc: revert the free transform
    SelCmd_CLEANUP,         // Remove strokes on the current layer that opaque erasers fully cover
    SelCmd_FILL,            // Paint the area on the working layer with the current colour
    SelCmd_MEMBRANE_GROW,
    SelCmd_MEMBRANE_SHRINK,
};

struct Selection;

Selection*  selection_create(Arena* arena);

// Queue a command. It runs on the next update.
void        selection_command(Milton* milton, SelectionCommand cmd);
b32         selection_transform_active(Milton* milton);  // Free transform or lasso armed: Esc should cancel it
b32         selection_is_dragging(Milton* milton);

// Returns true if the selection consumed this frame's pointer input.
b32         selection_tick(Milton* milton, MiltonInput const* input);
b32         selection_lasso_armed(Milton* milton);
// Clip region for strokes started now, or NULL. Owned by the canvas.
StrokeMask* selection_region(Milton* milton);
const StrokeMask* selection_export_region(const Milton* milton);
bool        selection_export_bounds(CanvasView* view, const StrokeMask* region, Rect* bounds);
void        selection_clip_export(CanvasView* view, const StrokeMask* region, Rect bounds,
                                  v2i resolution, u8* pixels, v4f background, i32 first_row=0, i32 rows=-1);
void        selection_disarm_lasso(Milton* milton);  // Called when another tool is activated
// Cursor the selection wants at the pointer: 0 = none (normal tool cursor), 1 = lasso, 2 = regular arrow.
i32         selection_cursor(Milton* milton);
b32         selection_take_dirty(Milton* milton);  // True once after an edit that should trigger a save

// Undo/redo for HistoryElement_SELECTION_OP. Return false if there was nothing to do.
b32         selection_undo_op(Milton* milton, bool* geometry_only = nullptr);
b32         selection_redo_op(Milton* milton, bool* geometry_only = nullptr);
void        selection_clear_redo(Milton* milton);

// Drop all selection state (and op stacks). Used when a canvas is reset or loaded.
void        selection_reset(Milton* milton);
// Apply any pending free transform and drop the selection (before undo/redo).
void        selection_finish(Milton* milton);
// Apply any pending free transform before undo/redo, keeping the area and an active lasso.
void        selection_prepare_history(Milton* milton);

void        selection_draw_overlay(Milton* milton);
void        selection_warn_stroke_input(Milton* milton, b32 invalid_grid);
void        selection_warn_navigation_coordinate_limit(Milton* milton);
void        optimize_request(Milton* milton);
b32         layer_merge_down(Milton* milton);
b32         optimize_active();
void        optimize_draw(Milton* milton);

// Erased-stroke cleanup. Called after a stroke has been added to layer.
void        selection_auto_cleanup(Milton* milton, Layer* layer);
// Keep the automatic cleanup in step with stroke undo/redo. hist_pos is the history count that
// includes the eraser stroke's entry.
void        selection_auto_undo(Milton* milton, i64 hist_pos);
void        selection_auto_redo(Milton* milton, i64 hist_pos);

// Cutting eraser: split every stroke on the working layer along the path of cutter.
void        selection_cut(Milton* milton, Stroke* cutter);
