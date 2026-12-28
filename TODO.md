# Milton roadmap

## Infinite canvas prototype

Keep one continuous drawing. A 4096-pixel view shrinks to one pixel one
level out. Frames describe coordinate precision only. They must never clip
a stroke, reorder paint or create isolated layers.

The original five phases map to this checklist as follows. Coordinates
and stroke storage use items 1, 3 and 4. Rendering uses items 2 and 5.
Spatial indexing and overview caching span items 5 and 6. Full editor
integration is item 7 and depends on those earlier steps.

1. [x] **Coordinate experiment.** Represent each origin as sparse signed
   base-4096 digits. Keep samples local to a shared frame. Subtract origins
   exactly before projecting to pixels. Test changing pivots, negative
   coordinates, carries, zoom in both directions and exact return after
   thousands of steps. Exercise the prototype with `milton_tests --framework`.
2. [x] **Round tip reference.** Use exact squared distances to check a
   hard dab at extreme magnification, including points on the tangent.
   Keep this slow reference in tests for checking future GPU output.
3. [x] **Interactive camera.** Enable **Canvas → Infinite zoom (experimental)**
   on a deep-resolution drawing. Check wheel, pinch, drag, long pans,
   rotation, mirror, Home, bookmarks and flight paths. Run
   `milton_tests --infinite-canvas` for frame changes and drift checks.
4. [x] **Document and file format.** [MLT 21](milton_file_format.md#experimental-coordinate-frames-mlt-version-21)
   retains original samples and shared frame IDs for strokes, masks and
   cameras. Verify backups, invalid digits and save size after 128 visits.
5. [ ] **Visible geometry.** Sample ranges now collapse using their bounds.
   Oversized hard tips use local masks. Check a circular edge at level
   -1000 in `--long-segment-tools` and `--vulkan-only`. Finish the additional
   brush cases and world index below.
6. [ ] **Overview and erasing.** Zoom transitions reuse the last GPU
   image while the new view renders. Coarse erasers replay in drawing
   order over fine paint. Retain filtered tiles across frame changes and
   check mixed-scale blur and merged layers. Both graphics backends
   pass masked half-opacity erasure and undo at a finer scale.
7. [ ] **Editor integration.** Selection history and transforms now rebase.
   Compare fine exports before paint removal and after undo on both
   backends with `--optimize` and `--vulkan-only`. Finish cross-frame
   trimming and the remaining precision and performance checks below.

### Before enabling infinite zoom by default

- [ ] Replace the full layer walk on a frame change with a sparse world
  index. Keep filtered GPU overview tiles across frames under a memory
  budget. Invalidate affected ancestors and filter margins after edits.
- [ ] Extend extreme-scale boundary evaluation to soft tips, bristles,
  rounded rectangles and distant mask edges. Hard tips now intersect
  their transient outline with the original mask chain. Measure error against the
  1/256 px target across pressure ramps, cap transitions and tile seams.
- [x] Test coverage using exact source coordinates for cleanup and
  optimization. A single fully opaque eraser disk must contain every
  sample disk of the round stroke, including a safety margin.
- [ ] Extend coverage proofs to multiple eraser segments and partial cuts.
  Projected layers skip approximate overlap and cutting passes.
- [ ] Profile dense and widely separated drawings. Record memory per
  frame and stroke, navigation latency and settled redraw time. Check
  tablet gestures, liquefy, perspective guides and long video exports.

### How to check the experimental editor

1. Open a copy of a deep-resolution drawing and enable infinite zoom.
   Bookmark the initial view, draw a mark and zoom through a change of
   the power of 4096 in the menu. Bookmark the detail view.
2. Draw fine strokes. Return to the first bookmark and erase part of
   the mark. At the detail bookmark, check the erased edge, undo and
   redo. Save, reopen and compare both bookmark views. Home should
   return to the base frame.
3. Run `milton_tests --infinite-canvas` for storage, navigation, transform
   history and optimizer checks. The two-stroke fixture with masks,
   bookmarks and a flight path stayed at 2,090 bytes after 128 extra
   level visits. The 1,024-pan check returned exactly to its origin.
   These small cases do not measure interactive speed on large drawings.
4. Run `milton_tests --optimize` and `milton_tests --vulkan-only` for
   the GPU export and undo checks. At 1,111 local units per pixel,
   one inward wheel step should display the cached camera immediately.
   Verify the settled image and reverse the step to compare exports.
   Check antialiased edges and tile seams separately from interior opacity.

## Release notices

- [ ] Verify that the installed licenses and credits match the release
  package on a machine with Inno Setup.

## Rendering priorities

Use OpenGL as the baseline for speed and image quality. Compare the same
cameras, precision and cache budgets on both backends. Measure preview
latency separately from settled frames using the [benchmark guide](tests/benchmark/README.md).

1. [ ] **Dense liquefy and blur.** Measure affected tiles and filter footprints
   during full-quality drags and on release. Reuse unchanged layers only while
   their source tiles and masks remain valid. Include the full sampling area
   of each blur. Check that wide soft edges move with narrow strokes and that
   tiles join cleanly after the drag and undo.
2. [ ] **Vulkan memory and video export.** Measure peak process memory, GPU
   allocations and frame times before retaining more cached surfaces. On the
   dense blur scene, Vulkan reached 4.09 GB of process memory and averaged
   459 ms per unencoded frame versus 382 ms on OpenGL. Recheck with the
   current build, including cancellation and resource release.
3. [ ] **Replay and navigation.** Profile Vulkan at quarter zoom on
   `20261205_221204.mlt` and on an uncached return to the saved view of
   `20261204_123943.mlt`. Recheck half-zoom bristle replay[^bristles] and
   cold OpenGL bristle pans. Separate cache hits from newly exposed regions.
4. [ ] **Pixel differences.** Compare blur falloff, mask boundaries and
   bristle edges across backends. Check merged and unmerged effects at
   2×, 4×, 0.8× and 0.5×. Isolate fractional export seams by rendering the
   same 937 × 505 crop at 1053 × 563 with 512 and 2048 pixel tile edges.
   Compare each backend to its own single-tile output first.

[^bristles]: Median Vulkan replay at half zoom on `TEST_bristles.mlt`
    rose from 43 to 46 ms over seven runs on the development GPU.

## Framework and editor

- [ ] Bring the editor and framework onto one editable document model.
  Keep MLT as the editor format. Preserve stroke identity, undo, layer
  isolation and MLT round trips.
  Use the existing [scene adapter](src/canvas/editor_scene.cc) to compare
  results during migration.
- [ ] Close the remaining tool gaps in grid behavior, selection splitting,
  vector cut, five-point guides and membrane contour fitting. Expose them
  through the [tool controller](src/tools/controller.h). Route painting,
  primitives, selection, navigation, transform, liquefy, sampling and
  perspective shortcuts through shared actions.

## Input and localization

- [ ] Extend shortcut replay to cover focus changes and remapping during
  Shift+Alt picking, alternate rotation bindings and transforms. The basic
  picker gesture already has a [UI test](src/tests/tests_ui.cc).
- [ ] Inspect English and Spanish panels and dialogs for clipping and missing
  glyphs. Switch language during an edit and check focus, unsaved values
  and refreshed hints. Distinguish application text from system-owned
  file chooser controls.

## Deferred work

### Hardware-dependent validation

- [ ] Compare native SDL3 pen input with the legacy adapters on physical
  tablets. Check pressure, tilt, eraser, packet history, latency, focus,
  shortcuts and gesture conflicts in the inspector and editor.
- [ ] Exercise physical international keyboard layouts with tablet gestures.
- [ ] On additional GPU vendors and low-memory adapters, repeat dense masks,
  long filter chains, video export, sustained drawing and cache eviction.
  Compare pixels and completed-frame timings using the same scenes,
  viewport, precision and cache budgets on each adapter.

### Optional acceleration research

- [ ] Optimize standalone CPU-only rendering after the GPU milestones.
  Maintain CPU correctness checks and emergency recovery in the meantime.
- [ ] Profile tile reconstruction, spectral blur, bristle generation and
  selection processing. Compare portable GPU compute with vendor options such
  as CUDA only for measured bottlenecks. Include transfer and synchronization
  time. Require equivalent output and a portable fallback without vendor SDKs.
