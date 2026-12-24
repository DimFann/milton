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

- Keep the main `README.md` concise and focused on an overview, getting started,
  and essential user-facing instructions.
- Do not append routine implementation details, debugging history, benchmark
  results, test inventories, or per-task change summaries to the README.
- Update existing README text when behavior changes; do not keep expanding it
  with a new section or bullet for every change.
- Put necessary technical detail in the most relevant existing documentation
  instead. Do not create documentation files merely to record completed work.
- Add substantial README content only when explicitly requested or essential
  for users to install, run, or use the application.
- You may always terminate the running milton.exe to build a new executable.
