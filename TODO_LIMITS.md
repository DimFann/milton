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
| P0 | Remove the depth and count limits for isolated merges | OpenGL still bypasses tile caching for isolated groups. |
| P1 | Share tile planning, invalidation and GPU recovery | Keep a single expensive tile from stalling opening, drawing or navigation. |
| P2 | Stream oversized masks and cache coverage | One contour can still exhaust a command page. |
| P3 | Resolve blur dependencies across tiles | Both renderers need this for accurate previews and seamless tiled exports. |
| P4 | Split a single oversized stroke across GPU pages | Existing paging splits between operations. |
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
| Geometry batches and scissored draws | Keep adaptive dab bins and dispatch only affected workgroups. |
| Cascaded blur and specialized large kernels | Use separable compute passes and reuse intermediate pigment data. |

Keep Vulkan independent of an OpenGL context. Keep OpenGL usable without
Vulkan. Share algorithms when outputs and costs agree. Document any deliberate
difference with a pixel comparison and a timing or memory measurement.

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
- [ ] Measure peak GPU memory, cache eviction, transfer volume and worst
  frame gaps under sustained edits, many layers and video export. Compare
  against each backend's own baseline and OpenGL navigation latency.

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

## P0 — Remove merge limits for isolated effects

**Target** — keep one stroke store and one ordered list of drawing operations
per layer. Eliminate persistent parent/child groups, per-merge wrappers and
fixed merge-depth limits. Preserve infinite zoom, transparent exports and
stroke editing. Do not bake the drawing into a fixed-resolution bitmap.

### Why isolated effects need a separate operation

Some artwork needs an isolation boundary. Consider blue paint below red
paint with an erased hole. The hole must show blue. Replaying the eraser
directly on the combined strokes would erase blue too. Similarly, applying
50% layer opacity to each of two overlapping strokes changes their overlap.
An upper-layer blur must never sample the lower layer. A single undifferentiated
stroke list cannot preserve these cases in general.

### Implementation order

1. [ ] Distinguish depth and count refusals in the localized merge dialog.
   Show the projected limit before a merge that would be refused. Measure
   live group count, temporary memory, replay time and fallback reasons on
   balanced and consecutive isolated merges.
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
   dispatch and split deeper scopes into bounded compute passes. Resolve
   isolated results per tile with the required filter margins. Release each temporary after
   its last use. Schedule independent inputs to minimize live textures while
   preserving composite order. Subdivide or recompute GPU tiles under
   memory pressure. Never allocate one full canvas per historical merge or
   encode logical depth in a fixed shader stack.
4. [ ] **Make compaction canonical.** Replace remaining isolated group trees
   with the same operation sequence during editing. Keep only the isolation
   needed by the effects and reuse compatible ranges without copying the
   whole accumulated drawing. Reclaim storage when snapshots release it.
   Preserve selection, transform, liquefy, erasing and new paint across
   ranges. Invalidate only affected results. Keep the current undo policy.
5. [ ] **Persist and migrate safely.** Version the MLT layer record for the
   flat sequence. Validate byte lengths, ranges, references and resource
   use. Keep legacy reader safeguards. Save without rebuilding a group tree.
   Retire the old merge checks once editing, both renderers, CPU replay and
   save/reopen support the new representation. Never silently discard effects
   or overwrite a source file during migration.

**Acceptance tests**

- [ ] Extend the [merge tests](src/tests/tests_tile_merge.cc) beyond the
  existing 1,000 plain merges. Exercise isolated merges at depths 7, 8, 9,
  64, 65 and 1,000, plus a balanced 4,096-layer fixture. Add paint between
  merges and vary which input holds the accumulated result. Check for
  refusals and CPU fallback caused by historical depth alone.
- [ ] Compare a plain merged drawing with the same strokes created on one
  layer. Check operation count, file size, GPU time and memory at fixed
  stroke count. Verify that metadata and redraw cost do not grow with merge history.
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

- [ ] Share dependency and invalidation rules for scene traversal and tile
  requests. Track world bounds, input margins, edit revision and camera.
  Prioritize live input and visible work over background margins.
- [ ] Move remaining synchronous Vulkan work for first frames without a
  preview, resize and background changes off the UI thread. Keep recovery
  for worker launch failures. Break up long OpenGL reconstruction jobs so
  pending input can interrupt work before the next full job boundary.
- [ ] Report structured failure reasons, affected bounds, command bytes,
  peak dab count, mask size, filter count and elapsed time. Separate
  cancellation from allocation and command failures. Use the reason to
  choose a bounded GPU retry before local recovery. Inject allocation
  failures and verify unaffected tiles and the next edit remain usable.

### P2 — Rasterize complex masks once

[Shared clipping](src/canvas/clip_polygon.h) retains the full source
polygon. Vulkan clips in double precision before float conversion. Adjacent
strokes sharing a mask reuse its encoded geometry and GPU coverage within
a pass. OpenGL alternates stencil bits for long chains. The editor and MLT
reader guard chains at 1,024 levels. An individual polygon can still
exhaust a command page.

- [ ] Stream oversized contours in bounded batches and cache coverage
  across dispatches. Verify even-odd parity, inverted chains, holes,
  self-intersections and enclosing masks with no visible edges. Check
  chain limits during editing, save and reload.
- [ ] Add an end-to-end test for full-mask fill. Fill while zoomed into a
  small interior region, export before panning, then pan, zoom out, undo,
  redo and reopen. Compare with a fill made with the whole mask visible,
  including offscreen holes and preserve-opacity behavior. Keep the full
  [canvas-space mask and bounds](src/canvas/selection/selection_transform.cc).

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

- [ ] Extend backward dependency tracking beyond the current tile margins
  for masked, mixed and multi-layer filter chains. Share intermediate
  results across neighboring tiles. Split work before exceeding the
  OpenGL workspace or Vulkan buffer limits. Check settled views and
  exports against wide-margin references on both sides of 512 pixels.
- [ ] Compare cascaded and multiresolution filters with OpenGL's large
  kernels. Check spectral and repeated Gaussian blur across tile seams,
  zoom changes and translated crops. Keep preview tolerances separate
  from final output.

### P4 — Split oversized strokes across command pages

Vulkan processes dense cells in 8,192-dab continuations. Maximum
coverage survives each continuation so translucent paint blends once.
Broad rectangle strokes can use 64-pixel bins and skip redundant spans
within a stroke. The 64 MiB transfer limit applies per page. Page boundaries
retain the layer stack and preserve filter order. Tests include 40,000 dabs and a
reduced page budget. A single indivisible operation can still overflow
after spatial subdivision and require local recovery.

- [ ] Split an oversized individual stroke across upload pages. Carry
  coverage through the split, composite once and preserve filter order
  and cancellation. Test just below, at and above the continuation and
  page budgets with translucent paint, erasers and bristles.

### P5 — Finish GPU export masking and validate progress

[Both backends](src/render/renderer_export.cc) scale overlapping tiles on
the GPU with a shared crop and sampling phase. Output dimensions can reach
65,535 per axis. PNGs above 16,777,216 pixels stream row bands using stored
DEFLATE blocks, so allow about four bytes per pixel on disk. JPEG still
requires full-image storage and caps area at 134,217,728 pixels. The
[writer](src/persistence/image_writer.cc) replaces the destination after
successful finalization. Selection clipping still runs on CPU per band.
OpenGL includes 256 source pixels at internal tile borders.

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
