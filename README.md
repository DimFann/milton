# Milton
Milton is a vector-based drawing & painting application designed to feel like raster based art software.

The application enables deep zoom in and out, and virtually infinite canvas space.


## Embedding the experimental canvas

The [minimal SDL3 client](examples/minimal_canvas.cc) owns its window, renderer
and event loop. To use the same code from another CMake project with Milton
checked out under `milton`, add the following after defining your app target.

```cmake
find_package(SDL3 CONFIG REQUIRED)
add_subdirectory(milton/src/framework)
target_link_libraries(my_app PRIVATE mlt::sdl3)
```

Use `mlt::canvas` for CPU-only code. Include `tools/controller.h` for input
capture and drawing, `brushes/sampler.h` for custom tips, and
`integration/sdl3/canvas.h` for rendering. A document stores committed strokes
and the active preview. Each view has an independent center, pixel anchor
and scale in canvas units per pixel. Keep the selected tool alive while the
controller uses it. Pass pressure in [0, 1] and the tip angle in radians.
Cancel capture on focus loss. Clear the render target before calling
`SDLCanvas::draw` and present it afterwards.

Keep one `SDLCanvas` per view to reuse its texture. Call `release()` or
destroy the canvas before destroying its SDL renderer. Both the example
and Milton support OpenGL and Vulkan.

## Choosing a graphics backend

In **Settings → Rendering → Graphics backend**, choose OpenGL (the default)
or Vulkan and click **OK**. Milton briefly replaces the window and keeps
your open canvas, unsaved edits and undo history. If the switch fails,
the previous backend stays active. Set `MILTON_RENDERER=opengl` or
`MILTON_RENDERER=vulkan` to override the saved choice at launch.

Both backends open and save MLT files. Vulkan runs without OpenGL and
uses GPU compute for brushes, masks, fills, blur and scaled exports.
Settings shows when the canvas falls back to CPU rendering. See the
[roadmap](TODO.md) for coverage and current differences.

**Legacy drawings** — Milton warns before dropping bitmap brush strokes
and their undo entries. Keep a separate copy of older files if you need
those strokes. Saving or autosaving over the original removes them.

# Fork Info
This fork adds some quality of life features I've been wanting for years, as well as some rendering & functionality improvements.

### Downloading

1) Download milton-YYYYMMDD.HHmmss.zip from [Releases](https://github.com/DimFann/milton/releases).
2) Extract to a folder of your choosing.
3) Run milton.exe

![New UI](https://i.imgur.com/HrIxQx1.png)

### Notable additions
* Rebindable hotkeys.
* Reorganized UI, with dark mode. Drag a title bar to float Color, Layers, Bookmarks, Tool Options, or Perspective, or dock it at either edge. Drop panes near the outside edge to dock them between the toolbar and the window edge. Drag the toolbar by its top grip to switch sides or drop it just inside a pane column.
* Resource usage readout.
* Pressure response tuning and pressure, position, and tilt smoothing under Tablet Input in Settings.
* 16 bit color values (up from 8) for smoother stroke appearances.
* Improved/expanded color picker.
* Better precision for stroke placement.
* Allow for deeper zoom, start canvas zoom further out for more in/out by default.
* Variable hardness for brush and eraser + other brush options & tilt support.
* Round, rectangular and bristle brushes. Bristle brushes embed SPKL maps of up to 64 circles or ellipses in each selectable stroke. By default, opacity builds up only between strokes. Enable Bristle Overlap in a preset for buildup within a stroke too. Preserve opacity overrides both modes. Use Corner Radius to round rectangle corners.
* Blur brush (F), with optional **Spectral mixing** for pigment-like color blends.
* Liquefy (Q) pushes strokes on the active layer, including fills and clipping boundaries. Enable All visible layers in Tool Options to push across layers. Resize its circular brush with the usual shortcuts, adjust Strength in Tool Options, or turn off Fast preview to render the edited strokes live.
* Selection:
    * Arm with S and drag to outline an area; drawing is clipped to it. The tool stays active:
      Shift+drag adds to the area, Alt+drag removes from it.
    * Press M for Membrane. Click to select enclosed areas or draw a loop around visible strokes.
      Wrap tension bridges valleys. Outside pressure seals narrow breaks and rounds exterior creases. Result smoothness fits a subpixel vector outline. Grow and Shrink use the Offset at the current zoom.
    * D to delete the strokes inside it
    * Ctrl+T (or Ctrl+drag) to transform the strokes inside it
    * Shift+F (or the Fill tool's button) fills it with the current color at the chosen opacity, without changing tools.
    * Ctrl+I to invert the selection within the current view, Ctrl+D to clear it.
    * Extremely large spans may be rejected with a precision warning.
* Choose English or Spanish from the **Language** menu.
* Common art program shortcuts:
    * Hold W or R and drag to rotate. Both keys can be rebound.
    * Hold Ctrl+Space and drag to zoom.
    * Hold Alt+RMB + scrub to resize brush, alternatively Ctrl+Alt+drag with LMB or the pen tip (PaintToolSai style: the drag distance sets the brush width; can be switched off in Settings).
    * Hold Alt for eyedropper, shows color preview.
    * Press V to flip canvas horizontally.
    * Hold Shift to lock cursor movement on X or Y axis.
* Tiled rendering and snapshot-based navigation for stroke-heavy files. **Reduce blur banding** defaults to on if Windows detects at least 4 GiB of dedicated VRAM. You can change it in Settings and restart.
* Layer merging/collapsing.
* 1,2,3, and 5 point perspective guides with stroke snapping
* Flight path recording with render-to-video.


### Current Limitations
* Tablet input defaults to SDL3. To try the previous driver path, select **Settings → Tablet Input → Legacy tablet input** and restart. Physical tablet support still needs validation.
* Builds and runs on linux, have not validated all features & tablet functions.
* No MacOS support, I have no way to validate this.

### Building - Windows

Install Visual Studio or Visual Studio Build Tools with the **Desktop development with C++** workload, including MSVC and a Windows SDK. Install CMake 3.20+ and Python 3.9+ on PATH. SDL3, Dear ImGui, and the other third-party dependencies are bundled in this repository.

Close Milton before rebuilding. From the repository root, run:

```bat
.\build.bat
```

The script initializes the compiler environment automatically and builds the x64 application to `build\milton.exe`. `build.bat test` builds a separate `build\milton_tests.exe`; tests use a separate configuration folder.

### Building - Linux

On Debian or Ubuntu, install the compiler, CMake, and the development libraries required by the build:

```sh
sudo apt update
sudo apt install build-essential cmake python3 pkg-config libxcursor-dev libxrandr-dev libxtst-dev libxfixes-dev libxext-dev libwayland-dev libxkbcommon-dev libgtk2.0-dev libx11-dev libxi-dev libgl1-mesa-dev
```

SDL3 and Dear ImGui are bundled. From the repository root, build with:

```sh
./build-lin.sh
```

The script verifies the bundled sources, builds the SDL3 library and then builds Milton with CMake. The executable is written to `build/Milton`.

### Notes from DimFann
* The changes made are just what work for how I draw. If you have suggestions DM me on Twitter, but the goal of this fork will mostly be to minimize friction with my workflow.
* The vast majority of changes I'll be making and pushing will be implemented by Copilot (AI). 
  * At this point I don't think there's a clean/responsible path for a merge back into Milton.  
  * While that repo seems inactive (Sergio got picked by the video game industry 🎉) I wouldn't want to burden anyone with a huge pile of vibe code if they're by any chance still watching pull requests.

**I take absolutely no credit for the hard work done by [Sergio](https://github.com/serge-rgb) and [all other original contributors](https://github.com/serge-rgb/milton/graphs/contributors?all=1), or by Copilot for that matter. I'm just someone who draws and really, really, really, misses Mischief.**

Please follow & support Sergio where possible.
* [Twitter/X - serge_rgb](https://x.com/serge_rgb)
* [Twitter/X - MiltonPaint](https://x.com/MiltonPaint)
* [Patreon](https://www.patreon.com/profile/creators?u=976794)

---
### Original README Items

![MiltonLogo](http://i.imgur.com/ADgRZUB.png)

[search-rgb/milton - Github](https://github.com/serge-rgb/milton)

[serge-rgb/milton - README.md](https://github.com/serge-rgb/milton/blob/master/README.md).

#### License

See [credits](CREDITS.md) and [third-party notices](THIRD_PARTY_NOTICES.txt) for the original Milton work and bundled components.

```
Milton

Copyright (C) 2015 - 2018 Sergio Gonzalez

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.

Thanks
```

#### Credits
Milton is made with love by Sergio Gonzalez with the help of [awesome
people](https://github.com/serge-rgb/milton/blob/master/CREDITS.md).

