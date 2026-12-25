# SDL3 framework roadmap

Follow [GPU rendering priorities](TODO_LIMITS.md) for the order of work
across OpenGL and Vulkan, starting with Merge Down. The backend sections
below describe existing capabilities and track individual tasks.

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

## Integration boundaries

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

The standalone client uses the host's SDL renderer. Opaque tips use geometry.
For layers and effects, `mlt::render` produces straight RGBA pixels on the
CPU and `SDLCanvas::present` uploads to the current render target. Pass a
snapshot to a worker, use its optional atomic cancellation flag and compare
`Document::current` and `Frame::matches` on the host thread before publishing.
Keep one frame per viewport to reuse unchanged tiles. For synchronous
drawing, `SDLCanvas::draw` retains the composited texture and uploads
the bounding rectangle of changed tiles. Call `release()` on renderer
reset and before destroying the renderer. The CPU and Vulkan renderers cap
individual kernel radii and cumulative tile margins at 256 pixels.
Very long blur chains can approximate contributions beyond this margin.
The custom callback replaces built-in compositing and owns any effect logic.

## 0. Baseline and migration checks

- [ ] Use local commit `5714f40` as the behavior reference. Record representative
  strokes, deep zoom views, tile navigation, selection edits and export images.
- [x] Compare default bindings with `5714f40`. Test SDL3 function and keypad
  mappings, event-time modifiers, remapped key release, capture cleanup and
  older settings fixtures including the peek release binding.
- [x] Compare the binding definitions and default setup byte-for-byte
  against `5714f40`. The five explicitly unbound entries are the menu
  toggle, rectangle, grid, blur opacity smoothing and the modifier-only
  brush size gesture. The default paired actions are peek, brush sizing
  and drag zoom. Keep custom shortcuts in settings independently of documents.
- [x] Replay SDL3 pen contact, motion and tilt with Ctrl+Space zoom,
  Ctrl+Alt distance sizing and horizontal scrubbing in `--shortcuts`.
  Check the contact anchor independently of the mouse cursor.
- [ ] Replay Shift+Alt picking, alternate rotation keys
  and transforms across focus changes and remapping.

## 1. SDL3 and input

- [x] Lock SDL 3.4.22 (`4efb4a0d95e8187a77f2574d197e6843e483c5bf`)
  and Dear ImGui 1.93.1 (`1ddd7ee13d12cf2663ca175141e38398fab39711`).
  Provide an upstream update script. Verify source manifests in local builds
  and CI, rejecting added, changed or missing files. Keep adapters outside
  pinned sources. Edit the URL and commit in `dependencies.lock.json` for
  an upgrade, then run `python tools/dependencies.py --update SDL3` or
  `python tools/dependencies.py --update imgui` and review the new digest.
- [x] Port startup, windows, events, DPI, ImGui integration, builds and release
  packaging. Run the shortcut checks before retiring SDL2.
- [x] Normalize native SDL3 pen events first. Adapt EasyTab, Wintab and Windows
  Ink as a selectable fallback. Suppress pen-generated mouse aliases.
- [x] Supplement SDL3 pen events on Windows with coalesced history before
  dispatch. Run `--tablet-focus` to compare a simulated 240 Hz curve with
  legacy samples and smoothed strokes across 5–240 FPS and stalled frames.

## 1a. Live localization

- [x] Select English or Spanish in the Language menu and persist the choice.
  Use `src/ui/messages.inl` for paired entries and `python tools/check_catalog.py`
  to check format arguments and common ImGui call sites.

- [x] Move tool names, runtime status and selection messages, optimization,
  layer defaults and renderer warnings into the paired catalog.
- [x] Localize application-controlled dialog titles, messages, error paths
  and file filters. Keep user content, document keys and action IDs stable.
  Use the selected locale for new layer, bookmark and brush preset names.
- [x] Test both locales and remapped hints. Verify paired strings, format
  arguments and explicit ImGui ID suffixes. Start with English when the
  locale file is unavailable or unrecognized.
- [ ] Inspect all panels, native file chooser controls and modal dialogs in
  both languages for truncation and missing glyphs. Verify focus and edits
  when switching languages, including UI owned by the operating system.

## 2. Canvas and rendering

- [x] Provide a framework document, layers, masks, undo/redo, bounds queries,
  independent viewports and immutable snapshots with revision checks.
- [x] Verify dirty-tile reuse, cancellation, transparent layers, masks,
  erase, cut and spectral blur. Compare tiled and single-pass results.
- [x] Verify Vulkan UI composition, texture orientation, resize and OpenGL
  fallback. Run both standalone renderers with resize and pixel checks.
- [x] Remove the hidden OpenGL drawable, canvas worker and framebuffer
  readback from the Vulkan path. Load GL entry points through SDL only
  when the OpenGL backend starts. Test the editor without a GL context.
- [x] Render live MLT strokes, nested groups and stacked blur passes with
  the framework CPU rasterizer. Upload changed tile bounds, sample from
  the composed pixels and render exports from a separate snapshot.
- [x] Replay the initial Vulkan snapshot on a worker while presenting the
  blurred saved preview. Join on cancellation and publish on the window thread.
- [x] Prepare navigation frames on a worker. Cancel superseded views,
  reproject completed textures and publish only matching snapshots.
- [x] Prepare live edits on the Vulkan worker after the initial frame.
  Keep the displayed texture until a replacement is ready. Publish completed
  prefixes while a stroke grows, reject replaced samples and export from an
  independent snapshot. Test cancellation, in-place edits, undo and fallback.
- [x] Restrict dirty bounds to the changed range of strokes, including
  insertions and removals under unchanged layers. Test against cold replay.
- [x] Preserve subpixel stroke centers through zoom, mirroring and tile
  translations. Snap centers of marks with radii below a quarter pixel
  to merge coincident samples at overview scales.
- [x] Profile foreground preparation during sustained drawing. Clip GPU
  dispatches to changed pixels and downstream filter margins. Check the
  final stroke against independent export and restore the prior pixels.
- [x] Cache a full-resolution Vulkan border for same-scale pans. After
  600 ms at rest, render up to 256 pixels per side using the normal filter
  dependencies and a grid anchored to the drawing. Keep the overlap and
  refill exposed strips after moving more than half the margin. Limit the
  retained texture to half the navigation budget and at most 64 MiB.
  Verify rotated and mirrored drags, edge pixels against fresh export,
  cancellation, sampling, scene changes and zoom invalidation.
- [ ] Reduce synchronous work for initial frames without an embedded
  preview, resize and background changes. Retain a synchronous fallback
  for failed worker launches.
- [ ] Measure long filter chains and video export on the local GPU. Test
  against untiled reference images around the 256-pixel sampling limit.
- [ ] Replace the separate editable model and close the remaining fidelity
  gaps in brush spacing, pressure, smoothing and blur.
- [x] Retire bitmap tips, presets and their stroke history on both backends.
  Warn before discarding referenced strokes and invalidate the file preview.
- [x] Bin brush samples into adaptive cells and dispatch Vulkan compute
  through SDL GPU. Compare effects and fractional exports with CPU pixels,
  including tile boundaries, high precision and recovery after fallback.

### Vulkan effect coverage

| Operation | Current implementation |
| --- | --- |
| Round, rounded rectangle, bristle, eraser | Shared sampling, Vulkan coverage and blending. Bristle buildup and spacing can differ from OpenGL. |
| Layer and group opacity, preserve opacity | Vulkan compute through eight levels including the top layer. |
| Stroke masks and selection fills | Test even-odd polygon coverage per pixel. Intersect chained masks, including inverted regions. |
| Brush blur and opacity smoothing | Use Gaussian weights with the OpenGL brush sigma (one sixth of the projected radius). Only bins under the brush and its sampling margin pause for filtering. |
| Layer blur | Use separable box weights with fractional outer taps. |
| Spectral blur | Encode seven pigment bands once per source pixel using the CPU model's tables. Filter and decode on the GPU. |
| Eyedropper, membrane and save preview | Read the completed GPU image on demand or reuse the CPU pixels. |
| Image and video export | Render an independent snapshot offscreen. For fractional crops, resample the integer zoom on the GPU before readback. Final lasso clipping and file encoding remain on the CPU. |
| Navigation cache | Reproject recent views during motion, then restore or redraw the settled view. |
| Stroke buffer | Restore matching whole frames on undo. The same memory budget may cover fewer steps than OpenGL's patch cache. Eviction leaves document history intact. |
| Opening animation | Blur the embedded preview once. Animate while the worker renders, then fade into the completed view. |
| High precision | Blend into RGBA16F and dither to display bytes. CPU tiles retain 16-bit channels through composition when the GPU path is unavailable. |
| Fast liquefy | Warp a temporary texture during a drag. Redraw edited strokes on release. |

Use `--vulkan-only` on the test executable to exercise the editor without
starting OpenGL. The `--vulkan` test also checks switching back to OpenGL.

Unchanged views reuse the output texture. Walk visible layers in reverse
to find the pixels each filter needs, then replay the clipped strokes in
paint order. Up to three threads prepare independent tiles. Submission
shares a scratch buffer of at most 121 MiB and limits background rendering
to two outstanding tiles. Dense areas can use 8-pixel cells. Bound the
inner loop per stroke so unrelated overlapping strokes can share a cell.

Vulkan and CPU rendering share filter weights and a 256-pixel sampling
margin. Very large kernels and long filter chains are approximated at that
limit. OpenGL uses cascaded filters, so the results can differ slightly.

Vulkan submits up to 64 filters at a time, preserving the tile's stroke
cursor and layer stack across batches. CPU fallback covers unavailable
GPU resources, deeper layer trees, masks over 16,384 vertices or far
outside local precision, and tiles exceeding the 64 MiB command budget.
Both paths limit a render to 64 megapixels. If GPU scaling fails,
resample the source on the CPU.

The normal build embeds the checked-in shaders through shadergen.
Regenerate them from the repository root with these commands.

```sh
glslangValidator -V -Os src/shaders/compute/canvas.comp -o src/shaders/compute/canvas.spv
glslangValidator -V -Os -DHIGH_PRECISION src/shaders/compute/canvas.comp -o src/shaders/compute/canvas16.spv
glslangValidator -V -Os src/shaders/compute/finish.comp -o src/shaders/compute/finish.spv
```

### Backend integration
- [x] Select OpenGL or Vulkan before window creation, persist the preference
  on OK and show the active backend, restart and override state in Settings.
- [x] Accept a host renderer and optional Vulkan device. Verify resize,
  partial uploads, unchanged frames, undo and teardown on both backends.

- [ ] Share scene traversal, tile invalidation and paint operations. Keep
  shaders, resource lifetime, synchronization and presentation backend-specific.
- [x] Test worker cancellation, stale frame rejection and GPU completion on both.
- [ ] Compare both backends against baseline scenes for masks, blending,
  bristles, blur, preview and export. Define image tolerances per effect.
  Track input latency, frame times and memory use on the same hardware.
  Measure through completed pixel readback after previews and pending jobs
  clear. Track the largest frame gap separately during rapid zoom.
- [x] Check Vulkan against CPU tiles within 2 byte levels per channel and
  fractional exports within 3. Check the blurred half-plane response one
  standard deviation outside its edge at five zooms (40 ± 3 out of 255).

## 3. Brushes, tools and documents

- [x] Share stroke sampling between SDL geometry and custom tip renderers.
- [x] Expose pressure and tilt smoothing, round, rectangle, bristle, speckle,
  erase, cut, blur, spectral blur and selection fill without bitmap mode.
- [x] Provide extensible pointer tools, freehand, line, rectangle, lasso,
  view navigation, affine edits, vertex liquefy, perspective projection,
  color sampling and a shared membrane flood and gap-closure implementation.
- [ ] Match the editor's remaining grid, selection splitting, vector cut,
  five-point guides, membrane contour fitting and detailed brush behavior.
- [ ] Register reusable painting, primitive, selection, navigation, transform,
  liquefy, membrane, sampling and perspective tools. Route Milton shortcuts
  through the same actions and rerun the baseline input checks.
- [x] Keep MLT for editor documents. Test the in-memory adapter with deep
  coordinates and chained masks after loading MLT. Retire the MLTA export
  command and freeze the draft codec for existing example files.

- [x] Verify standalone examples, targeted tests and normal Milton builds on
  Windows and Linux via WSL. Preserve unity fragment ownership during extraction.

## 4. Optional acceleration research (deferred)

- [ ] Optimize standalone CPU-only rendering after the GPU milestones.
  Maintain CPU correctness checks and emergency recovery in the meantime.
- [ ] Profile tile reconstruction, spectral blur, bristle generation and
  selection processing. Compare portable GPU compute with vendor options such
  as CUDA only for measured bottlenecks. Include transfer and synchronization
  time. Require equivalent output and a portable fallback without vendor SDKs.

## Hardware-dependent validation (deferred)

These checks need equipment outside the current setup. Keep them separate
from local regression tests and software fallback checks.

- [ ] Compare native SDL3 pen input with the legacy adapters on physical
  tablets. Check pressure, tilt, eraser, packet history, latency, focus,
  shortcuts and gesture conflicts in the inspector and editor.
- [ ] Exercise physical international keyboard layouts with tablet gestures.
- [ ] On additional GPU vendors and low-memory adapters, repeat dense masks,
  long filter chains, video export, sustained drawing and cache eviction.
  Compare output and completed-frame timings with the same scenes, viewport,
  precision, 64-megapixel frame limit and 256-pixel margin.

## 5. Final source attribution audit

- [x] Record [initial comparison evidence](SOURCE_AUDIT.md) for the SDL3 migration.
- [x] Fetch [original Milton](https://github.com/serge-rgb/milton) master and
  record its resolved commit at audit time. The planning reference is
  `768c0351fd7a221ec047fe91c85830f544a76661`. Compare against upstream
  history as well as the current tree. Follow renames, splits, copied functions
  and shaders. Use local history to identify headers added during later work.
- [x] Prefer independent implementations where practical. Retain Sergio
  Gonzalez's notices on reused or adapted original work, including portions
  of mixed files. Preserve other contributors' notices and license terms.
  Remove unsupported boilerplate where provenance is clear. Do not add
  personal copyright claims to purely AI-generated code.
- [ ] Record evidence for each correction and flag uncertain cases for review.
  A missing upstream filename alone is insufficient evidence for removal.
  Leave pinned dependencies intact. Verify the final diff and rerun checks.

# OpenGL canvas-space tile renderer

Implemented on `feature/canvas-tile-cache`. Original strokes remain authoritative;
there is no canvas-format change or permanent flattening.

## Implemented

- [x] Windows OS-managed mouse brush outlines, cached by size/shape/orientation.
  While the pen is in proximity, draw its outline at the tablet position through
  contact and hover. Ignore mouse aliases and pressure resets on lift. Oversized mouse footprints
  retain an independently tracked native tip; their canvas preview can lag.
- [x] Prioritize brush resizing over reconstruction and fades. Hold the displayed
  canvas during scrubbing, brush-preview sliders, and size-shortcut settling,
  while updating size feedback; resume the fade without counting paused time.
- [x] Canvas pan/zoom/rotation preempt fades, including wheel and direct view
  changes. Show the transformed preview immediately without old-view blending.
- [x] Undo/redo, including selection history, preempt active and resize-paused
  fades. Show updated preview pixels without tile jobs; refine after settling.
- [x] Pump input before foreground compatibility tile jobs and yield when keyboard/mouse events
  await processing. Wake frame-cap waits on events and match shortcut modifiers
  from each queued key event rather than the latest keyboard state.
- [x] Keep window/event pumping, tablet/keyboard input, UI state, and navigation
  previews on the main thread. Run expensive reconstruction on a lower-priority
  worker with a separate shared OpenGL context and independently owned programs,
  buffers, framebuffer objects, and tile cache. The worker never pumps SDL input.
- [x] Transfer immutable scene snapshots with reference-counted stroke samples.
  Reuse unchanged sample arrays and worker geometry; retain only the latest
  queued request. Runtime content revisions do not change the canvas format.
- [x] Cancel obsolete requests at job boundaries without joining the worker.
  Publish only GPU-complete textures, reject stale generations, and
  wake the UI via completion events. Input handling never waits for the worker.
- [x] Preserve resize priority, previews, deterministic exports, and
  resident resolution reuse. Cancel pending work and release all worker-owned
  GL resources before deleting its context; report worker failures explicitly.
- [x] Avoid reallocating foreground viewport textures on same-size pan updates.
- [x] Initialize renderer dimensions together with its viewport textures, so
  same-size startup resume has a valid presentation size before its first
  frame without restoring per-pan resize housekeeping.
- [x] Retain full-quality same-view paint while drawing and committing strokes.
  Let in-flight drawing finish and display intermediate progress while keeping
  only the latest queued update. Navigation/history and incompatible edits still
  invalidate older frames immediately; new ink remains asynchronous.
- [x] Preserve the worker's full-quality replay prefix across same-view sample
  updates. Updating scene snapshots must not unconditionally invalidate cached
  blur replay prefixes; camera changes still update view state.
- [x] Reproject a pinned GPU snapshot during camera pan/zoom/rotation/flip/resize,
  instead of replaying foreground strokes. Skip the redundant foreground scene
  traversal while the worker owns rendering; do not resize textures or update
  picker resources on a same-size pan.
- [x] Fill newly exposed regions with asynchronous half-resolution, effect-free
  worker frames, reprojecting older compatible coverage rather than waiting for
  the newest camera request. Keep the original snapshot immutable through
  navigation and settling, then replace it as accurate paint completes.
- [x] Invalidate camera snapshots for history, selection transforms, and
  incompatible scene edits. Never pin placeholder background as artwork.
- [x] Retain full-quality views and asynchronous gap previews across camera
  gestures, with scene-revision checks, LRU texture eviction, and conservative
  screen-coverage culling. Clear flattened history for artwork/background edits.
- [x] Add a persistent Settings navigation-cache target (64–2048 MiB, default
  512 MiB), applied live and allocated on demand. This is additional to render
  buffers, the tile pool, and workspace, not a total-process VRAM cap. Preserve
  older settings and binding migrations when appending the new field.
- [x] Verify full/low-resolution revisits with the worker blocked, transformed
  coverage culling against unculled composition, actual GL texture deletion on
  budget reduction, edit/background invalidation, and old/new settings loading.
- [x] Generate near-area and whole-artwork 512-square previews after 200 ms of
  worker idle time. Prioritize new requests between jobs, skip live strokes, and
  use independent overview programs/geometry/targets to preserve replay reuse.
  Keep the two overview levels preferentially within the configured cache target.
- [x] Stream completed native-tile coverage as transparent partial frames over
  the retained preview. Remove whole-view fades from worker presentation;
  history/camera changes discard obsolete partial coverage immediately. Full
  replay fallbacks remain atomic and replace the preview without a fade.
- [x] Explicitly restore worker viewport/VAO state for full and reduced-resolution
  jobs so preview raster pixels correspond to their published camera metadata.
- [x] Show a noninteractive pulsing blue dot beside the resource readout during
  queued or active rendering, including full replay and idle peripheral previews.
  Hide it when idle or the readout is disabled, without treating stale foreground
  upload counts as work.
- [x] Show the eyedropper's currently picked color in a small bordered native
  cursor swatch, updated after sampling and cached by color/DPI rather than
  pointer position. Keep motion independent of GPU presentation; retain the
  plain crosshair for lasso and Alt hover, and the normal cursor over UI.
- [x] Match native swatch packing to the HSV selection, including mixed colors
  and gray. Keep tablet picking authoritative over mouse aliases, synchronize
  the native cursor to the pen without flushing samples, and use zero-based
  pixel bounds when sampling near canvas edges.
- [x] Pin the last completed full-quality frame for CPU-only eyedropper sampling.
  Read pixels on the rendering worker, transfer ownership with completed frames,
  and keep previews/partial results out of the sampling cache. Picking does not
  replay strokes or wait for GPU readback; map camera changes into the captured
  view and defer sampling nonblockingly until the first complete frame exists.

- [x] Canvas-space 256-pixel tile cores with sampling gutters and power-of-two
  resolution levels, including negative coordinates.
- [x] Per-layer paint tiles and composited-prefix tiles, validated against exact
  stroke/brush/effect metadata and lower-layer dependencies.
- [x] Content revisions independent of GPU geometry eviction, so moving the
  viewport or render origin does not invalidate unchanged paint.
- [x] Dirty-tile detection and earliest changed history positions for drawing,
  stroke edits, undo/redo, and layer changes.
- [x] Chronological pressure, eraser, legacy-stroke, and blur
  replay using the reference stroke renderer.
- [x] Replace per-color Preserve opacity histories with a single bounded
  max-alpha composite pass, reusing the old stroke bit, setting, and binding slot.
- [x] Reverse chronological filter-footprint expansion: dependent blur operations
  accumulate their required input padding rather than sharing a fixed halo.
- [x] Cross-layer padded input assembly for erasers followed by blur, preserving
  the existing lower-layer sampling behavior.
- [x] Separate paint/composition caching: layer-opacity changes can recomposite
  retained paint; lower-layer edits invalidate upper paint only where required.
- [x] Lazy allocation, LRU eviction, canvas-replacement cleanup, and a 128 MiB
  tile-texture budget. The reusable workspace has a separate 128 MiB limit that
  includes its possible blur-mask and filter intermediates.
- [x] Retain resident coarse and fine levels across navigation. Stop starting
  full-quality tile reconstruction jobs when navigation controls activate.
- [x] Keep legacy 50/100 ms whole-view fades for the foreground compatibility
  renderer, replacing interrupted fades rather than queueing them. Normal worker
  rendering instead reveals completed native tiles immediately over previews.
  Transition snapshots are separate from tile/workspace budgets.
- [x] Incremental idle reconstruction with an approximately 4 ms cooperative
  budget between GPU-completed jobs; publish completed tiles, not half-rendered
  intermediates. Revalidate jobs each frame instead of retaining obsolete view
  requests. Working strokes reconstruct eagerly on the worker, without making
  the input thread wait; newer samples supersede older queued requests.
- [x] Full-quality deterministic export through the reference renderer,
  independent of display tiles and navigation previews.

## Limits and follow-ups

- [ ] Trace the OpenGL frame gap when jumping directly from maximum
  zoom-out (scale 16777216) back to scale 103370 on a dense drawing.
  Reproduce after a sequence of settled zooms and distinguish event-loop
  stalls from time spent finishing background work.

- [ ] Replace conservative accumulated-padding replay with an operation-level
  tile dependency graph for extremely long overlapping blur histories. Jobs
  exceeding the workspace/dependency budget currently log a diagnostic and use
  full replay for correctness.
- [ ] Preempt large individual jobs and working-stroke reconstruction. The
  current cancellation boundary is between jobs, not inside GPU work. Driver
  contention and presentation can still delay visible pixels even though the
  input thread does not join reconstruction.
- [ ] Improve filtering and resolution selection during continuous zoom.
  Sampling cached raster tiles is not bit-identical to analytic stroke
  rasterization at arbitrary scales/rotations.
- [ ] Consider sharing empty tiles and storing reusable intermediate history
  checkpoints inside heavily edited tiles to reduce cold reconstruction.
- [ ] Benchmark very large canvases, many layers, sustained edits and cache
  eviction locally. See the deferred hardware checks for adapter coverage.

## Validation

The `--tile-cache` hidden-window GPU suite compares aligned tile rendering with
uncached full replay, checks internal boundaries, and reports the measured
maximum channel difference. Small RGBA8 resampling differences are expected;
native reference rendering remains available for exports and bounded fallbacks.
The suite also exercises mixed colors/pressure, repeated blur, erasers, lower
layer dependencies, transforms, working strokes, edits, undo/redo, layer
properties/order, save/load, budgeted refinement, and cache eviction.
Main-render integration checks held navigation without reconstruction, both
coarser and finer resident-level reuse, and preview-only cache cleanup. Cropped
2x exports are pixel-identical before and after tile/navigation activity, with
the view and navigation state preserved.
Whole-view fade checks cover endpoint/intermediate pixels, held previews, reversal,
timer wrap, immediate drawing, main-render undo/redo during active and resize-paused
fades, and main-render completion without tile replay.
Input-priority checks cover event-time shortcut modifiers, yielding before the
first/subsequent tile jobs without consuming queued keys, and resuming refinement.
Worker integration deliberately blocks reconstruction while queued pan and undo/
redo events are processed and displayed. It verifies immutable samples, latest-
request cancellation, zoom/resize, fade/resize interruption, unchanged-frame
reuse, output agreement with synchronous tiles within 2 LSB/channel, pixel-exact
exports during pending work, and shutdown/restart without losing the UI context.
Drawing checks retain rendered pixels with a blocked worker, display completed
intermediate samples despite a newer queued update, and compare pen, eraser,
blur, and committed strokes against synchronous tiles. Strokes
committed entirely between frames also retain rendered paint.
Worker reference-fallback checks verify that warmed pen, eraser, and blur
samples reuse their replay prefix. Blur after the active layer
still runs when its result depends on the new ink.

`--profile-canvas <path>` benchmarks a supplied current-version canvas in a
hidden window at its saved viewport, without saving it or loading user settings.
It reports a GPU-complete cold full replay and the number of blur applications.
It compares direct replay, the foreground tile/fallback path, and the worker
using growing strokes near the view's center-right. Each tool reports six warmed
updates after two warmup updates, including worker installation, reconstruction,
GPU-complete publication, and observed submission-to-display-texture time.
Worker reconstruction timing includes CPU submission; publication can include
waiting for previously submitted GPU work and is not isolated readback cost.
The worker's output is compared with synchronous rendering within 2 LSB/channel.
Warmed-update measurements exclude display refresh/presentation and the initial
cold rebuild, which can still be expensive after camera or history changes.
Navigation profiling also compares raw-stroke replay with snapshot presentation
for pan/zoom/rotation, both with a blocked worker and with live gap coverage.
It also waits for both idle overview levels and reports whole-artwork preview
content. Integration tests verify overview reprojection while the worker is
blocked, completed/transparent partial-frame pixels against full rendering,
immediate tile presentation/cancellation, and replay-prefix reuse after idle work.
Reprojection checks use an independent CPU texture sampler for pan, zoom,
rotation, mirroring, resize, and newly exposed regions (within 2 LSB/channel).
