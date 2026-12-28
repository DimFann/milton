# Rendering limits and priorities

**P0 through P7 are complete.** See the P7 measurements below for remaining performance risks.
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

The [ten replay fixtures](tests/benchmark/README.md) include a broad rectangle
pressure sweep and a 64-layer opacity pair. The pixel comparison checks eight
fixtures in both precision modes. Export tests separately check the selection
clip against each backend's resolved image. Keep private drawings out of Git.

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
one tile replay. When the command budget permits, chains stay inline up to
4,096 total points with a maximum of 2,048 per contour. Multi-operation
pages keep these masks inline even when blur fields span multiple buffers.
Single-operation retries use separate coverage so a streamed stroke can
replace its command data safely. Both paths prepare the clipped polygon
in host memory.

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
until the new camera is ready. Coarse previews can fill remaining gaps
once the idle worker has published them.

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

## Image export

[Both backends](src/render/renderer_export.cc) use one global sampling phase
across overlapping tiles. Up to 3,072 pixels per side can fit a single tile
when the output stays within 4,194,304 pixels and device limits permit it.
OpenGL uses 256 source pixels of overlap and restores the editor display
once per export. Vulkan uses 28 pixels for edge filtering and computes
blur halos separately.

The [selection contour](src/canvas/selection/selection_export.cc) supplies
double-precision even-odd crossings at output pixel centers. OpenGL clears
scissored spans and Vulkan dispatches groups of up to 32 spans after
scaling, before readback. A failed Vulkan resolve can retry the affected
tile at native size with CPU resampling and clipping. The [pixel tests](src/tests/tests_export.cc)
compare against CPU clipping across seams, holes, transparency, fractional
scaling, widths 8,191 through 8,193 and a 3 by 65,535 image.

The [writer](src/persistence/image_writer.cc) supports 65,535 pixels per
axis. PNGs above 16,777,216 pixels stream row bands using stored DEFLATE
blocks, so allow about four bytes per pixel on disk. JPEG requires full
image storage and caps area at 134,217,728 pixels. The [progress bar](src/app/image_export.cc)
counts logical tiles once across retries and reserves its last step for
successful encoding, close and replacement of the destination.

On the 779-stroke bristle drawing at scale 73,629 and 2560 by 1369,
three alternating runs per build gave these median times in milliseconds
after one warm-up. Timings include readback and OpenGL view restoration,
and exclude encoding. Each run exported the full image then a triangular
lasso using the same bounds.

| Backend | Full at d021cc2 | Full now | Lasso at d021cc2 | Lasso now |
| --- | ---: | ---: | ---: | ---: |
| OpenGL | 1,658 | 836 | 2,861 | 847 |
| Vulkan | 122 | 75 | 124 | 72 |

The historical 18-second stall did not recur. In a separate synchronized
OpenGL trace, a warm tile needed under 1 ms for clipping and geometry
setup, 467 to 672 ms for drawing and about 2 ms for resolve and readback.
Replaying the editor after each tile added 0.9 to 1.2 seconds per tile.
With the editor worker active, restoration reuses the published display
and takes under 1 ms on the same drawing. The export itself still needs
its own full-resolution render.

## Navigation and liquefy previews

Run `milton_tests --profile-navigation opengl <path>` and repeat with
`vulkan`. The [profile](src/tests/navigation_profile.cc) pumps events in a
hidden window, tests a 20-frame combined zoom and rotation, and waits
for settled results. Times are in milliseconds. The first frame measures
submission through swap or flush. Settlement includes GPU completion.
Frame gaps include a 6 ms polling delay. The rest stage deliberately waits
at least 700 ms. Texture bytes count retained navigation images and
published strips and overviews, excluding active targets, transient scratch and driver
overhead. The cache budget also accounts for Vulkan frame metadata.

On the 779-stroke bristle drawing at 2560 by 1369, jumping from scale
16,777,216 back to 103,370 took 677 to 783 ms on OpenGL. The event pump
took at most 0.01 ms on that jump. The worker rebuilt an already cached
camera. [OpenGL](src/render/canvas_worker_snapshot.cc) now promotes an
exact complete frame of the same scene and reads pixels only for sampling
or saving. The same return took one frame, about 8 ms with GPU completion.
Vulkan took about 0.3 ms. Both backends prefer views closest in scale,
use linear filtering and keep older coverage visible at rotated corners.

The following maxima are sampled at the end of each stage on the same
camera path. The budgets run consecutively, so larger budgets can reuse
images from earlier passes. During continuous rotation and zoom, the
largest measured frame gap was 10.65 ms on OpenGL and 7.12 ms on Vulkan.

| Navigation budget | OpenGL retained textures | Vulkan retained textures |
| --- | ---: | ---: |
| 64 MiB | 53.5 MiB | 62.2 MiB |
| 128 MiB | 111.0 MiB | 80.2 MiB |
| 512 MiB | 217.9 MiB | 88.9 MiB |

After 200 ms at rest, Vulkan prepares [coarse previews](src/render/portable_overview.cc)
on a low-priority worker. The first covers approximately four times the
longer viewport dimension. A second fits distant paint when needed and
when coordinates permit. Both use 512 by 512 textures and reserve 2 MiB
of the navigation budget together. Previews never supply pixels for
sampling or export. The navigation profile reports preview availability
and coverage on the first screen-width pan.

The Vulkan [navigation margin](src/render/portable_margin.cc) stores four
edge strips including corners. After 600 ms at rest it can prepare up to
256 pixels per side within half the navigation budget and a 64 MiB cap.
The rest stage completed in 762 to 881 ms including the idle delay.
On this drawing, a 64-pixel pan inside a warm margin settled in under
1 ms. An uncached 320-pixel pan needed roughly 80 to 100 ms on Vulkan.
Cold OpenGL bristle pans can still take several hundred milliseconds
with the previous view visible. The [worker](src/render/canvas_worker_thread.cc)
renders dense bristles directly to avoid repeating tips per tile. Sharing
empty tiles would not reduce this work. Additional history checkpoints
would retain the same camera-specific pixels and compete with navigation
history without covering newly exposed areas.

[OpenGL](src/render/renderer_frame.cc) resamples after each scissored
liquefy dab. [Vulkan](src/integration/sdl3/compute_finish.h) combines up
to 32 inverse displacements before sampling and copies only the affected
rectangle after initialization. Its preview can stay sharper during
fractional drags. It uses the published center while cancelling idle edge
work. Tests check overlapping runs of 31, 32, 33 and 65 dabs, unaffected
pixels, release and undo. The final image uses committed geometry.

Fast Preview warps the last composite, including its existing blur. After
150 ms without motion it requests an exact image for light edits. A batch
overlapping 128 stroke bounds, four blur or opacity-smoothing bounds, or
a spectral blur defers this correction until release. An enabled layer or
merged-group blur on an edited layer does the same. These are conservative
cost estimates. Once triggered, deferral lasts for the rest of the gesture.
The geometry, masks and undo path are identical in both modes. A flattened
preview can temporarily distort untouched layers. Disable Fast Preview for
continuous stroke rendering.

At the saved 2560 by 1369 view of the private dense scene, a 70 px drag
edited 139 strokes. A forced pause correction took 698 ms on Vulkan and
554 ms on OpenGL in a single run. Adaptive preview skipped that pass on both
backends. Exact rendering still takes time on release. The benefit comes
from avoiding repeated corrections when the same drag continues.

## P7 completed - Extreme strokes and liquefy

[Stroke sampling](src/brushes/sampler.h) uses globally aligned blocks with
local pressure and spacing. A 300,001-stamp test covers the old 262,144
interval budget. OpenGL reuses a 16,384-segment index page across draws
without restarting blending or depth. The editor and MLT retain one stroke.
The 2,048-point pen input budget remains. Decoded paths and masks retain a
16,777,216-point resource guard. Large arrays still need contiguous memory
and older readers may reject strokes over 16,384 points.

[Liquefy](src/canvas/selection/selection_liquefy.cc) refines warped chords
using quarter, midpoint and three-quarter error samples with a target of
0.5% of radius or half a canvas unit, whichever is larger. Process up to 128
dabs per batch. Very long jumps still cost time proportional to their length.
Tests compare a 50,000 px jump with 200 packets, exercise undo and redo,
draw beyond the first GL index page and reload a masked 32,771-point path
with tilt and pressure. Both GPU preview suites check release and handoff.

### Validation on the development machine

- The 48-stage rectangle navigation run peaked at 7.74 ms between frames on
  Vulkan and 24.29 ms on OpenGL. Idle waits are included in elapsed timings.
- 63 merges produced identical pixels for 64 layers at 6.1% opacity within
  each backend and precision. The 8-bit versus 16-bit p99 RGB difference
  was 10 levels on OpenGL and 1 on Vulkan. Prefer high precision for repeated
  blending. Nested effects changed by at most one level after merging.
- Backend differences remain concentrated at some edges. Mask and bristle
  fixtures reached 205 and 134 levels at individual pixels, with p99 of 2
  and 10 respectively. The [comparison](tests/benchmark/parity.py) bounds
  mean, p99 and p99.9 separately. It does not require pixel identity across APIs.

### Dense editing and video stress measurements

Liquefy rejects untouched contours over the entire batch, indexes undo edits,
and invalidates each changed stroke once per batch. Vulkan coalesces pending
full-quality edits while the same camera is rendering. On the private dense
blur scene at scale 126710, 1,322 strokes changed. The median of three
geometry-only runs fell from 23.09 to 15.91 ms per eight input points.

The following runs force a synchronous render and readback for each of 16
edit batches, then render 16 translated flight frames without encoding.
Peak working set is sampled for the whole process in decimal GB, including
driver allocations. It does not measure dedicated GPU memory. Output traffic
excludes warm-up and internal driver transfers.

| Scene | API | Peak GB | Worst edit + render ms | Video mean / worst ms | Readback MB |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 layers | Vulkan | 0.39 | 15.8 | 14.2 / 15.5 | 184 |
| 64 layers | OpenGL | 0.17 | 25.2 | 18.2 / 20.1 | 184 |
| Nightmare | Vulkan | 2.03 | 110.3 | 101.0 / 109.4 | 449 |
| Nightmare | OpenGL | 0.22 | 507.0 | 432.8 / 498.2 | 449 |
| Dense blur | Vulkan | 4.09 | 555.6 | 458.6 / 520.0 | 449 |
| Dense blur | OpenGL | 0.36 | 630.3 | 381.7 / 713.3 | 449 |

Reusing the Vulkan flight workspace reduced dense peak working set from
6.33 GB and mean video frame time from 562 ms. Cancellation and completion
release it. Panning and returning to the original view matched fresh renders.

### Remaining performance opportunities

Full-frame blur replay dominates these synchronous runs. For interactive
work, keep the GPU warp preview available and settle on exact geometry
after release. Next, measure affected tile counts and filter footprints
during full-quality drags. Reuse unchanged layer prefixes only where all
source tiles and mask dependencies are still valid. Include the entire blur
halo to avoid seams. Track the dense Vulkan memory peak and slower mean
video time against OpenGL before retaining more cached surfaces.
