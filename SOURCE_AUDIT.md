# SDL3 migration source review

The reference for this pass was [Milton master at 768c035](https://github.com/serge-rgb/milton/tree/768c0351fd7a221ec047fe91c85830f544a76661).
The local behavior baseline was `5714f40`.

## Retained portions

These fragments contain sequences from upstream files carrying Sergio Gonzalez's
notice. The notices refer only to the reused portions. The last column gives
the longest consecutive match after removing whitespace and excluding lines
of 12 or fewer non-space characters and lines starting with comment markers,
asterisks or preprocessor directives. The counts help locate shared code.
They cannot identify the author of a particular change.

| Local file | Upstream source | Matching lines |
| --- | --- | ---: |
| `src/app/milton_input.cc` | `src/milton.cc` | 14 |
| `src/app/milton_lifecycle.cc` | `src/milton.cc` | 50 |
| `src/app/milton_navigation.cc` | `src/milton.cc` | 23 |
| `src/app/milton_strokes.cc` | `src/milton.cc` | 22 |
| `src/app/milton_transforms.cc` | `src/milton.cc` | 19 |
| `src/app/milton_view.cc` | `src/milton.cc` | 24 |
| `src/app/sdl_lifecycle.cc` | `src/sdl_milton.cc` | 16 |
| `src/render/presentation.cc` | `src/sdl_milton.cc` | 7 |
| `src/persistence/persist_load.cc` | `src/persist.cc` | 26 |
| `src/persistence/persist_save.cc` | `src/persist.cc` | 37 |
| `src/persistence/persist_settings.cc` | `src/persist.cc` | 11 |
| `src/platform/windows_io.cc` | `src/platform_windows.cc` | 60 |
| `src/render/renderer_outline.cc` | `src/renderer.cc` | 19 |
| `src/render/renderer_culling.cc` | `src/renderer.cc` | 14 |
| `src/render/renderer_export.cc` | `src/renderer.cc` | 41 |
| `src/render/renderer_frame.cc` | `src/renderer.cc` | 25 |
| `src/render/renderer_immediate.cc` | `src/renderer.cc` | 34 |
| `src/render/renderer_init.cc` | `src/renderer.cc` | 46 |
| `src/render/renderer_strokes.cc` | `src/renderer.cc` | 10 |
| `src/ui/gui_layers_bindings.cc` | `src/gui.cc` | 11 |
| `src/ui/gui_main.cc` | `src/gui.cc` | 46 |
| `src/ui/gui_menu.cc` | `src/gui.cc` | 23 |
| `src/ui/gui_picker.cc` | `src/gui.cc` | 70 |
| `src/ui/gui_tools.cc` | `src/gui.cc` | 7 |

The history and canvas declarations in `src/canvas/canvas_state.h` moved from
the local `milton.h` split and retain the upstream `src/milton.h` notice.
The notice in `src/ui/messages.inl` covers the retained English text from
`src/localization.cc`.

## Removed boilerplate

- `src/ui/gui_docking.cc` originated locally in `8c49093`. Its docking
  implementation had no matching substantive lines in the upstream source.
- `src/app/flight_video.cc` originated locally in `521c948`. The single
  matching graphics call was insufficient to attribute the video exporter
  to upstream.

## Framework extraction review

Rechecked the upstream master ref at the same commit. Compared 91 matching
source paths with upstream line history using whitespace-insensitive Git
blame, including the original files for the split fragments above.
For the SDL lifecycle comparison, history was bounded at January 2016
because earlier blobs were unavailable locally. Of 191 matching distinct
substantive lines in that fragment, 184 traced to Sergio Gonzalez. The
seven files without substantive matches under the filter are mostly
preprocessor directives or empty placeholders. They retain their original
upstream notices. The migrated fragments with substantive matches include
lines attributed to Sergio Gonzalez. Additional authors occur in upstream
history. This check does not assign authorship to an entire mixed file.

The CPU spectral code in `src/brushes/pigment.h` uses the seven-band data
from the local spectral shader and keeps Ronald van Wijnen's MIT notice.
The membrane and speckle routines came from this fork's selection and brush
code. No new Sergio Gonzalez notice was applied to these extractions.

## Remaining review

Repeat the comparison at the final migration commit. Examine individual
functions and shader history, including renamed or heavily edited code that
line matching can miss. Review ambiguous existing notices before changing them.
Keep third-party notices with the dependencies.
