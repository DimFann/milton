# Milton source and distribution review

Reviewed [sdl3plus at 94f4079](https://github.com/DimFann/milton/tree/94f40793377a7881946410e746b12263b91f0758)
and the attribution changes recorded here against
[original Milton master at 768c035](https://github.com/serge-rgb/milton/tree/768c0351fd7a221ec047fe91c85830f544a76661).
The upstream reference was resolved with `git ls-remote`.

## Original Milton

All 74 upstream source files carrying Sergio Gonzalez's copyright notice
are accounted for. The 67 continuing files retain the original copyright
line, including edited and relocated files. Seven other files were split.
One continuing file, `milton.h`, also supplied a fragment. The 31 fragments
below credit the upstream portions, making 98 files with retained notices.
The original project license is GPL-3.0-or-later. Individual components
retain their own terms.

| Upstream file | Files containing credited portions |
| --- | --- |
| `src/gui.cc` | `src/ui/gui_layers_bindings.cc`, `src/ui/gui_main.cc`, `src/ui/gui_menu.cc`, `src/ui/gui_picker.cc`, `src/ui/gui_tools.cc` |
| `src/localization.cc` | `src/ui/messages.inl` |
| `src/milton.cc` | `src/app/milton_input.cc`, `src/app/milton_lifecycle.cc`, `src/app/milton_navigation.cc`, `src/app/milton_strokes.cc`, `src/app/milton_tools.cc`, `src/app/milton_transforms.cc`, `src/app/milton_view.cc` |
| `src/milton.h` | `src/canvas/canvas_state.h` |
| `src/persist.cc` | `src/persistence/persist_legacy.cc`, `src/persistence/persist_load.cc`, `src/persistence/persist_save.cc`, `src/persistence/persist_settings.cc` |
| `src/platform_windows.cc` | `src/platform/windows_input.cc`, `src/platform/windows_io.cc` |
| `src/renderer.cc` | `src/render/renderer_culling.cc`, `src/render/renderer_export.cc`, `src/render/renderer_frame.cc`, `src/render/renderer_immediate.cc`, `src/render/renderer_init.cc`, `src/render/renderer_outline.cc`, `src/render/renderer_resources.cc`, `src/render/renderer_strokes.cc` |
| `src/sdl_milton.cc` | `src/app/sdl_events.cc`, `src/app/sdl_lifecycle.cc`, `src/render/presentation.cc` |

## Evidence and decisions

- Compared the first copyright lines of all 67 continuing files with their
  upstream counterparts. This includes the two unchanged placeholders
  `texture_fill.v.glsl` and `localization_txt_enums.h` (identical Git blobs).
  Retained the 2019 date on `stroke_info.f.glsl` and the original README
  notice. The latter dates the original work, not all subsequent changes.
- Followed the subsystem moves in `92f1dcd`. Compared source across paths
  using whitespace-insensitive upstream blame, matching lines over 11
  non-space characters and overlapping 50-token sequences after removing
  comments and includes. Inspected short shaders, include lists and text
  entries separately. These checks locate shared material. Commit authorship
  alone cannot establish ownership, especially for imports.
- Scoped the five remaining generic split headers on `milton_tools.cc`,
  `sdl_events.cc`, `persist_legacy.cc`, `windows_input.cc` and
  `renderer_resources.cc` to their source files. In `messages.inl`, both
  English and Spanish entries survive from `localization.cc` (see
  `fbe0a52`). The credit covers the original entries in both languages.
- The upstream `tests.cc` helpers and persistence test (including `501282b`)
  survive in `src/tests/tests_core.cc`. Added a scoped source credit.
  The original `gl.h` and `gl_enums.inl` declarations also survive under
  `src/render/`. Neither upstream header carried a personal notice.
  EasyTab has its own credits and dedication. None of these files needed
  a newly assigned personal copyright.
- Retained the earlier removal of copied boilerplate from `gui_docking.cc`
  (local origin `8c49093`) and `flight_video.cc` (`521c948`). Replaced the
  remaining upstream links there with project license identifiers.
  Shared includes and routine texture setup in previews and widgets do
  not by themselves establish authorship of the surrounding implementation.

## Components and assets

The [distribution notices](THIRD_PARTY_NOTICES.txt) accompany the GPL,
credits, SDL3, Dear ImGui and Carlito license files. Review embedded
components when the [pins](dependencies.lock.json) change.

- The Spectral.js MIT notice applies to the seven-band adaptation shared
  by the pigment code, OpenGL shader and Vulkan compute path. The original
  source notices remain in place. The compute source points to the full text.
- Compared `third_party/Fxaa3_11.f.glsl` with the
  [GameWorks SDK 3.00 shader](https://github.com/hghdev/NVIDIAGameWorks-GraphicsSamples/blob/61350521f6b183d9f694f5c72c11efcf1a0cc665/samples/es3-kepler/FXAA/FXAA3_11.h).
  After stripping comments, whitespace and seven local configuration lines,
  all 810 remaining lines match the start of the SDK shader. Milton omits
  the console tail. Both the original NVIDIA disclaimer in `fxaa_docs.h`
  and the SDK redistribution terms are included. Both GPU paths use it.
- Checked the Khronos headers, EasyTab, Tiny JPEG, stb libraries and ctime
  against their in-tree notices. Preserved both the original Tiny JPEG
  header and its separate dedication. Reviewed the pinned archives for
  embedded fonts, data, loader code and platform components. The additional
  notices include the Proggy fonts, HIDAPI, YUV conversion, X11 helpers
  and Vulkan headers. Platform-specific entries may exceed the components
  linked into a particular executable.
- The original logo XCF matches upstream blob `3978063`. Perla Fierro's
  credit remains in `CREDITS.md`. The icon changed locally in `ca48649`
  and `f4bef68`. Toolbar assets and brush patterns also have local history.
  No separate license or authorship information was found for those local
  assets. Their commit history alone does not establish who created them.

## Maintaining the review

Follow the [attribution guidelines](.github/copilot-instructions.md).
For each release, check the staged files and extracted archive against the
source notices and the licenses from the locked dependencies. Keep matching
source and build instructions available for the distributed revision.
