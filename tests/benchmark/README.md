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

## Regeneration

Use `--generate-extended-benchmarks` to replace only the rectangle and two
opacity fixtures. The optional command below **replaces all ten fixtures** in this directory.
It needs an OpenGL context for editor initialization. Run it from the repository
root and check both backends after changing the generator.

```powershell
.\build\milton_tests.exe --generate-benchmarks
```
