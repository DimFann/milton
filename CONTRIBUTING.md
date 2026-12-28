# Contributing to Milton (this fork)

Thank you for taking the time to contribute to Milton! :)

## How can I contribute?

### Submitting bug reports.

- Whenever possible, include a way to reproduce the bug and a thorough text description.
- Pictures, videos, crash dumps, and if relevant, MLT files, are all helpful.
- Include your operating system, tablet hardware, choice of driver if applicable (OTD/other or Wacom/Huion/XP-Pen,etc).
  - I am personally able to test Windows 10/11, Linux. Huion & Wacom. OpenTabletDriver.

### Submitting feature/change requests.

- If you have ideas that would believe would fit well in this for feel free to submit an issue describing the idea and how you'd expect it to work. If it's a good fit for what I'm trying to accomplish with my own changes I'll look into including it.

## Code contributions?

- For this fork, this may not be possible.
- While this fork is now approaching something that I might use on a daily basis there's still room for me to make sweeping changes that make accepting code contributions difficult.
- You can submit them, and I will review them, but if they conflict with any pending changes I have, or don't quite fit in with what I'm trying to do I can't guarantee that won't be lost effort.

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

For a host-managed Vulkan device, pass its `SDL_GPUDevice*` as the third
argument to `mlt::create_renderer(window, backend)`. Destroy the renderer
before destroying the device or window. See the [benchmark guide](tests/benchmark/README.md)
for renderer checks.

---


# Code of Conduct
1. Put yourself in the shoes of others.
2. Be respectful.
3. Don't take yourself too seriously.
