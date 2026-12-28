# Repository organization

- Treat `src/` as a feature-oriented tree, not a catch-all. Put application flow
  in `src/app/`, UI behavior in `src/ui/`, canvas and selection models in
  `src/canvas/`, GPU code in `src/render/`, file formats in `src/persistence/`,
  OS integration in `src/platform/`, and low-level shared helpers in
  `src/support/`. Keep shaders grouped by rendering responsibility under
  `src/shaders/`, and tests under `src/tests/`.
- The application is a unity build. `src/unity.cc` is the top-level ownership
  map and must preserve source-order dependencies. Split a large subsystem into
  named `.cc` fragments, add them to its local aggregator, and never compile the
  fragments as separate translation units.
- Keep ordinary implementation files focused and preferably below 800 lines.
  Split by responsibility before adding a new feature to a file approaching
  1,200 lines. A larger generated, vendored, or deliberately linear file is
  acceptable only when splitting would obscure its behavior or break generated
  output.
- Keep `.h` files as stable interfaces: declarations, types, and narrowly scoped
  public contracts. Avoid expanding central headers merely to share
  implementation details between unity fragments; reuse an existing subsystem
  boundary or add a small dedicated interface instead.
- Keep SDL3 and Dear ImGui pristine. Never patch either archive or its build
  copy. Put project adapters in project sources. For upgrades update the
  upstream URL and commit in `dependencies.lock.json`, run
  `python tools/dependencies.py --update SDL3` or
  `python tools/dependencies.py --update imgui`, and review the archive digest.
- Do not reorganize `third_party/`. Generated files (`src/shaders.gen.h` and
  `src/icons.gen.h`) must be updated through `shadergen`, not edited by hand.
  Add a shader to the matching functional directory and to `shadergen.cc`.
- Put a test beside tests for the same subsystem in `src/tests/`. Update the
  test aggregator there rather than adding project test code to the production
  tree or directly to `src/unity.cc`.
- Build-path changes must update every entry point that consumes a moved file:
  local unity aggregators, `src/unity.cc`, `CMakeLists.txt`, build scripts,
  release scripts, and cleanup scripts as applicable. Keep scripts anchored to
  the repository root. Verify with the targeted test command and a normal
  application build.
- When reorganizing code, move complete functions and preserve their original
  unity order. Do not mix a refactor with behavior changes unless the behavior
  change is covered by focused tests.

# Attribution and licenses

- Honor Sergio Gonzalez and the original Milton contributors by keeping the
  existing copyright and GPL notices on upstream files, including files that
  have been renamed, moved or edited here. The project uses GPL-3.0-or-later.
- When splitting a file or adapting a function, shader or asset, carry the
  relevant notice with the reused material. Name its original path and scope
  the credit to those portions. See [the source review](../SOURCE_AUDIT.md).
- Start new work with a fresh file header. A personal copyright line belongs
  only where the history supports it. Please avoid copying a neighboring
  file's attribution or assigning personal authorship to generated content.
  A project license identifier alone is sufficient for new project code.
- If the origin is unclear, preserve existing notices and record the question
  for review. Check upstream history before changing a credit.
- When adding or updating dependencies, fonts, artwork or shader code, verify
  their licenses, including embedded components. Update the
  [distribution notices](../THIRD_PARTY_NOTICES.txt) and check that the
  application build, standalone folder, release ZIP and installer include
  the applicable licenses and credits.

# GPU-first rendering and OpenGL/Vulkan parity

- Assume a working GPU. Keep painting, masks, filters, compositing, previews
  and export scaling on the GPU. Use the CPU for document edits, precise
  geometry preparation, scheduling and file I/O. Limit readback to the data
  a consumer needs. Defer CPU-only performance work unless requested.
- Preserve the same editing capabilities, document semantics and final
  image quality across backends. Keep hardware limits out of the document
  model and file format. Each backend must run independently of the other.
- Share brush and compositing rules, canvas coordinates, dirty regions,
  tile dependencies, cache invalidation and export planning in the framework.
  Carry proven improvements from either renderer into the other where useful.
  Use OpenGL's responsive navigation and localized redraw as baselines.
- Branch inside the backend when an API requires it or measurements show
  a benefit in latency, throughput or memory use. For example, OpenGL can
  scissor a draw while Vulkan dispatches only affected compute workgroups.
  Keep shader layouts, resource handles, batching and synchronization local
  to each backend. Document the reason for a split and verify equivalent
  output. Include before-and-after measurements for optimizations.
- On resource pressure, try bounded GPU retries such as smaller tiles,
  paged commands or multiple passes. Preserve unaffected work. Keep CPU
  rasterization for reference tests and last-resort recovery. Log the
  fallback reason and restrict recovery to the affected region when possible.
- For rendering changes, compare both backends on the same scene, camera
  path and precision. Check settled pixels, tile seams and exports. Measure
  preview responsiveness separately from completed redraws. Verify supported
  workloads stay on the GPU and exercise Vulkan with OpenGL disabled.
  See [rendering priorities](../TODO.md#rendering-priorities) for specific scenarios.

## Rebuilding Vulkan shaders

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

# Cross-platform build verification

- During development, build and test on your development platform. When the
  change is complete, run the normal application build on the development
  platform and every other supported platform. Verify Windows and Linux
  regardless of where development took place. Use WSL for the Linux build when
  developing on Windows. Include macOS once the project supports it, regardless
  of which platform you develop on.
- Fix build failures and rerun the affected builds until all supported platform
  builds pass. If a platform cannot be verified, report the specific blocker
  and which builds passed.

# Documentation

- Edit the repository's root `README.md` only when the user explicitly asks
  for a change to that file. This applies even when behavior, installation
  steps or build instructions change.
- When requested, limit README edits to the requested scope. Preserve the
  fork's purpose, drawing examples, artwork, original Milton credits and
  the maintainer's own words in "Notes from DimFann" unless asked to change them.
- Keep the README focused on the overview, getting started and essential
  user-facing instructions.
- Put necessary technical detail in the most relevant existing documentation
  instead. Do not create documentation files merely to record completed work.
- You may always terminate the running milton.exe to build a new executable.
