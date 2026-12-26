# Rendering limits and priorities

**Current priority** is P5, GPU export masking and progress validation.
Isolated merges now use MLT version 20. Keep a copy when sharing drawings
with older builds. Extended mask chains and strokes with more than 2,048
points can also exceed older reader limits.

## GPU-first plan

Assume a working GPU. Keep pixels on the device through painting, masking,
filtering, compositing, preview and export scaling. Use the CPU for document
edits, precise geometry preparation, scheduling and file I/O. Read back only
what a consumer needs. Preserve the existing CPU renderer for correctness
checks and emergency recovery. Defer CPU-only performance work and vendor
extensions until profiling identifies a need.

| Order | Deliverable | Why now |
| --- | --- | --- |
| P5 | Apply export masks on the GPU and test failure handling | Lasso clipping still runs on the CPU. |
| P6 | Investigate navigation stalls and preview quality | Check extreme zoom transitions, memory pressure and warp boundaries. |
| P7 | Improve extreme stroke and deformation sampling | Address shared editing limits separately from renderer throughput. |

### Where to share code

Keep document and brush semantics, ordered compositing operations, canvas
coordinates, dirty bounds, filter dependencies, cache validity and export
progress in the framework. Each backend reports its available resources and
chooses tile sizes, draw batches and synchronization. A logical tile may use
several physical passes. Keep resource handles and shader layouts private.

| OpenGL strengths to retain | Vulkan implementation |
| --- | --- |
| Double-precision polygon clipping and stencil coverage | Share clipping. Use compute coverage tiles for complex masks. |
| Canvas-aligned tile reuse, local history patches and visible work first | Reuse the same invalidation rules with GPU images, bounded submissions and fences. |
| Geometry batches and scissored draws | Bin segment runs, rectangle sweeps and point samples by affected workgroup. |
| Cascaded blur and specialized large kernels | Use separable compute passes and reuse intermediate pigment data. |

Keep Vulkan independent of an OpenGL context. Keep OpenGL usable without
Vulkan. Share algorithms when outputs and costs agree. Document any deliberate
difference with a pixel comparison and a timing or memory measurement.

### Stroke and fill replay

| Path | OpenGL reference | Vulkan implementation |
| --- | --- | --- |
| Round pen, primitive outlines and eraser | Segment distance, pressure extended into caps, feathered opacity ceiling | Evaluate the same quantities in compute, then apply color or attenuate alpha once per stroke. |
| Bristle and speckle maps | Batch tips, blend each strand separately, resolve isolated strokes once | Upload one master path and tip table. Bin runs of up to four segments per tip. Small brushes share master bins and expand tips in the shader. Circular and elliptical tips use four subpixel samples. |
| Rectangle and rounded rectangle | Sweep the tip, apply feathering and a corner distance | Keep the continuous sweep, pressure ramp and rotated bin rejection. Use the sampled path for tiny rectangles and double-precision clipping for extreme projections. |
| Solid fill, selection fill and masked strokes | Stencil parity at fragment centers, reused across passes | Cache complex coverage across filters and paint pages. Test small contours inline, compare rectangles directly and skip edge blocks by height. Clip only the raster request. Inversion and parent masks still apply. |
| Cut | Editor vector edits remove geometry before drawing | Replay the edited scene. The framework's separate raster cut clears covered pixels. |
| Gaussian blur, pigment blur and opacity smoothing | Draw a pressure mask before the filter pass | Reuse stroke coverage, including the round cap profile. Suspend the affected bins and their read margin. Preserve the separate pigment calculation. |

The editor enables continuous paths and center sampling in the scene adapter.
Standalone stamp tools retain their spacing and integer mask convention.
Extreme coordinates beyond the float projection budget still use the sampled
clipper. Rotating elliptical tips interpolate the axis locally, so exact edge
agreement with OpenGL's subdivided rotation is not guaranteed.

Both editor backends run FXAA after composition. Compare display captures
or exports to assess final edge quality. Eyedropper readback is unfiltered.
Vulkan also checks other channels when green misses a color or alpha edge.
At high precision, dithering before the Vulkan edge pass can move a pixel
across a contrast threshold when cached strips have different origins.

#### Dense bristle baseline

A 779-stroke scene with 603 masked strokes and 49,796 tips at 2560 × 1369
on an RTX 5080 produced these five-run medians in milliseconds. The saved
camera scale is 381261. Vulkan includes completion of the first replay
at each camera, OpenGL uses direct rendering through glFinish. Both use
high precision. The saved view excludes device setup and the preview fade.

| Zoom relative to saved view | Vulkan before tuning | Vulkan | OpenGL |
| --- | ---: | ---: | ---: |
| 10.36× | 370 | 64 | 375 |
| 1.64× | 400 | 96 | 322 |
| Saved | 375 | 110 | 254 |
| 0.39× | 270 | 110 | 119 |
| 0.19× | 323 | 77 | 92 |
| 0.044× | 442 | 51 | 77 |
| Maximum zoom out | 771 | 47 | 73 |

At overview scales, [binning](src/integration/sdl3/compute_segments.inl)
can schedule each tip of a dense stroke in its own workgroup. Keep the
two full-precision coverage values per pixel and tip through the ordered
blend, including the opacity ceiling. Scratch is capped at 96 MiB per
compute canvas for these jobs. Overflow stays in the inline GPU path.
Dense unfiltered views use 512-pixel cores so multiple workers can prepare
the same viewport concurrently. Changing the tile origin affected at most
167 of 14,018,560 channel values per comparison, by at most 3 out of 255.

The presenter shares [compute pipelines](src/integration/sdl3/compute_pipelines.h)
across replay and export on its device. Initialization starts alongside
file loading. The driver controls reuse across processes. On the first
instrumented launch the saved preview appeared at 607 ms and the live
canvas was ready at 1,487 ms. Subsequent fresh processes reached the live
canvas at a median of 599 ms. With minimum animation enabled, allow 600 ms
from preview presentation before the 200 ms fade.

### Cross-backend validation

Use the same device, precision, drawing and camera path. Measure first preview,
first complete GPU frame, settled zoom, input latency and export completion
separately. Time readback where required and exclude animation delays from GPU
timings. Require zero CPU raster retries for supported scenes. Exercise
Vulkan with OpenGL disabled and distinguish deliberately forced recovery.

- [ ] Turn the local deep-zoom, nested blur and broad rectangle pressure
  workloads into repeatable synthetic comparisons. Keep private MLT files
  out of the repository. Set tolerances per effect for both precision modes,
  including masks, blending, bristles, transparent edges and exports.
- [ ] Measure accumulated rounding with repeated fractional opacity in the merge
  fixtures, especially on RGBA8 OpenGL surfaces.
- [ ] Measure peak GPU memory, cache eviction, transfer volume and worst
  frame gaps under sustained edits, many layers and video export. Compare
  against each backend's own baseline and OpenGL navigation latency.

## Merge Down

[Merge Down](src/canvas/selection/selection_erase.cc) appends compatible
paint directly. When effects need isolation, a [flat program](src/canvas/merge_program.cc)
keeps one editable stroke store. Both backends use the same order of operations.
A long one-sided chain can reuse one temporary level. A balanced tree needs
logarithmically many live levels. Each OpenGL level uses three scratch textures.
Vulkan uses local storage for the first nine entries and GPU scratch for the rest.

The old 64-level and 4,096-record checks apply only when validating legacy
files. [MLT version 20](milton_file_format.md) stores operation spans and
stroke references. Loading earlier files compiles the program in memory.
The [merge tests](src/tests/tests_tile_merge.cc) cover both accumulation
directions and a balanced 4,096-layer case.

Real filter work and overlapping paint still cost time. The GPU workspace
and filter margins below apply to merged layers as well.

## Tile planning and recovery

Both renderers [walk dependencies](src/canvas/tile_plan.h) from the output
back through the paint order. Only a filter's intersection with the current
read region expands that region. They validate the unchanged prefix using
OpenGL's content revisions or the framework's immutable stroke references.
OpenGL keeps inclusive world bounds and lower-layer tile dependencies.
Vulkan projects into half-open pixel bounds and applies the workspace limit.

OpenGL checks queued input during dependency traversal, geometry preparation
and drawing. An interrupted tile stays unpublished. Worker contexts inspect
the cancellation generation without pumping UI events. Vulkan queues first
frames, resizes and background changes on the replay worker. A new request
supersedes idle margin work. If worker launch fails, the UI can still finish
the request synchronously. When no preview or previous texture is available,
the presenter clears to the requested background while waiting.

On the 779-stroke scene at 2560 × 1369, two warm Vulkan runs without an
embedded preview returned from the initial foreground draw in 5 ms each,
down from 70 and 74 ms. Completion including readback and capture took
127–128 ms, compared with 128–129 ms before. Vulkan captures were byte-identical
at scales 232617, 465234 and 116308 before and after scheduling changes.
Cold driver initialization can still add time to the first completed frame.

Vulkan pages command overflows and halves dense bins. Allocation and mapping
failures get one retry after draining outstanding work. Persistent allocation
pressure allows two subdivision levels before [local CPU recovery](src/integration/sdl3/tile_recovery.h).
Command and workspace splits can reach 32 pixels per axis. Cancellation
skips recovery. Read [last_failure](src/integration/sdl3/tile_diagnostics.h)
after the worker joins for the reason, camera, revision, world and output
bounds, input margin, elapsed time, command bytes, peak per-bin references,
encoded mask points and filter count. The log records the action taken.
A frame-wide allocation failure can still require CPU replay.

For a single visible root layer without layer effects, Vulkan can save
uncomposited paint in a full-precision GPU buffer (up to 64 MiB) when
filters are present or the scene has at least 256 strokes. Subsequent
edits replay the suffix. Brush filters can reuse this snapshot when all
their taps fit inside the viewport. Otherwise the dirty area replays
normally. A changed prefix or camera invalidates the snapshot. Only
a completed render without CPU recovery can replace the saved paint.

### Mask coverage and fill bounds

[OpenGL](src/render/renderer_strokes.cc) splits stencil fans into pages of
65,536 vertices. Each continuation repeats the origin and previous rim
vertex so the original triangles toggle parity exactly once. Chains over
eight levels alternate stencil bits.

[Vulkan](src/integration/sdl3/compute_masks.inl) streams up to 8,192 edges
per compute pass. One 32-bit word per padded tile pixel holds 31 chain
results and one unfinished parity bit. A full set of slots starts another
paint page with the layer stack intact. Identical chains reuse their slot
through filter dispatches and compatible subsequent pages. The cache lasts
one tile replay. Ordinary chains up to 2,048 total points stay inline when the command budget permits. Page retries can stream smaller chains too. Both paths still
prepare the clipped polygon in host memory.

Keep [fill geometry](src/canvas/selection/selection_transform.cc) in canvas
coordinates. Clipping during rendering must preserve enclosing polygons,
offscreen holes and self-intersections. The editor and MLT support up to
1,024 mask levels. [Full-mask tests](src/tests/tests_mask_fill.cc) compare
export before panning, zoom, undo, redo and reload on both backends.

## Blur dependencies across tiles

Vulkan and CPU [kernels](src/brushes/composite.h) reach 512 pixels.
[Sampling margins](src/canvas/raster.h) follow the longest layer path.
The Vulkan planner follows layer effects and nested dependencies up to
928 pixels where the workspace permits. Each layer reserves a separate
320-pixel margin for local brush history and expands it where an individual
kernel needs more input. Long chains outside the shared pass can still
approximate distant contributions. Tiles fit by padded pixel area, allowing
rectangular cores to share the buffer budget across both axes. Spectral
filters already on the shared grid do not reduce native tile capacity.
The CPU reference retains a 512-pixel
combined margin. OpenGL walks intersecting footprints backwards and
can split a 256-pixel output tile into 128- or 64-pixel pieces with
the same input padding before falling back to synchronous replay.

**Vulkan shared blur fields.** Root layers and merged groups can use a
[shared compute pass](src/integration/sdl3/compute_blur.inl) for mixed
Gaussian and spectral brush runs. With kernel support of at least 64
pixels the threshold is four strokes, over 512 pixels of combined
support or a kernel wider than the local 320-pixel margin. A lone
qualifying stroke stays on the native path when its taps fit the available
margin. Deep stacks can use a field even for one oversized brush.
Runs with 16 to 63 pixels of support qualify when their projected
bounds share an overlap, their estimated four-sigma spread exceeds 320
pixels and the combined domain fits the 750,000-pixel grid at native
resolution. Overlapping runs with at least 32 pixels of support also
qualify when their summed support exceeds the 320-pixel local margin
and the individual input fits that grid. These compact runs can share
a larger domain across layers.
A mask change separates fields.
The final pass reapplies the mask in native coordinates. Pigment changes
are accumulated after spectral decoding. Each root replays its children
in merge order up to the last captured filter. A retained accumulator stays available to later filters. Native
replay applies each contribution at the original layer depth.

The pass evaluates the ordered strokes on a shared grid. Compact narrow
runs start at native resolution. Broad runs use a lower resolution.
It records the filtered premultiplied color and the fraction of the original
input replaced by each run. Tiles reconstruct that contribution over their
native-resolution paint. The field can be reused across pan strips and
edits after the run. It is rebuilt on zoom or when its input changes.
The grid is approximate, with 96 MiB per field buffer and up to 2,048
offscreen pixels per side. If the grid cannot keep four samples per
kernel radius, the planner retries with minimum support of 64, 128, 256
and finally 321 pixels. Finer strokes return to local replay and still
contribute to subsequent fields in paint order. Field construction reserves
two local slots for color and weight. Deep accumulators spill into the
same GPU scratch storage as ordinary layer replay. The planner accounts
for that storage when choosing the grid. When the runs need multiple
buffers, construction and replay resume at binding boundaries with the
stack intact. The buffers remain resident together for reuse. Allocation
pressure can still return a chain to native replay.

**Tile workspace.** Spectral brushes reserve five pigment planes for the
largest active filter rectangle including its taps. Conversion runs just
before horizontal filtering so pending brushes can share those planes.
Root layers can use that buffer for the layer stack on tiles without a
local spectral pass, leaving the shared fields available for sampling.
For wide halos on up to four levels of nested groups without spectral
brushes or shared fields, Vulkan can distribute full-precision layer
state across idle field, pigment and paint buffers. This keeps more output
pixels per tile and reduces repeated reads across the margins. Each of
the four work buffers can retain up to 121 MiB. Allocation failures
trigger subdivision before local recovery. Deeper stacks still use the
single-buffer layout and may have less room for margins.

**Wide Gaussian brushes.** For blur and opacity smoothing with at least
128 pixels of support, Vulkan evaluates every input tap at a grid of
output positions spaced 4, 8 or 16 pixels apart. It keeps at least 32
intervals per radius. Native pixels interpolate the premultiplied result
before applying the full-resolution brush mask. This approximation also
applies to export. Spectral filters, layer effects and the shared blur
field pass retain their original sampling. Compare against a full
convolution at tile boundaries and partial workgroups when changing it.

**Checks and remaining cases**

The Vulkan tests compare stacked box filters of 480 and 640 pixels of
combined support with the analytical convolution. They also compare
translated exports of masked, mixed and repeated filters at different
scales. The OpenGL tile test compares split pieces with full replay.
Use settled images for these checks. Measure navigation previews separately.

For the dense blur regression, run `milton_tests --profile-blur-zoom vulkan <path>`
and repeat with `opengl`. Use a local copy of `20261205_221204.mlt` saved
at scale 4,449 or 14,915 with a 2560 by 1369 viewport. The read-only benchmark uses
the saved camera, high precision and a 2 GiB navigation budget. It times
each zoom after the previous redraw settles. The final return to the
saved view measures cache reuse separately. These timings exclude the
opening animation. Compare medians across three runs. The synthetic
interleaved-filter test in `--vulkan-only` also checks padded pixel work
independently of hardware speed.

At scale 4,449, partitioning reduced the median settled Vulkan redraw
from 5,956 to 83 ms on the development machine. OpenGL took 78 ms.
At 1.25x zoom, Vulkan went from 5,175 to 65 ms with the larger workspace
and sampled opacity smoothing. At 0.25x Vulkan still took 216 ms against
93 ms for OpenGL. Timings vary by GPU.

On the merged 2,905-stroke scene in `20261204_123943.mlt` at scale 61,382,
the median first Vulkan replay fell from 324 to 182 ms. An uncached return
near the same zoom fell from 298 to 181 ms against 90 ms on OpenGL. At
twice the saved magnification, Vulkan fell from 1,374 to 187 ms. The
planner processed 17 million padded native pixels there, down from 175
million. Published pan strips can now cover the first zoom-out preview
until the new camera is ready. A large zoom can still expose uncached
areas beyond the available strips.

On `tests/benchmark/TEST_nightmare.mlt`, sharing overlapping medium
kernels reduced Vulkan half-zoom replay from 624 to 88 ms and padded
native work from 36.6 to 8.5 million pixels. OpenGL now publishes one
progressive bristle preview before finishing geometry on filtered scenes.
This avoids replaying the filter stack for each batch of tips. Median
first replay fell from 2,862 to 283 ms across three runs on the same GPU.

The Vulkan-only suite forces one run per page across a retained parent,
a deep child and masked spectral filters. It compares translated crops
with single-buffer results. For visual checks use the [replay fixtures](tests/benchmark/README.md)
at 2× and 4×, then 0.8× and 0.5×. A jump from 4× to 0.8× exposes
uncached pixels on both renderers. Compare the same 937 × 505 crop at
1053 × 563 output with 512 and 2048 pixel tile edges to isolate fractional
sampling seams from differences between the two blur kernels.

On the development GPU the 512-pixel tiled export of the merged effects
scene matched the separate layers exactly on OpenGL and within one
8-bit level on Vulkan. The two backends still differ in blur falloff.
Across the tested fractional crops, 99% of Vulkan samples along internal
tile edges were within two levels of a single tile. Isolated pixels on
the mixed scene differed by up to 21 levels near the joins.

With the same checked-in cameras before and after field paging, parallel
tip jobs reduced the farthest Vulkan overview from 91 to 18 ms on
`TEST_bristles.mlt` and 78 to 28 ms on `TEST_nightmare.mlt`.[^bristle-half-zoom]

[^bristle-half-zoom]: At half zoom, median Vulkan replay on `TEST_bristles.mlt`
    rose from 43 to 46 ms across seven runs on the development GPU.

## Oversized strokes and command pages

Vulkan processes dense cells in 8,192-dab continuations. Maximum
coverage survives each continuation so translucent paint blends once.
Broad rectangle strokes can use 64-pixel bins and skip redundant spans
within a stroke. The 64 MiB transfer limit applies per page. Vulkan first
splits between operations. When one stroke still exceeds the budget,
[stroke paging](src/integration/sdl3/compute_stroke_pages.inl) streams
up to 8,192 dabs or segments per upload. A separate compute pipeline
uses the existing scratch planes for coverage and the intermediate
bristle result. Each tip finishes in paint order. Only the final page
applies the mask and starts any dependent filter. Cancellation discards
unfinished work. Framework users supply the additional shader through
`ComputeCanvas::set_stroke_shader` before rendering. Milton supplies it
automatically and creates its pipeline on first use.

The [Vulkan tests](src/tests/tests_stroke_pages.cc) cover both sides of
the continuation and upload boundaries, masked filters, cancellation
and retry. A 2,097,142-dab translucent stroke exceeded the production
limit and completed in 256 GPU pages with the expected alpha and no
CPU recovery. Scratch or allocation pressure can still require smaller
tiles or local recovery.

## Remaining work in priority order

### P5 — Finish GPU export masking and validate progress

[Both backends](src/render/renderer_export.cc) scale overlapping tiles on
the GPU with a shared crop and sampling phase. Output dimensions can reach
65,535 per axis. PNGs above 16,777,216 pixels stream row bands using stored
DEFLATE blocks, so allow about four bytes per pixel on disk. JPEG still
requires full-image storage and caps area at 134,217,728 pixels. The
[writer](src/persistence/image_writer.cc) replaces the destination after
successful finalization. Selection clipping still runs on CPU per band.
OpenGL includes 256 source pixels at internal tile borders.

- [ ] Profile OpenGL export on dense bristle scenes. At scale 73629 the
  779-stroke scene took 18 s for a 2560 × 1369 OpenGL export including
  view restoration, versus 71 ms for Vulkan offscreen rendering. The previous
  build also exhibited the stall. Time geometry preparation, readback and
  restoration separately before changing the export path.
- [ ] Apply lasso coverage in output coordinates on the GPU before
  readback. Compare fractional crops, transparent edges, long narrow
  outputs and dimensions around 8,192 pixels and the encoder area limits.
- [ ] Exercise progress during tile retries, slow encoding and failed
  finalization. Check that each tile counts once, progress never moves
  backwards and failure never shows completion. The [writer tests](src/tests/tests_ui.cc)
  already cover preserving the previous file on replacement failure.

### P6 — Check navigation stalls and liquefy preview boundaries

The Vulkan [navigation margin](src/render/portable_margin.cc) stores four
edge strips including corners and reuses the existing center. After 600 ms at rest,
it can prepare up to 256 pixels per side within half the navigation budget
and a 64 MiB cap. Rotated and mirrored samples are checked against
fresh renders. Liquefy dispatches and copies the affected region per
32-dab batch after initializing the destination.

- [ ] Trace the OpenGL frame gap when jumping from scale 16,777,216
  to 103,370 after settled zooms on a dense drawing. Separate event-loop
  stalls from waiting for background work. Check cached resolution
  selection and filtering during continuous zoom and rotation.
- [ ] Measure pan redraws, idle work and GPU memory at navigation budget
  thresholds. Evaluate shared empty tiles and intermediate history
  checkpoints only if cold reconstruction remains expensive.
- [ ] Compare Vulkan with [OpenGL's scissored warp](src/render/renderer_frame.cc)
  during overlapping liquefy drags crossing the 32-dab boundary. Verify
  untouched pixels stay unchanged throughout the drag and after undo.

### P7 — Preserve detail in extreme stroke and liquefy edits

[Stroke sampling](src/brushes/sampler.h) subdivides long segments into
blocks using local pressure and tip spacing. The extreme projection guard
allows about 262,144 intervals. [Liquefy](src/canvas/selection/selection_liquefy.cc)
can add detail beyond the ordinary 2,048-point input budget, up to 16,384
points in one edited stroke. Sparse moves allow up to 16,384 steps.
These guards can still reduce detail in exceptionally large deformations.

- [ ] Subdivide by geometric error, process large moves incrementally and
  split saturated stroke storage while retaining one logical stroke. Compare
  sparse and dense input, preview and committed geometry, undo and reload.
