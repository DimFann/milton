# Rendering limits and priorities

**First priority — make Merge Down independent of merge history.** A drawing
with one visible layer can currently cross a Vulkan performance threshold and
eventually reach an editor refusal. Both thresholds depend on how the layer
was built. The changes below are proposed work.

## GPU-first plan

Assume a working GPU. Keep pixels on the device through painting, masking,
filtering, compositing, preview and export scaling. Use the CPU for document
edits, precise geometry preparation, scheduling and file I/O. Read back only
what a consumer needs. Preserve the existing CPU renderer for correctness
checks and emergency recovery. Defer CPU-only performance work and vendor
extensions until profiling identifies a need.

| Order | Deliverable | Why now |
| --- | --- | --- |
| P0 | Compact merges and render existing merged files efficiently | Even one merge can bypass OpenGL tile caching. Deep merges disable Vulkan compute. |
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

[Merge Down](src/canvas/selection/selection_erase.cc) moves the strokes onto
the lower layer and wraps each input in an isolated group. This preserves
eraser scope, layer opacity and effects. The resulting layer has full opacity
and no layer effects. New strokes act on the entire combined image. Each merge
adds two groups and sets depth to one plus the deeper input's depth. Saving
and reopening preserves that structure.

| Trigger | What the user sees | Reason |
| --- | --- | --- |
| The first merge leaves a visible grouped layer | OpenGL can redraw more work on every edit. | The [tile cache](src/render/tile_renderer.cc) bypasses grouped layers. [Full GPU replay](src/render/renderer_frame.cc) allocates three render-size textures per active group depth. |
| The same result participates in eight successive merges, starting from plain layers | Merge succeeds. Opening, drawing and exporting can become much slower in Vulkan. | The root is depth 0. The [GPU planner](src/integration/sdl3/compute_canvas.h) rejects depth 8 before tile culling. The [shader](src/shaders/compute/canvas.comp) has nine stack entries including the destination. Even an offscreen group in a visible layer can affect the whole view. |
| A merge would produce depth 65 | The editor refuses the merge. The 64th successive merge still fits. | The [document model](src/canvas/canvas.h) bounds recursive group processing. The [MLT reader](src/persistence/persist_legacy.cc) also validates depth. |
| The combined inputs already contain more than 4,094 groups | The editor refuses the merge even if the tree is shallow. | A layer can store 4,096 groups. The reader also bounds group IDs. Merging previously merged pairs can reach this independently of depth. |

These are per-result limits. Eight ordinary sibling layers do not trigger
the depth threshold. The current confirmation warns that merging clears
undo history. It does not warn about the Vulkan threshold. The refusal
dialog combines depth and count into one message.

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

The [portable renderer](src/render/portable_canvas.cc) can retry the entire
view on the CPU after one GPU tile fails. During opening this can leave the
preview visible for a long time. OpenGL can abandon tile caching for full
GPU replay when dependencies exceed its workspace. Both lose locality.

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

[GPU encoding](src/integration/sdl3/compute_canvas.h) rejects an intersecting
stroke if any mask exceeds 16,384 vertices or any vertex lies more than
8,388,608 projected pixels from the camera on either axis. The first guard
bounds per-pixel polygon work. The second protects floating-point precision.
Detailed lassos, membrane outlines, deformed masks and zooming into large
fills can trigger them. MLT accepts up to 16,777,216 points per mask.

- [ ] Reuse [OpenGL's clipping](src/render/renderer_strokes.cc) in shared
  geometry preparation. Keep its fast stencil path for shallow masks.
  The [shared chain cap](src/canvas/stroke.h) of eight levels comes from
  one stencil bit per mask. Beyond that, lasso can switch to cutting geometry.
  Resolve longer chains through reusable GPU coverage textures on both
  backends. Update editing and persistence together, keeping bounded file
  validation. Test 7, 8, 9 and many chained cuts through save and reload.
- [ ] **Fill the entire mask, including offscreen areas.** Preserve the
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

The Vulkan and CPU [kernel](src/brushes/composite.h) and [tile sampling margin](src/canvas/raster.h)
are separately capped at 256 pixels to limit work and scratch memory.
Layer radii over 256 projected pixels, brush radii over 512 projected pixels
or overlapping chains reaching beyond the margin can change results across
tiles or zoom levels. This affects regular blur, spectral blur and opacity
smoothing. These are quality limits independent of filter count.

- [ ] Plan required input regions backwards through each effect. Reuse
  intermediate tiles across adjacent outputs. Split long chains at operation
  boundaries before OpenGL exceeds its 128 MiB tile workspace or Vulkan
  exceeds its 121 MiB scratch target. Keep exact dependencies for settled
  views and export even when the navigation cache is smaller.
- [ ] Retain OpenGL's large-kernel paths. Compare Vulkan cascaded and
  multiresolution compute against a wide-margin reference. Keep pigment data
  during spectral filtering. Qualify approximations separately for previews.
  Test dense blur across slight pans, settled zooms and tiled exports.
- [ ] Keep Vulkan's 64-filter submission batches. The former 256-filter
  rejection is gone. Retain the long-chain [regression test](src/tests/tests_vulkan.cc).

### P4 — Stream dense stroke commands

In Vulkan, one stroke contributing over 32,768 dabs in a cell can exhaust
the shader loop budget. A tile exceeding 64 MiB of encoded commands exceeds
the budget for storage and exact float cursor indexing. Dense bristles, large
overlapping marks, repeated masks and zoomed-out artwork can trigger retries.
Cells can shrink to 8 pixels. Overflow can split tiles until both core
dimensions are at most 192 pixels. Persistent overflow currently fails GPU replay.

- [ ] Retain [OpenGL geometry batching](src/render/renderer_strokes.cc).
  Share conservative bounds and brush semantics. Keep Vulkan's adaptive
  cells and stream command pages with local integer indices. Carry maximum
  coverage across pages and blend each stroke once. Preserve filter ordering
  and cancellation. Test immediately below, at and above both limits. Compare
  pixels against reference renders for translucent paint, erasers and bristles.

### P5 — Stream large exports

[Vulkan advertises](src/render/renderer_init.cc) at most 8,192 pixels per
export axis. CPU and GPU rasterization cap a surface at 67,108,864 pixels.
These guards bound allocations. CPU resampling cannot bypass a rejected
source surface or an earlier export dimension check. OpenGL already queries
texture and viewport limits. Use backend capabilities to size work tiles
independently of the requested image dimensions.

- [ ] Share crop coordinates, tile order, encoder handoff and progress.
  Use an independent full-quality snapshot on both GPUs. Keep Vulkan compute
  scaling and add OpenGL GPU scaling in place of CPU resampling. Apply lasso
  coverage before readback in output coordinates. Render overlapping tiles,
  resample at a consistent global phase and
  stream completed rows to encoders where supported. Test long narrow images,
  both sides of 8,192 and the area cap, fractional crops and transparent edges.
- [ ] **Show a localized export progress bar** with the active stage and
  current output tile, for example “Rendering tile 7 of 24” or “Exporting
  tile 7 of 24”. Keep the UI responsive. Advance the bar by completed output
  tiles, counting each once even if it is subdivided or retried.
  Show “Finalizing” while the encoder finishes and reserve 100% for a
  successfully written file.
- [ ] Test single-tile and multi-tile exports, a forced retry, a slow encoder
  and a write failure. Verify the tile label updates during work, progress
  never moves backwards and a failed export never reports completion.

### P6 — Limit navigation and liquefy preview work to changed pixels

The Vulkan [navigation margin](src/render/portable_margin.cc) is at most 256 pixels
or one fifth of the shorter dimension. After 600 ms of stability, the padded
RGBA image must fit both 64 MiB and half the navigation budget. Large windows
can lose the margin entirely, making pans require more redraw.

- [ ] Retain OpenGL tile reuse and Vulkan's immediate reprojection. Cache
  independent Vulkan edge strips, including corners and filter overlap.
  Scale coverage to the budget. Measure idle cost, memory and pan redraws
  around each budget threshold. Recheck OpenGL's maximum zoom-out to detail
  frame gap with P1 scheduling.
- [ ] Use [OpenGL's scissored warp](src/render/renderer_frame.cc) as the
  locality baseline. [Vulkan](src/integration/sdl3/compute_finish.h) currently
  dispatches and copies the whole preview per batch. Keep its 32-dab batches
  and restrict dispatch and copy to affected regions, including displacement
  and sampling reach. Compare overlapping dabs across batch boundaries and
  verify untouched pixels stay unchanged throughout the drag.

### P7 — Preserve detail in extreme stroke and liquefy edits

[Stroke sampling](src/brushes/sampler.h) increases spacing beyond roughly
32,768 interpolation intervals on a clipped segment. [Liquefy](src/canvas/selection/selection_liquefy.cc)
caps interpolation at 256 steps per input segment and stops adding ordinary
stroke points at 2,048. These bound work and storage but can reduce detail
on fast drags or saturated strokes. The fast preview already batches 32
dabs at a time and continues through the remaining dabs.

- [ ] Subdivide by geometric error, process large moves incrementally and
  split saturated stroke storage while retaining one logical stroke. Compare
  sparse and dense input, preview and committed geometry, undo and reload.
