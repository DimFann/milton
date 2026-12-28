# Milton roadmap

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
