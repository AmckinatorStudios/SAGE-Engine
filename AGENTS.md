# Repository Guidelines

## Build Status Policy

These rules apply throughout the repository. The active development channel is **Development Build**: builds used for implementation, debugging, experiments, and regression testing. Treat the current 0.5 work as Development Build until release validation is complete.

**Stable** means a validated, working release ready for its documented supported workflows. A successful compilation or a few passing tests does not establish Stable status. Promotion requires a clean build, the applicable unit/render/smoke checks, editor project and Play/Stop lifecycle checks, and recorded limitations on supported platforms and backends. Do not label a build Stable without an explicit release decision.

Development Build and Stable are product maturity channels, independent of CMake `Debug`, `Release`, or `RelWithDebInfo`. An optimized `Release` configuration can still be a Development Build. Keep the numeric version in `VERSION`; do not infer stability from `0.5.0` alone.

## Project Structure

`engine/src/sage/` contains engine modules; `engine/src/rhi/` contains graphics backends. `editor/` builds SageEditor, `runtime/` builds SagePlayer, and `tools/` contains build utilities. Tests live in `tests/`; architectural checks live in `scripts/`. Consult `docs/architecture.md` and `docs/architecture-readiness.md` before changing subsystem contracts.

## Build and Validation

Do not compile or rebuild SageEditor after each change. Run an editor build only when the user explicitly requests it; otherwise use focused checks that do not build the editor and report any validation that was not run.

When an editor build is requested, configure with `cmake -S . -B build/development -DSAGE_BUILD_EDITOR=ON -DCMAKE_BUILD_TYPE=Release`, then run `cmake --build build/development --target SageEditor -j 4`. Reuse an appropriate existing build directory and its dependency settings when available.

Run `ctest --test-dir <build-directory> --output-on-failure` for registered tests. Run `python scripts/check_layers.py`, `python scripts/check_rhi_boundary.py`, and `python scripts/check_components.py` after boundary changes. Tests use the repository's `TEST(...)` framework and CTest; add regression cases for changed failure/lifetime contracts. Report exactly which checks ran.

## Code and Contributions

Use C++17, four-space indentation, and the surrounding naming/style conventions. Keep graphics API calls within their backends. Preserve owner-thread, teardown, scheduler mutation, and bounded streaming contracts. Avoid new dependency cycles and unbounded work queues.

Git history uses descriptive Russian commit subjects, including module-specific changes. Keep changes focused; PR descriptions should explain behavior, validation, and remaining limitations. Include screenshots for visible editor changes. Preserve unrelated working-tree edits; do not commit generated builds or silently promote development artifacts to Stable.

## Supported Graphics Scope

Version 0.5 targets OpenGL. Other graphics backends are development work planned for 1.0; do not treat their missing features as 0.5 release blockers or imply they are Stable.
