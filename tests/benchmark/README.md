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

The optional command below **replaces all seven fixtures** in this directory.
It needs an OpenGL context for editor initialization. Run it from the repository
root and check both backends after changing the generator.

```powershell
.\build\milton_tests.exe --generate-benchmarks
```
