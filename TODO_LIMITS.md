# Rendering limits and priorities

**First priority — make Merge Down independent of merge history.** A drawing
with one visible layer can currently cross a Vulkan performance threshold and
eventually reach an editor refusal. Both thresholds depend on how the layer
was built. The changes below are proposed work.

## What happens today

[Merge Down](src/canvas/selection/selection_erase.cc) moves the strokes onto
the lower layer and wraps each input in an isolated group. This preserves
eraser scope, layer opacity and effects. The resulting layer has full opacity
and no layer effects. New strokes act on the entire combined image. Each merge
adds two groups and sets depth to one plus the deeper input's depth. Saving
and reopening preserves that structure.

| Trigger | What the user sees | Reason |
| --- | --- | --- |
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
3. [ ] **Render the flat sequence.** Build a CPU reference evaluator first.
   Give Vulkan and OpenGL the same operations. Resolve isolated results
   per tile with the required filter margins. Release each temporary after
   its last use. Schedule independent inputs to minimize live textures while
   preserving composite order. Spill or recompute intermediate tiles under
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

### P1 — Contain CPU fallback and make it observable

The [portable renderer](src/render/portable_canvas.cc) can retry the entire
view on the CPU after one GPU tile fails. During opening this can leave the
preview visible for a long time. Synchronous redraws can block interaction.

- [ ] Return structured failure reasons. Record tile bounds, command bytes,
  peak dab count, mask size, filter count and elapsed time. Keep cancellation
  distinct from failure. Preflight scene-wide failures before submitting tiles.
- [ ] Retry only affected tiles on the CPU with matching sampling margins,
  precision and compositing. Upload their cores and publish a coherent frame.
  Retain whole-view recovery for device failure. Test one forced failure
  surrounded by successful GPU tiles, cancellation and the next successful edit.

### P2 — Rasterize complex masks once

[GPU encoding](src/integration/sdl3/compute_canvas.h) rejects an intersecting
stroke if any mask exceeds 16,384 vertices or any vertex lies more than
8,388,608 projected pixels from the camera on either axis. The first guard
bounds per-pixel polygon work. The second protects floating-point precision.
Detailed lassos, membrane outlines, deformed masks and zooming into large
fills can trigger them. MLT accepts up to 16,777,216 points per mask.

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

### P3 — Stream dense stroke commands

One stroke contributing over 32,768 dabs in a cell can exhaust the shader
loop budget. A tile exceeding 64 MiB of encoded commands exceeds the budget
for storage and exact float cursor indexing. Dense bristles, large overlapping
marks, repeated masks and zoomed-out artwork can trigger retries. Cells can
shrink to 8 pixels. Overflow can split tiles until both core dimensions are
at most 192 pixels. Persistent overflow currently fails GPU replay.

- [ ] Stream command pages with local indices. Carry maximum coverage across
  pages and blend each stroke once. Preserve filter ordering and cancellation.
  Test immediately below, at and above both limits. Compare pixels against
  CPU replay for translucent paint, erasers and bristles.
- [ ] Keep the existing 64-filter submission batches. The former 256-filter
  rejection is gone. Retain the long-chain [regression test](src/tests/tests_vulkan.cc).

### P4 — Bound blur cost without clipping wide dependencies

The [kernel](src/brushes/composite.h) and [tile sampling margin](src/canvas/raster.h)
are separately capped at 256 pixels to limit work and scratch memory.
Layer radii over 256 projected pixels, brush radii over 512 projected pixels
or overlapping chains reaching beyond the margin can change results across
tiles or zoom levels. This affects regular blur, spectral blur and opacity
smoothing. These are quality limits independent of filter count.

- [ ] Propagate dependencies across tiles. Evaluate multiresolution filtering
  for very large kernels and retain pigment data during spectral filtering.
  Keep the 121 MiB scratch sizing target. Compare against a large-margin
  reference across pans, zooms, export scales and tile boundaries.

### P5 — Stream large exports

[Vulkan advertises](src/render/renderer_init.cc) at most 8,192 pixels per
export axis. CPU and GPU rasterization cap a surface at 67,108,864 pixels.
These guards bound allocations. CPU resampling cannot bypass a rejected
source surface or an earlier export dimension check.

- [ ] Render overlapping tiles, resample at a consistent global phase and
  stream completed rows to encoders where supported. Test long narrow images,
  both sides of 8,192 and the area cap, fractional crops and transparent edges.
- [ ] **Show a localized export progress bar** with the active stage and
  current output tile, for example “Rendering tile 7 of 24” or “Exporting
  tile 7 of 24”. Keep the UI responsive. Advance the bar by completed output
  tiles, counting each once even if it is subdivided or retried on the CPU.
  Show “Finalizing” while the encoder finishes and reserve 100% for a
  successfully written file.
- [ ] Test single-tile and multi-tile exports, a forced retry, a slow encoder
  and a write failure. Verify the tile label updates during work, progress
  never moves backwards and a failed export never reports completion.

### P6 — Keep navigation margins affordable

The [navigation margin](src/render/portable_margin.cc) is at most 256 pixels
or one fifth of the shorter dimension. After 600 ms of stability, the padded
RGBA image must fit both 64 MiB and half the navigation budget. Large windows
can lose the margin entirely, making pans require more redraw.

- [ ] Cache independent edge strips, including corners and filter overlap.
  Scale coverage to the budget. Measure idle cost, memory and pan redraws
  around each budget threshold.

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
