# SDL3 framework roadmap

See [rendering priorities](TODO_LIMITS.md) for GPU work on both backends.
Next, preserve detail in extreme strokes and liquefy edits. Keep MLT
as the editor format. The frozen MLTA draft is only for existing example files.

## Framework and editor

- [ ] Bring the editor and framework onto one editable document model.
  Preserve stroke identity, undo, layer isolation and MLT round trips.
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

## Final attribution review

- [ ] At the final migration commit, repeat the [source audit](SOURCE_AUDIT.md)
  against [original Milton master](https://github.com/serge-rgb/milton/tree/master)
  and record the resolved commit. Follow renames, split functions and shaders
  through history. Keep notices on reused work and third-party dependencies.
  Record evidence for corrections, flag uncertain cases and avoid assigning
  personal authorship to generated code. Verify the final diff and rerun checks.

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

## Integration reference

The host owns its SDL3 window, event loop and presentation. To embed the
framework, provide SDL3::SDL3, add `src/framework` with CMake's
`add_subdirectory` and link `mlt::sdl3`. Use `mlt::canvas` for the CPU-only
document, viewport, tool and MLTA interfaces.

Build `minimal_canvas` and `tablet_inspector` with CMake. Run
`minimal_canvas opengl` or `minimal_canvas vulkan`. Add `--smoke` after
the backend name for a hidden draw, undo, redo and pixel readback test.
Load a previous MLTA copy with `minimal_canvas vulkan drawing.mlta`.
In the interactive example, B selects freehand, L line, R rectangle and
S lasso. Shift+F fills the last lasso. Keys 1–4 choose round, rectangle,
bristle and speckle. E erases, X cuts, F blurs and G applies spectral blur.
C toggles a custom cross-shaped renderer for all strokes, demonstrating
`mlt::sample_stroke`. Use the wheel to zoom, middle drag to pan, Ctrl+Z
to undo and Ctrl+Shift+Z to redo. Changes in the example are in memory.

### Integration boundaries

Milton uses the shared checked viewport transforms, brush dynamics, speckle
assets, membrane operations, key mapping and SDL3 pen adapter. Its editor
still owns the full MLT document. The in-memory adapter in
`src/canvas/editor_scene.cc` transfers supported scenes to the framework.
The example can open earlier [MLTA drafts](milton_file_format.md).

See [backend selection](README.md#choosing-a-graphics-backend) for startup
and fallback behavior. Create a window with `mlt::window_flags(backend)`
and use `mlt::create_renderer(window, backend)`. Vulkan hosts can pass
their own `SDL_GPUDevice*` as the third argument. Destroy the renderer
before destroying the device or window.

The standalone client uses the host’s SDL renderer. Simple opaque tips use geometry.
For layers and effects, `mlt::render` produces straight RGBA pixels on the
CPU and `SDLCanvas::present` uploads to the current render target. Pass a
snapshot to a worker, use its optional atomic cancellation flag and compare
`Document::current` and `Frame::matches` on the host thread before publishing.
Keep one frame per viewport to reuse unchanged tiles. For synchronous
drawing, `SDLCanvas::draw` retains the composited texture and uploads
the bounding rectangle of changed tiles. Call `release()` on renderer
reset and before destroying the renderer. The CPU and Vulkan renderers cap
individual kernel radii and cumulative tile margins at 512 pixels.
See [filter limits](TODO_LIMITS.md) for workspace and chain budgets.
Very long blur chains can approximate contributions beyond this margin.
The custom callback replaces built-in compositing and owns any effect logic.

### Vulkan effect coverage

| Operation | Current implementation |
| --- | --- |
| Round, rounded rectangle, bristle, eraser | Vulkan evaluates round paths and individual bristle strands as segments, and sweeps rectangle tips at a projected radius of two pixels or larger. |
| Layer and group opacity, preserve opacity | Both renderers schedule flat merge operations. Vulkan spills extra live results to GPU scratch storage. |
| Stroke masks and selection fills | Test even-odd polygon coverage at fragment centers. Intersect chained masks, including inverted regions. |
| Brush blur and opacity smoothing | Use Gaussian weights with the OpenGL brush sigma (one sixth of the projected radius). Only bins under the brush and its sampling margin pause for filtering. |
| Layer blur | Use separable box weights with fractional outer taps. |
| Spectral blur | Encode seven pigment bands per filter footprint using the CPU model's tables. Filter and decode on the GPU. |
| Canvas antialiasing | Run FXAA on textured canvas draws before the UI. Filter native export pixels before scaling, with a 28-pixel margin at internal tile borders. |
| Eyedropper, membrane and save preview | Read the completed GPU image on demand or reuse the CPU pixels. |
| Image and video export | Render an independent snapshot offscreen. Resample fractional crops and apply the lasso in output coordinates on the GPU before readback. Encode on the CPU. |
| Navigation cache | Reproject recent views during motion, then restore or redraw the settled view. |
| Stroke buffer | Restore matching whole frames on undo. The same memory budget may cover fewer steps than OpenGL's patch cache. Eviction leaves document history intact. |
| Opening animation | Blur the embedded preview once. Animate while the worker renders, then fade into the completed view. |
| High precision | Blend into RGBA16F and dither to display bytes. CPU tiles retain 16-bit channels through composition when the GPU path is unavailable. |
| Fast liquefy | Warp a temporary texture during a drag. Redraw edited strokes on release. |

Use `--vulkan-only` on the test executable to exercise the editor without
starting OpenGL. The `--vulkan` test also checks switching back to OpenGL.

Unchanged views reuse the output texture. Walk visible layers in reverse
to find the pixels each filter needs, then replay the clipped strokes in
paint order. Up to three threads prepare independent tiles.
Vulkan can retain four work buffers of up to 121 MiB each. Vulkan uses smaller
bins for dense marks and larger bins for broad overlapping strokes. Within
one stroke it can discard spans that cannot raise coverage anywhere in a bin.
See [rendering limits](TODO_LIMITS.md) for filter approximations, GPU
recovery and export limits.

The normal build embeds the checked-in shaders through shadergen.
Changes to edge.glsl require rebuilding both finish.spv and present.spv.
Regenerate them from the repository root with these commands.

```sh
glslangValidator -V -Os src/shaders/compute/canvas.comp -o src/shaders/compute/canvas.spv
glslangValidator -V -Os -DHIGH_PRECISION src/shaders/compute/canvas.comp -o src/shaders/compute/canvas16.spv
glslangValidator -V -Os -DSTROKE_PAGE src/shaders/compute/canvas.comp -o src/shaders/compute/stroke_page.spv
glslangValidator -V -Os src/shaders/compute/finish.comp -o src/shaders/compute/finish.spv
glslangValidator -V -Os src/shaders/compute/present.frag -o src/shaders/compute/present.spv
```

## Validation reference

Use `5714f40` for pre-migration behavior and current OpenGL for interactive
performance and image comparisons. Run `python tools/check_catalog.py`
for the paired strings and the test executable with `--framework`,
`--shortcuts` and `--tablet-focus` for localization and input regressions.

For rendering changes, run the relevant suites on `milton_tests`.

| Suite | Coverage |
| --- | --- |
| `--tile-cache` | OpenGL tile boundaries against full replay, dirty regions, effects, cache eviction, export and worker publication |
| `--profile-navigation <opengl or vulkan> <path>` | Camera jumps, pan and rotation, cache budgets, event and rendering times |
| `--liquefy` | Geometry, scissored preview, worker handoff and undo |
| `--navigation-drawing` | Drawing during navigation, preview transitions and wheel scale reversal |
| `--vulkan`, `--vulkan-only` | Compute coverage, GPU recovery, isolated layers, pan margins and presentation |
| `--merge-down`, `--merge-down-v14` | Plain compaction, isolated operations and file compatibility |
| `--export-resolution` | Resolution and encoder limits, streaming, progress, retries and failed finalization |

Use `--profile-canvas <path>` on a current MLT file for the OpenGL
reference. The hidden window ignores user settings and leaves the source
file untouched. Compare GPU-complete cold replay with warm updates to a
growing stroke. Each tool gets two warmups and six measured updates.
Worker publication can include waiting for earlier GPU submissions.
These timings exclude display refresh and presentation.

For comparisons across backends, follow the
[measurement plan](TODO_LIMITS.md#cross-backend-validation).
