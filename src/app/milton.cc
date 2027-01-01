// Unity fragment group; keep includes in this order.
static bool gpu_begin_onions(Milton*);
static void gpu_end_onions(RenderBackend*);
static void gpu_clear_onions(RenderBackend*);
static bool gpu_prepare_selection(Milton*,bool);
static bool render_portable_canvas(Milton*, i64);
#include "milton_tools.cc"
#include "milton_strokes.cc"
#include "milton_view.cc"
#include "infinite_canvas.cc"
#include "milton_lifecycle.cc"
#include "milton_navigation.cc"
#include "milton_flight_path.cc"
#include "milton_transforms.cc"
#include "milton_input.cc"
#include "canvas/editor_scene.cc"
