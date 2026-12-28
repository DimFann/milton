# Milton canvas replay benchmarks

The generator creates synthetic drawings at 1600 by 900 and scale 16,384
using the editor's brush records, merge operation and MLT writer. Replay
uses the camera stored in each file. The checked-in nightmare scene starts
at scale 16,940. Open a copy for hand editing so the saved camera stays
reproducible.

| Fixture | What to inspect |
| --- | --- |
| [TEST_nightmare.mlt](TEST_nightmare.mlt) | 829 strokes across 18 source layers, merged in stages. Broad blurs act on the merged paint before and after masks and bristles are added. Look for discontinuities at tile boundaries, especially at half zoom. |
| [TEST_effects_layers.mlt](TEST_effects_layers.mlt) | Twelve separate layers with soft rectangles, masks, erasures, Gaussian and spectral blur, opacity smoothing and layer effects. |
| [TEST_effects_merged.mlt](TEST_effects_merged.mlt) | The same 216 strokes and camera after eleven merge-downs. Compare the image and replay cost against the previous row. |
| [TEST_plain_merges.mlt](TEST_plain_merges.mlt) | 256 ordinary paint merges. The generator verifies that each merge keeps one stroke list without groups. |
| [TEST_blur.mlt](TEST_blur.mlt) | 144 overlapping blurs of two widths on 30 contrasting ribbons. Check smooth gradients and the transition to local filtering when zooming out. |
| [TEST_bristles.mlt](TEST_bristles.mlt) | 480 pressure strokes of 64 elliptical tips each, alternating isolated and overlapping coverage, plus 12 sharp erasures. |
| [TEST_masks.mlt](TEST_masks.mlt) | 48 intersected polygon masks clipping fills, soft rectangular strokes and erasers. The outer mask extends beyond the saved view. |
| [TEST_rect_pressure.mlt](TEST_rect_pressure.mlt) | Six broad rectangles with pressure rising from the narrow tip. Inspect continuous coverage and feathering at extreme zoom. |
| [TEST_opacity_layers.mlt](TEST_opacity_layers.mlt) | 64 overlapping layers at 6.1% opacity. Check accumulated rounding in both precision modes. |
| [TEST_opacity_merged.mlt](TEST_opacity_merged.mlt) | The same drawing after 63 merges. Compare against the unmerged scene within each backend and precision. |

## Measure replay

From the repository root on Windows, run

```powershell
.\build.bat test
python tests/benchmark/replay.py --runs 3
python tests/benchmark/replay.py --backend vulkan tests/benchmark/TEST_nightmare.mlt
```

On Linux, build the milton_tests CMake target. Use --exe to select its path
if it is outside build/. The script prints CSV. Each run starts a new process.
The first frame and each zoom wait for the requested image and GPU completion.
The last row measures a return to the starting camera with caches enabled.
Times exclude file parsing and the opening animation. Compare settled_ms
across runs on the same machine. submit_ms measures work on the calling thread.

## Pixel parity and sustained edits

Run from the repository root. The pixel comparison requires NumPy. It measures
the largest RGB channel error at each pixel on opaque exports, reports mean,
p99, p99.9 and peak, and enforces scene-specific thresholds. Compare merges
within a backend before comparing the backends to each other.

```powershell
python tests/benchmark/parity.py
./build/milton_tests.exe --profile-navigation vulkan tests/benchmark/TEST_rect_pressure.mlt
./build/milton_tests.exe --profile-geometry vulkan tests/benchmark/TEST_nightmare.mlt
./build/milton_tests.exe --profile-edits vulkan tests/benchmark/TEST_opacity_layers.mlt
```

Repeat with `opengl` on the same machine. Both edit profiles run 16 batches
of eight points on an unsaved copy using a 120 px radius and 70% strength.
The geometry profile isolates CPU editing. The edits profile also measures a
synchronous full-frame render and readback per batch, then 16 translated
flight frames without encoding. Byte counts exclude the warm-up. This is a
stress test and does not measure interactive preview latency.

For an interactive drag at the saved camera, compare the adaptive policy
with a forced full-quality correction. Repeat on OpenGL with the same file.

```powershell
./build/milton_tests.exe --profile-fast-drag vulkan tests/benchmark/TEST_nightmare.mlt
./build/milton_tests.exe --profile-force-refresh vulkan tests/benchmark/TEST_nightmare.mlt
```

Phases 0 through 3 measure warm-up, eight input points, pause correction
and release. A skipped phase 2 means the cached warp remains visible until
release. Times exclude the 150 ms pause timer and include GPU completion
in the last column. The document is left unsaved.

For live liquefy with Fast Preview disabled, use `--profile-live-left` or
`--profile-live-right` followed by the backend and MLT path. These start
at 34.3%, 53% or 63.3%, 65% of the saved view. Both push right in four
12 px steps, waiting for each render, then send 60 samples along a sine
curve at a target of 60 Hz. The radius is 120 px at 70% strength on all
visible layers. Published frames count new canvas revisions during motion,
excluding the final release. A busy renderer can stretch the input period.
Vulkan also reports the fraction of the viewport scheduled for update,
blur runs and reuse. Set `MILTON_PROFILE_OMIT_BLUR=1` only for a Vulkan
diagnostic that hides blur and opacity smoothing strokes from the renderer
while still deforming their geometry. This changes the picture and provides
a cost comparison only. Set `MILTON_PROFILE_DIVISOR` to 2 or 4 to test
a reduced render target while retaining the full input camera. This also
reduces the release frame for measurement and excludes upscaling. Leave
both variables unset for normal measurements.

## Renderer checks

Use the same device, precision, drawing and camera path. Measure first preview,
first complete GPU frame, settled zoom, input latency and export completion
separately. Time readback where required and exclude animation delays from GPU
timings. Require zero CPU raster retries for supported scenes. Exercise
Vulkan with OpenGL disabled and distinguish deliberately forced recovery.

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

For the dense blur regression, run `milton_tests --profile-blur-zoom vulkan <path>`
and repeat with `opengl`. Use a local copy of `20261205_221204.mlt` saved
at scale 4,449 or 14,915 with a 2560 by 1369 viewport. The read-only benchmark uses
the saved camera, high precision and a 2 GiB navigation budget. It times
each zoom after the previous redraw settles. The final return to the
saved view measures cache reuse separately. These timings exclude the
opening animation. Compare medians across three runs. The synthetic
interleaved-filter test in `--vulkan-only` also checks padded pixel work
independently of hardware speed.

## Regeneration

Use `--generate-extended-benchmarks` to replace only the rectangle and two
opacity fixtures. The optional command below **replaces all ten fixtures** in this directory.
It needs an OpenGL context for editor initialization. Run it from the repository
root and check both backends after changing the generator.

```powershell
.\build\milton_tests.exe --generate-benchmarks
```
