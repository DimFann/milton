# Milton

Milton is a vector-based drawing & painting application designed to feel like raster-based art software.

The application enables deep zoom in and out, and virtually infinite canvas space.

## Fork Info

This fork adds some quality of life features I've been wanting for years, as well as some rendering & functionality improvements.

## Downloading

1. Download the Milton ZIP from [Releases](https://github.com/DimFann/milton/releases).
2. Extract the whole archive to a folder of your choosing.
3. Run `Milton.exe`.

On Linux, [build from source](#build-from-source).

![Milton drawing workspace](https://i.imgur.com/HrIxQx1.png)

## Notable additions

* SDL3 with native pen input and an optional legacy tablet input mode.
* Vulkan rendering alongside OpenGL. [Switch backends](#choosing-a-graphics-backend) without closing your drawing or losing undo history.
* Rebindable hotkeys.
* Reorganized UI, with dark mode and dockable panes and toolbars.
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
    * Arm with S and drag to outline an area. Drawing is clipped to it. The tool stays active.
      Shift+drag adds to the area, Alt+drag removes from it.
    * Press M for Membrane. Click to select enclosed areas or draw a loop around visible strokes.
      Wrap tension bridges valleys. Outside pressure seals narrow breaks and rounds exterior creases. Result smoothness fits a subpixel vector outline. Grow and Shrink use the Offset at the current zoom.
    * D to delete the strokes inside it
    * Ctrl+T (or Ctrl+drag) to transform the strokes inside it
    * Shift+F (or the Fill tool's button) fills it with the current color at the chosen opacity, without changing tools.
    * Ctrl+I to invert the selection within the current view, Ctrl+D to clear it.
    * Extremely large spans may be rejected with a precision warning.
* Common art program shortcuts:
    * Hold W or R and drag to rotate. Both keys can be rebound.
    * Hold Ctrl+Space and drag to zoom.
    * Hold Alt+RMB + scrub to resize brush, alternatively Ctrl+Alt+drag with LMB or the pen tip (PaintToolSai style, where the drag distance sets the brush width. You can switch this off in Settings).
    * Hold Alt for eyedropper, shows color preview.
    * Press V to flip canvas horizontally.
    * Hold Shift to lock cursor movement on X or Y axis.
* Tiled rendering and snapshot-based navigation for stroke-heavy files. You can change **Reduce blur banding** in Settings and restart.
* Layer merging/collapsing.
* 1,2,3, and 5 point perspective guides with stroke snapping
* Flight path recording with render-to-video.

## Build from source

Use CMake 3.20 or newer and Python 3.9 or newer. SDL3 and Dear ImGui are
bundled. Run the commands from the repository root. macOS is unsupported.

### Windows

Install Visual Studio or Visual Studio Build Tools with **Desktop development
with C++**, MSVC and a Windows SDK. Close Milton before rebuilding.

```powershell
.\build.bat
.\build\Milton.exe
```

### Linux

On Debian or Ubuntu, install the build dependencies and run Milton.

```sh
sudo apt update
sudo apt install build-essential cmake python3 pkg-config libxcursor-dev libxrandr-dev \
  libxtst-dev libxfixes-dev libxext-dev libwayland-dev libxkbcommon-dev \
  libgtk2.0-dev libx11-dev libxi-dev libgl1-mesa-dev
bash build-lin.sh
./build/Milton
```

## Notes from DimFann

* The changes made are just what work for how I draw. If you have suggestions DM me on Twitter, but the goal of this fork will mostly be to minimize friction with my workflow.
* The vast majority of changes I'll be making and pushing will be implemented by AI coding assistants.
  * At this point I don't think there's a clean/responsible path for a merge back into Milton.
  * While that repo seems inactive (Sergio got picked by the video game industry 🎉) I wouldn't want to burden anyone with a huge pile of vibe code if they're by any chance still watching pull requests.

**I take absolutely no credit for the hard work done by [Sergio](https://github.com/serge-rgb) and [all other original contributors](https://github.com/serge-rgb/milton/graphs/contributors?all=1), or by AI for that matter. I'm just someone who draws and really, really, really, misses Mischief.**

Please follow & support Sergio where possible.
* [Twitter/X - serge_rgb](https://x.com/serge_rgb)
* [Twitter/X - MiltonPaint](https://x.com/MiltonPaint)
* [Patreon](https://www.patreon.com/profile/creators?u=976794)

---

## Original README Items

![Original Milton logo](https://i.imgur.com/ADgRZUB.png)

Milton is made with love by Sergio Gonzalez with the help of [awesome
people](https://github.com/serge-rgb/milton/blob/HEAD/CREDITS.md).

[Original repository](https://github.com/serge-rgb/milton) · [Original README](https://github.com/serge-rgb/milton#readme)

## License

Milton is licensed under [GPLv3 or later](LICENSE.txt). See the
[credits](CREDITS.md) and [third-party notices](THIRD_PARTY_NOTICES.txt)
for the artwork and bundled components.

```text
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
```
