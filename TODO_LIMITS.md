# Rendering limits and priorities

**Current priority** is removing the remaining dependency on merge history
for isolated effects. Plain paint now compacts into a single editable layer.
The sections below distinguish implemented behavior from open work.
Keep copies when sharing edits with older builds. Extended mask chains and
strokes with more than 2,048 points can exceed their MLT reader limits.

## GPU-first plan

Assume a working GPU. Keep pixels on the device through painting, masking,
filtering, compositing, preview and export scaling. Use the CPU for document
edits, precise geometry preparation, scheduling and file I/O. Read back only
what a consumer needs. Preserve the existing CPU renderer for correctness
checks and emergency recovery. Defer CPU-only performance work and vendor
extensions until profiling identifies a need.

| Order | Deliverable | Why now |
| --- | --- | --- |
| P0 | Compact merges and render existing merged files efficiently | OpenGL still bypasses tile caching for isolated groups. |
| P1 | Share tile planning, invalidation and GPU recovery | Keep a single expensive tile from stalling opening, drawing or navigation. |
| P2 | Preserve complete masks and fills at any zoom | Fix selection correctness and remove the stencil limit from the document. |
| P3 | Resolve blur dependencies across tiles | Both renderers need this for accurate previews and seamless tiled exports. |
| P4 | Stream dense strokes on the GPU | Remove the remaining Vulkan command limits using the P1 retry path. |
| P5 | Export in tiles with progress | Reuse the same masks, filter dependencies and GPU scheduling as the editor. |
| P6 | Reduce navigation and liquefy preview work | Spend the cache and GPU budget on newly exposed or changed pixels. |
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
| Geometry batches and scissored draws | Keep adaptive dab bins and dispatch only affected workgroups. |
| Cascaded blur and specialized large kernels | Use separable compute passes and reuse intermediate pigment data. |

Keep Vulkan independent of an OpenGL context. Keep OpenGL usable without
Vulkan. Share algorithms when outputs and costs agree. Document any deliberate
difference with a pixel comparison and a timing or memory measurement.

### Measure from P0 onward

An instrumented Windows startup run used the two reported MLT drawings at
2,528 × 1,337 and standard precision. The desktop reduced the requested
window size before first presentation. Previously that cancelled the preview
and Vulkan took 1,893 and 698 ms respectively from the first update to
presentation. Accepting the initial size change kept replay asynchronous.
Across three repeats the largest observed **subsequent** Vulkan frame gap
during opening was 33 ms and neither document used CPU tile recovery.
Do not infer GPU throughput from the fade duration.

The 8,200 × 2,052 streamed export of the second drawing decoded successfully
on each backend. Mean absolute channel differences between the two exports
were 1.56 red, 1.05 green, 1.50 blue and zero alpha in 8-bit units. This is
a comparison on one crop. A wider range of filters and transparent edges
still needs reference coverage.

- [ ] Record both backends on the same hardware, drawings, camera path and
  precision. Include the two reported MLT workloads when available and
  portable synthetic fixtures for regression tests. Keep private files out
  of the repository.
- [ ] Time first preview, first complete GPU frame, settled redraw after each
  zoom, input-to-display latency and export completion. Record peak GPU memory,
  cache hits, bytes transferred and fallback reasons. Separate preview speed
  from completed rendering. Compare each backend with its own baseline and
  use OpenGL's responsive navigation as the Vulkan target.
- [ ] Require zero CPU raster retries for supported workloads. Compare both
  renderers against reference pixels at tile boundaries and after edits.
  Exercise Vulkan with OpenGL disabled. Track forced recovery tests separately.

## Merge Down today

[Merge Down](src/canvas/selection/selection_erase.cc) appends compatible
upper paint directly. Loading MLT also collapses ordered plain groups and
removes redundant neutral wrappers. The existing undo reset remains.
Tests cover 1,000 plain merges and compare isolated erasers, effects,
opacity, nested merges, export and reopened files against reference pixels.

| Trigger | Behavior |
| --- | --- |
| Ordinary full-opacity source-over paint without effects | No new group or extra surface. Further compatible merges remain flat. |
| An operation needs isolated input | The result keeps groups. OpenGL uses GPU replay with three temporary textures per active depth. Keep this path until grouped tile rendering matches pen, eraser and blur previews exactly. |
| More than nine live Vulkan stack entries | Additional layers spill to GPU scratch planes. Small cores preserve space for deeper stacks. Depths 7, 8, 9 and 64 are tested. |
| A non-append merge would exceed depth 64 or 4,096 groups before compaction | The editor still refuses it. The current recursive reader and renderer need bounds. A flat operation format is still needed to remove both checks safely. |

## P0 — Compact Merge Down into one editable layer

**Target** — keep one stroke store and one ordered list of drawing operations
per layer. Eliminate persistent parent/child groups, per-merge wrappers and
fixed merge-depth limits. Preserve infinite zoom, transparent exports and
stroke editing. Do not bake the drawing into a fixed-resolution bitmap.

### What can be collapsed

For ordinary source-over paint on layers at full opacity without effects,
append the upper paint after the lower paint. Coalesce adjacent compatible
paint ranges. Repeating this operation on plain layers should leave **one
paint range, zero groups and zero intermediate surfaces**. Keep stroke IDs,
order, pressure, masks and brush data. Check rounding in both precision modes.

Some artwork needs an isolation boundary. Consider blue paint below red
paint with an erased hole. The hole must show blue. Replaying the eraser
directly on the combined strokes would erase blue too. Similarly, applying
50% layer opacity to each of two overlapping strokes changes their overlap.
An upper-layer blur must never sample the lower layer. A single undifferentiated
stroke list cannot preserve these cases in general.

### Implementation order

1. [ ] **Reproduce and measure.** Build consecutive and balanced merge
   fixtures. Log backend, fallback reason, group depth, group count, draw
   time and peak scratch memory. Capture reference pixels before every
   merge. Until migration ships, surface the projected limit in the existing
   localized confirmation and distinguish depth and count refusals.
2. [ ] **Compile old drawings on load.** Walk existing groups iteratively in
   paint order. Emit a flat sequence of operations referencing stroke ranges
   and temporary results. For example, draw lower paint, draw upper paint and
   erasers on transparency, apply upper effects and opacity once, then
   composite upper over lower. Apply later strokes to that combined result.
   Discard identity operations and redundant isolation only where equivalent.
   Use the same compiler for both merge inputs and for old MLT files.
3. [ ] **Render the flat sequence on both GPUs.** Start with the common
   paint range and reuse existing reference renders for comparison. Restore
   OpenGL tile reuse for merged layers. Keep simple Vulkan operations in one
   dispatch and split deeper scopes into bounded compute passes. Resolve isolated results
   per tile with the required filter margins. Release each temporary after
   its last use. Schedule independent inputs to minimize live textures while
   preserving composite order. Subdivide or recompute GPU tiles under
   memory pressure. Never allocate one full canvas per historical merge or
   encode logical depth in a fixed shader stack.
4. [ ] **Make compaction canonical.** On merge, concatenate compatible
   ranges directly and retain only necessary operations for complex inputs.
   Use chunked storage to avoid repeatedly copying the accumulated drawing.
   Reclaim obsolete group and history data when snapshots release it.
   Preserve cross-range selection, transform, liquefy, erasing and new
   paint. Invalidate only affected cached results when editing. Keep the
   existing undo policy separate from this change.
5. [ ] **Persist and migrate safely.** Version the MLT layer record for the
   flat sequence. Validate byte lengths, ranges, references and resource
   use. Keep legacy reader safeguards. Save without rebuilding a group tree.
   Retire the old merge checks once editing, both renderers, CPU replay and
   save/reopen support the new representation. Never silently discard effects
   or overwrite a source file during migration.

**Acceptance tests**

- [ ] Exercise 7, 8, 9, 64, 65 and 1,000 consecutive merges and a balanced
  4,096-layer fixture exceeding the old group-count limit. Include merging
  in both directions relative to the accumulated result and adding paint
  between merges. No depth refusal or depth-triggered CPU replay.
- [ ] Compare a plain merged drawing with the same strokes created on one
  layer. Check operation count, file size, GPU time and memory at fixed
  stroke count. No metadata or redraw cost proportional to past merges.
- [ ] Compare before/after pixels, transparent 2x exports and reopened files
  for erasers, preserve opacity, fractional opacity, masks, fills, nested
  blur, spectral blur and opacity smoothing. Test edits after reopening.
  Include seam checks, rotated views, large coordinates and both precision
  modes. Start with the [existing merge tests](src/tests/tests_tile_merge.cc).
- [ ] Load existing deep MLT drawings directly and verify Vulkan stays active
  without requiring the user to merge again. Test malformed records and
  failed saves. Track unavoidable effect work separately from merge overhead.

## Remaining work in priority order

### P1 — Share tile planning and recover on the GPU

Vulkan pages commands and subdivides overflowing tiles down to 32 pixels
per axis. [Local recovery](src/integration/sdl3/tile_recovery.h) rasterizes
only a failed region on the CPU and uploads it to the existing GPU image.
A forced failure test checks the recovery count. Whole-view failures can
still require CPU replay. OpenGL can revert to full GPU replay when its
tile workspace or dependency limits are exceeded.

Wheel navigation now retraces exact integer scales on both backends.
Vulkan can restore a completed image after the pivot moves if the
projection, dimensions, document and background still match.

For a single visible root layer with brush filters and no layer effects,
Vulkan can save the uncomposited paint in a full-precision GPU buffer
(up to 64 MiB). Subsequent pen and eraser edits replay only the suffix
after the saved strokes. A changed prefix, a new filter or a different
view requires normal replay. Only a completed render without CPU recovery
can replace the saved paint.

- [ ] Extract the common tile requests from P0. Track world bounds, required
  input margins, edit revision and camera. Prioritize live input and visible
  tiles over background margins. Reuse OpenGL's completed-tile publication
  and Vulkan's bounded queue. Keep the last valid image during work, discard
  stale results and avoid mixing incompatible revisions. Test undo of a
  selection move or liquefy edit without invalidating distant tiles.
- [ ] Return structured failure reasons. Record tile bounds, command bytes,
  peak dab count, mask size, filter count and elapsed time. Keep cancellation
  distinct from failure. Preflight scene-wide failures before submitting tiles.
- [ ] Retry the affected region on the same GPU. Reclaim idle resources,
  reduce tile size, page commands or split passes according to the cause.
  Preserve required input margins. Bound retries and yield between batches.
  If no valid GPU path remains, log why and isolate CPU recovery to the
  affected region where possible. Reserve whole-frame recovery for global
  failures. Test local overflow, allocation failure, cancellation and recovery
  on the next edit. Verify unaffected GPU tiles are retained.

### P2 — Rasterize complex masks once

[Shared clipping](src/canvas/clip_polygon.h) retains the full source
polygon. Vulkan clips in double precision before float conversion. Adjacent
strokes sharing a mask reuse its encoded geometry and GPU coverage within
a pass. OpenGL alternates stencil bits for long chains. The editor and MLT
reader guard chains at 1,024 levels. An individual polygon can still
exhaust a command page.

- [x] Exercise an enclosing mask with over 17,000 vertices and a hole,
  including another view 50 million units away. Exercise a 12-level GL
  mask chain.
- [ ] Cache coverage across dispatches and stream oversized contours.
  Verify long chain editing through save and reload.

- [x] **Fill the entire mask, including offscreen areas.** Preserve the
  [fill stroke's full canvas-space mask and bounds](src/canvas/selection/selection_transform.cc).
  Clip only temporary raster work to each requested tile. Generate coverage
  on demand for newly visible tiles and exports, even if the tile lies
  entirely inside the mask and contains no boundary edges.
- [ ] Clip and rebase edges at high precision per tile. Preserve even-odd
  parity for enclosing polygons with no local edges. Rasterize coverage in
  bounded batches, cache shared masks and intersect inverted chains correctly.
  Test both sides of each threshold, self-intersections, holes and tile seams.
- [ ] Fill while zoomed into a small interior region of a larger selection.
  Export the full selection before panning. Then pan beyond the original
  viewport, zoom out, undo, redo and reopen the saved drawing. Compare each
  result with a fill made while the whole selection was visible. Verify
  offscreen holes, excluded pixels and preserve-opacity behaviour.

### P3 — Bound blur cost without clipping wide dependencies

Vulkan and CPU [kernels](src/brushes/composite.h) reach 512 pixels.
[Sampling margins](src/canvas/raster.h) follow the longest layer path.
Local brush chains budget 320 pixels or the widest single kernel, whichever
is larger. The combined margin stops at 512 and Vulkan can reduce it to
fit scratch space. OpenGL walks intersecting blur footprints backwards.
Very wide or stacked filters outside the shared Vulkan path can still
differ across zooms and tile edges.
A radius-300 regression checks a source beyond the old 256-pixel boundary.

**Vulkan shared blur fields.** One visible root layer with no other layers
can use a [shared compute pass](src/integration/sdl3/compute_blur.inl)
for runs of four or more consecutive unmasked Gaussian brush strokes with
at least 64 pixels of kernel support each. Repeated filtering can propagate
far beyond the halo for any individual stroke. Replaying a truncated chain
per tile produces discontinuities at the tile boundaries.

The pass evaluates the ordered strokes on a common lower-resolution grid.
It records the filtered premultiplied color and the fraction of the original
input replaced by each run. Tiles reconstruct that contribution over their
native-resolution paint. The field can be reused across pan strips and
edits after the run. It is rebuilt on zoom or when its input changes.
The grid is approximate, with a 96 MiB storage budget and up to 2,048
offscreen pixels per side. Unsupported scenes, including masked runs and
multi-layer compositions, use the normal tile path.

**Tile workspace.** Spectral brushes reserve five pigment planes for the
largest active filter rectangle including its taps. Conversion runs just
before horizontal filtering so pending brushes can share those planes.
For wide halos on up to four levels of nested groups without spectral
brushes or shared fields, Vulkan can distribute full-precision layer
state across idle field, pigment and paint buffers. This keeps more output
pixels per tile and reduces repeated reads across the margins. Each of
the four work buffers can retain up to 121 MiB. Allocation failures
trigger subdivision before local recovery. Deeper stacks still use the
single-buffer layout and may have less room for margins.

**Wide Gaussian brushes.** For ordinary brush kernels with at least
128 pixels of support, Vulkan evaluates every input tap at a grid of
output positions spaced 4, 8 or 16 pixels apart. It keeps at least 32
intervals per radius. Native pixels interpolate the premultiplied result
before applying the full-resolution brush mask. This approximation also
applies to export. Spectral filters, layer effects and the shared blur
field pass retain their original sampling. Compare against a full
convolution at tile boundaries and partial workgroups when changing it.

The reported single-layer view at scale 21,610 contained 94 consecutive
wide blurs. A Windows GPU readback measured a mean red-channel jump of
9.6 levels across row 512 before the change and under 0.1 afterward.
Opening through the end of the fade dropped from about 4.2 s to 1.8 s
in a large desktop window. Overlapping pixels in 37-pixel horizontal and
51-pixel vertical pan checks differed by at most one 8-bit level. Retain
the synthetic repeated half-plane blur and edit invalidation checks in
[the Vulkan tests](src/tests/tests_vulkan.cc).

- [ ] Plan required input regions backwards through each effect. Reuse
  intermediate tiles across adjacent outputs. Split long chains at operation
  boundaries before OpenGL exceeds its 128 MiB tile workspace or Vulkan
  exceeds its 121 MiB scratch target. Keep exact dependencies for settled
  views and export even when the navigation cache is smaller.
- [ ] Retain OpenGL's large-kernel paths. Compare Vulkan cascaded and
  multiresolution compute against a wide-margin reference. Keep pigment data
  during spectral filtering. Qualify approximations separately for previews.
  Test dense blur across slight pans, settled zooms and tiled exports.
- [x] Keep Vulkan's 64-filter submission batches. The former 256-filter
  rejection is gone. Retain the long-chain [regression test](src/tests/tests_vulkan.cc).

### P4 — Stream dense stroke commands

Vulkan processes dense cells in 8,192-dab continuations. Maximum
coverage survives each continuation so translucent paint blends once.
The 64 MiB transfer limit applies per page. Page boundaries retain the
layer stack and preserve filter order. Tests include 40,000 dabs and a
reduced page budget. A single indivisible operation can still overflow
after spatial subdivision and require local recovery.

- [ ] Retain [OpenGL geometry batching](src/render/renderer_strokes.cc).
  Share conservative bounds and brush semantics. Keep Vulkan's adaptive
  cells and stream command pages with local integer indices. Carry maximum
  coverage across pages and blend each stroke once. Preserve filter ordering
  and cancellation. Test immediately below, at and above both limits. Compare
  pixels against reference renders for translucent paint, erasers and bristles.

### P5 — Stream large exports

[Both backends](src/render/renderer_export.cc) scale overlapping tiles on
the GPU with a shared crop and sampling phase. Output dimensions can reach
65,535 per axis. PNGs above 16,777,216 pixels stream row bands using stored
DEFLATE blocks, so allow about four bytes per pixel on disk. JPEG still
requires full-image storage and caps area at 134,217,728 pixels. The
[writer](src/persistence/image_writer.cc) replaces the destination after
successful finalization. Selection clipping still runs on CPU per band.
OpenGL includes 256 source pixels at internal tile borders.

- [ ] Share crop coordinates, tile order, encoder handoff and progress.
  Use an independent full-quality snapshot on both GPUs. Keep Vulkan compute
  scaling and add OpenGL GPU scaling in place of CPU resampling. Apply lasso
  coverage before readback in output coordinates. Render overlapping tiles,
  resample at a consistent global phase and
  stream completed rows to encoders where supported. Test long narrow images,
  both sides of 8,192 and the area cap, fractional crops and transparent edges.
- [x] **Show a localized export progress bar** with the active stage and
  current output tile, for example “Rendering tile 7 of 24” or “Exporting
  tile 7 of 24”. Keep the UI responsive. Advance the bar by completed output
  tiles, counting each once even if it is subdivided or retried.
  Show “Finalizing” while the encoder finishes and reserve 100% for a
  successfully written file.
- [ ] Test single-tile and multi-tile exports, a forced retry, a slow encoder
  and a write failure. Verify the tile label updates during work, progress
  never moves backwards and a failed export never reports completion.

### P6 — Limit navigation and liquefy preview work to changed pixels

The Vulkan [navigation margin](src/render/portable_margin.cc) stores four
edge strips including corners and reuses the existing center. Padding
shrinks to fit the budget. Rotated and mirrored samples are checked against
fresh renders. Liquefy dispatches and copies the affected region per
32-dab batch after initializing the destination.

- [ ] Retain OpenGL tile reuse and Vulkan's immediate reprojection. Cache
  independent Vulkan edge strips, including corners and filter overlap.
  Scale coverage to the budget. Measure idle cost, memory and pan redraws
  around each budget threshold. Recheck OpenGL's maximum zoom-out to detail
  frame gap with P1 scheduling.
- [ ] Use [OpenGL's scissored warp](src/render/renderer_frame.cc) as the
  locality baseline. Compare [Vulkan](src/integration/sdl3/compute_finish.h)
  with overlapping dabs across batch boundaries and
  verify untouched pixels stay unchanged throughout the drag.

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
