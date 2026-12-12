# Repository Guide

This guide maps the repository for build, test, provenance, and maintenance tasks.
It is the quick operational reference after `docs/developer_orientation.md`,
`docs/architecture.md`, and `docs/public_surface.md`.

## Top-Level Layout

- `include/vnm_terminal/vnm_terminal_surface.h` is the public Qt Quick item.
- `include/vnm_terminal/terminal_process_owner.h` is the optional, Qt-free
  POSIX process lifecycle extension. Native terminal launch works without it.
- `include/vnm_terminal/internal` contains source-tree internal contracts shared
  by the session, backend, model, input, renderer, fixture, and generated table
  code. It is not installed API.
- `src` contains the implementation for the surface, ordered terminal session,
  screen model, input encoder, renderer, Unicode width tables, and platform
  backends.
- `resources` contains assets compiled into the library, including the bundled
  monospace font.
- `cmake` contains project CMake helpers. The Qt posture helper validates the
  accepted Qt route and allowed Qt module targets.
- `tools/terminal_canvas_fixture` contains the scripted terminal-canvas fixture
  used by automated tests.
- `tools/unicode_width` contains the Unicode width table generator.
- `tools/conformance` contains local setup helpers for external conformance
  tools and Unicode data.
- `tests` contains contract, model, backend, renderer, surface,
  conformance, randomized, and lifecycle tests.
- `benchmarks` contains embedded-terminal, input-echo, public-scroll,
  surface-stress, and evidence-runner benchmark lanes.
- `docs` contains first-read orientation and stable reference material.
- `THIRD_PARTY` and `THIRD_PARTY_NOTICES.md` record dependency and provenance
  information.

The root `CMakeLists.txt` is the best single-file build map. It declares the
library source list, resources, platform backend additions, tests, and
benchmarks.

## Build Options

Source consumers that need only native PTY/ConPTY process hosting can add the
`backend` subdirectory and link `vnm_terminal_surface::native_backend`. This
entry point requires Qt Core and native platform/threading support; it does not
configure the renderer, Qt Quick, fonts or MSDF. The full surface consumes the
same backend target. Windows consumers retain `vnm_terminal_deploy_conpty()`
for the executable's runtime payload.

The project requires CMake 3.25 or newer, C++20, and Qt 6.12 Core, Gui, and
Quick.

The atlas renderer uses Qt private modules for QRhi integration
(`Qt6::GuiPrivate` and `Qt6::QuickPrivate`) under the project Qt posture checks.
Installed binary packages are tied to the Qt major/minor used to build the
surface; source-tree consumers rebuild the surface against their own Qt.

- `BUILD_TESTING` is the standard CTest switch. It controls whether CTest tests
  are enabled at all.
- `VNM_TERMINAL_SURFACE_BUILD_TESTING` is the project-specific test gate. It is
  `ON` when the surface is the top-level project and `OFF` when it is included
  as a subproject. Test executables are configured only when both this option
  and `BUILD_TESTING` are `ON`.
- `VNM_TERMINAL_SURFACE_BUILD_FULL` is `ON` by default. Turning it off omits
  the full surface library and packages only the backend-free terminal canvas
  renderer, without the terminal session, parser, native PTY/ConPTY backend,
  input, or dispatch dependency.
- `VNM_TERMINAL_BUILD_BENCHMARKS` is `OFF` by default. It adds benchmark
  targets and benchmark CTest validation tests when both test gates are
  enabled.
- `VNM_TERMINAL_BUILD_REQUIRED_READINESS` is `OFF` by default. It requires both
  test gates to be `ON` and also enables benchmarks and profiling validation.
- `VNM_TERMINAL_ENABLE_PROFILING` is `OFF` by default. Turning it on compiles
  profile-scope instrumentation into the library and enables profile-output
  validation paths.
- `VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY` is `OFF` by default. Turning
  it on compiles the sensitive diagnostic transcript recorder, the
  `vnm_terminal_transcript_replay` tool, and the transcript-specific tests.
- `VNM_TERMINAL_DISTRIBUTION_BUILD` is `OFF` by default. Distribution
  packaging sets it to `ON`; configure fails if transcript capture/replay is
  also enabled.
- `VNM_TERMINAL_QT_LICENSE_ROUTE` is `lgpl_dynamic` by default and also accepts
  `lgpl_static` and `commercial`. The LGPL routes require shared and static Qt
  libraries respectively. Static consumers own the relinking package and
  distribution obligations in `docs/qt_rendering_policy.md`.

Useful configure shapes:

```powershell
cmake -S . -B build -DBUILD_TESTING=ON
cmake -S . -B build -DVNM_TERMINAL_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON
cmake -S . -B build -DVNM_TERMINAL_BUILD_REQUIRED_READINESS=ON -DBUILD_TESTING=ON
cmake -S . -B build-profile -DVNM_TERMINAL_BUILD_BENCHMARKS=ON -DVNM_TERMINAL_ENABLE_PROFILING=ON -DBUILD_TESTING=ON
cmake -S . -B build-transcript -DVNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY=ON -DBUILD_TESTING=ON
```

## Supported Platforms

The native product targets are:

| Platform | Native backend scope | Backend |
| --- | --- | --- |
| Windows | x64 | ConPTY |
| Linux | x86_64 | POSIX PTY |
| macOS | Darwin builds | POSIX PTY |

Other platforms have no native backend support claim. A platform without a
native backend reports an unavailable-backend error for process launch.

## Important Targets

The root CMake project builds:

- `vnm_terminal_native_backend`, with alias `vnm_terminal_surface::native_backend`,
  when the full surface is enabled; source consumers may also add `backend/` directly;
- `vnm_terminal_surface_renderer`, the backend-free Qt Quick canvas renderer,
  with alias `vnm_terminal_surface::vnm_terminal_surface_renderer`;
- `vnm_terminal_surface`, the static library, with alias
  `vnm_terminal_surface::vnm_terminal_surface`, when
  `VNM_TERMINAL_SURFACE_BUILD_FULL=ON`;
- `vnm_terminal_canvas_fixture`, the scripted child process used by backend,
  surface, and conformance tests;
- `vnm_terminal_transcript_replay`, only when
  `VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY=ON`;
- benchmark executables such as `vnm_terminal_embedded_benchmark`,
  `vnm_terminal_input_echo_catchup_benchmark`,
  `vnm_terminal_input_echo_ordering_benchmark`,
  `vnm_terminal_public_scroll_benchmark`, and
  `vnm_terminal_surface_stress_benchmark`, when benchmarks are enabled;
- test executables named after their CTest entries when both test gates are on;
- optional conformance targets created by CMake cache variables under
  `tests/CMakeLists.txt`;
- optional `vnm_terminal_parser_libfuzzer`, when
  `VNM_TERMINAL_BUILD_LIBFUZZER=ON` is configured with Clang.

## Local Windows Build

Windows process hosting uses the Microsoft ConPTY NuGet runtime, downloaded
and hash-verified during configuration. To supply an extracted package offline,
set `VNM_TERMINAL_CONPTY_PACKAGE_DIR`. To select a newer compatible release,
set `VNM_TERMINAL_CONPTY_VERSION` and its `VNM_TERMINAL_CONPTY_SHA256` together.
The backend requires the `ConptyCreatePseudoConsole`, `ConptyResizePseudoConsole`,
`ConptyClosePseudoConsole`, and `ConptyReparentPseudoConsole` exports.

For distribution without embedded debugging metadata, prepare the adopted
ConPTY source revision `5a830b2bf7c053d5c7ac22208fe5a346cb5dd3dc` in a clean
isolated checkout of `microsoft/terminal`, then run:

```powershell
./tools/prepare_windows_conpty.ps1 -SourceDirectory C:/b/conpty-source `
    -OutputDirectory C:/b/conpty-package `
    -VisualStudioDirectory 'C:/Program Files/Microsoft Visual Studio/18/Community' `
    -VCToolsVersion 14.51.36231 -WindowsSdkVersion 10.0.26100.0 -Slots 2
```

The helper requires the VS2026 v145 x64 and ARM64 tools. It builds Release with
the upstream Hybrid CRT, disables debug generation, and preserves the x64 DLL
plus both native host architectures.
Set `VNM_TERMINAL_CONPTY_PACKAGE_DIR` to the resulting directory. Its exact-byte
`conpty-source-build.json` receipt and combined dependency notices accompany the
SDK package; runtime deployment includes the notices once and leaves the receipt
for release provenance. These binaries are source-built third-party software,
not the Microsoft-signed NuGet binaries. Publisher signing requires independent
receipt admission by the consuming product's signing policy.

Both native hosts require one common set of four compiled shaders in
`conpty-shaders/` beside their architecture directories. Package intake and
runtime loading reject missing or changed shader files; deployment must include
all four. Older vendor packages keep their embedded shader layout.

Configure with the [build options](#build-options), then build the surface.
Use an x64 MSVC Developer Command Prompt or another shell where the Visual
Studio C++ environment has already been initialized:

```bat
cmake --build build --config Release
```

Build only the surface library:

```bat
cmake --build build --target vnm_terminal_surface --config Release
```

Verify a source-built ConPTY package with its shader loader check:

```powershell
./tests/conpty_package/verify_shader_loader.ps1 -ConptySourceDirectory C:/b/conpty-source `
    -PackageDirectory C:/b/conpty-package -OutputDirectory C:/b/conpty-loader-probe `
    -VisualStudioDirectory 'C:/Program Files/Microsoft Visual Studio/18/Community'
```

## Test Families

CTest names are the stable way to find a test. The main families are:

- `vnm_terminal_parser_*`, `vnm_terminal_sequence_matrix`, and
  `vnm_terminal_unicode_*`: parser IR, authored parser seeds, sequence
  coverage, and Unicode width behavior.
- `vnm_terminal_screen_*`, `vnm_terminal_terminal_modes`, and
  `vnm_terminal_viewport`: screen model behavior, SGR, model operations,
  alternate screen, private modes, and viewport control.
- `vnm_terminal_backend_session` and its `_resize_frontier` entry,
  `vnm_terminal_windows_conpty_backend`, and
  `vnm_terminal_posix_pty_backend`: session and platform backend behavior.
- `vnm_terminal_sixel_decoder`, `vnm_terminal_sixel_placement`, and the
  Windows-only `vnm_terminal_windows_conpty_sixel_cursor_sync`: sixel
  decoding and its decoded-size cap, image placement and image rows in
  history, and the model's cursor after an image checked against
  OpenConsole's through the packaged ConPTY.
- `vnm_terminal_qt_*`, `vnm_terminal_render_*`,
  `vnm_terminal_qsg_*`, and `vnm_terminal_shaping_contract`: metrics, render
  snapshots, render frames, atlas QSG rendering, and shaping checks.
- `vnm_terminal_surface_host` and its `_resize_frontier`,
  `_async_resize_metadata`, and optional `_pending_mouse_wheel_trace` entries,
  `vnm_terminal_input_encoder`, and
  `vnm_terminal_behavior_smoke`: public surface host behavior, input encoding,
  and behavior-smoke launches through the canvas fixture.
- `vnm_terminal_compat_smoke`: compatibility smoke behavior when the target
  exists.
- `vnm_terminal_resource_lifecycle`, `vnm_terminal_profiler`,
  `vnm_terminal_qt_posture`, and `vnm_terminal_canvas_fixture_contract`:
  lifecycle, profiling, Qt posture, and fixture protocol tests.
- `vnm_terminal_transcript`: sensitive diagnostic transcript capture/replay
  coverage, only when `VNM_TERMINAL_ENABLE_TRANSCRIPT_CAPTURE_REPLAY=ON`.
- `vnm_terminal_*_conformance`, `vnm_terminal_parser_fuzz_smoke`, and
  `vnm_terminal_libvterm_differential`: optional conformance and differential
  tests controlled by CMake cache variables.
- benchmark CTest lanes such as `vnm_terminal_*_benchmark_validate`,
  `vnm_terminal_embedded_benchmark_*` readiness gates,
  `vnm_terminal_surface_stress_descriptor_contract`, and Windows-only
  `vnm_terminal_benchmark_evidence_smoke`: structural benchmark validation
  tests when benchmarks are enabled.

Run the configured suite:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

Focused examples:

```powershell
ctest --test-dir build -C Release -R "^vnm_terminal_(parser|sequence_matrix|unicode)" --output-on-failure
ctest --test-dir build -C Release -R "^vnm_terminal_(screen|terminal_modes|viewport)" --output-on-failure
ctest --test-dir build -C Release -R "^vnm_terminal_(backend_session($|_)|windows_conpty_backend$|posix_pty_backend$)" --output-on-failure
ctest --test-dir build -C Release -R "^vnm_terminal_(qt|render|qsg|shaping)" --output-on-failure
ctest --test-dir build -C Release -R "^vnm_terminal_(surface_host($|_)|input_encoder$|behavior_smoke$)" --output-on-failure
```

For AddressSanitizer checks on Windows, use a separate build directory and an
x64 MSVC Developer Command Prompt so the sanitizer runtime is resolvable on
`PATH`. `VNM_TERMINAL_SANITIZE_ADDRESS=ON` instruments the surface and its tests;
Qt and the FetchContent dependencies remain uninstrumented:

```powershell
cmake -S . -B build-asan -DBUILD_TESTING=ON -DVNM_TERMINAL_SANITIZE_ADDRESS=ON
cmake --build build-asan --target vnm_terminal_windows_conpty_backend --config Release
ctest --test-dir build-asan -C Release -R vnm_terminal_windows_conpty_backend --output-on-failure
```

Default capture replay and parser fuzz smoke are added when
`tests/conformance/captures` exists:

```powershell
ctest --test-dir build -C Release -R "^(vnm_terminal_capture_replay_conformance|vnm_terminal_parser_fuzz_smoke)$" --output-on-failure
```

Single-config generators do not use `-C Release`.

## Conformance Controls

The conformance controls live in `tests/CMakeLists.txt` and are documented in
`tests/conformance/README.md`.

- `VNM_TERMINAL_CAPTURE_REPLAY_DIR` adds
  `vnm_terminal_capture_replay_conformance`.
- `VNM_TERMINAL_FUZZ_SMOKE_CORPUS_DIR` adds
  `vnm_terminal_parser_fuzz_smoke`.
- `VNM_TERMINAL_GRAPHICS_CAPTURE_REPLAY_DIR` adds
  `vnm_terminal_graphics_capture_replay_conformance`.
- `VNM_TERMINAL_UNICODE_CONFORMANCE_DATA_DIR` adds
  `vnm_terminal_unicode_data_conformance`.
- `VNM_TERMINAL_UNICODE_ASPIRATIONAL_CONFORMANCE=ON` adds the aspirational
  Unicode conformance CTest entry.
- `VNM_TERMINAL_LIBVTERM_INCLUDE_DIR`,
  `VNM_TERMINAL_LIBVTERM_LIBRARY`, and
  `VNM_TERMINAL_LIBVTERM_CORPUS_DIR` add the linked libvterm differential
  target.
- `VNM_TERMINAL_LIBVTERM_DIFF_COMMAND` and
  `VNM_TERMINAL_GRAPHICS_CONFORMANCE_COMMAND` add external CTest runners.

Optional strong-copyleft runners are not part of the checked-in test tree. If a
local ignored `more_tests/CMakeLists.txt` exists, the top-level build includes
it after `tests/` so normal and local-only tests can run from one CTest tree.

Semicolon-separated command variables are CMake lists. Put the executable first
and each argument in its own element.

## Benchmarks

Configure without profiling for structural benchmark validation. Multi-config
generators select `Release` at build and CTest time:

```powershell
cmake -S . -B build -DVNM_TERMINAL_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON
cmake --build build --target vnm_terminal_embedded_benchmark --config Release
ctest --test-dir build -C Release -R "^vnm_terminal_embedded_benchmark_validate$" --output-on-failure
```

Single-config generators must set the build type at configure time:

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVNM_TERMINAL_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON
cmake --build build --target vnm_terminal_embedded_benchmark
ctest --test-dir build -R "^vnm_terminal_embedded_benchmark_validate$" --output-on-failure
```

Configure a separate profiling build only for attribution and scope timing:

```powershell
cmake -S . -B build-profile -DVNM_TERMINAL_BUILD_BENCHMARKS=ON -DVNM_TERMINAL_ENABLE_PROFILING=ON -DBUILD_TESTING=ON
cmake --build build-profile --target vnm_terminal_embedded_benchmark --config Release
ctest --test-dir build-profile -C Release -R "^vnm_terminal_embedded_benchmark_profile_validate$" --output-on-failure
```

The CTest lanes above are structural validation, not user-visible timing
evidence. For timing evidence, run the benchmark executable from a no-profile
Release build with an explicit scenario list, warmup, iteration count, grid,
window size, font setup, renderer mode, Qt/QPA/RHI environment, and output JSON
path. On Windows, use the same `cmake -E env ... cmd.exe /d /c call` wrapper
shape printed by `ctest --test-dir build -C Release -N -V` so Qt runtime,
scale-factor, render-loop, and RHI settings match the recorded recipe.

The Windows-only benchmark evidence runner lives at
`benchmarks/evidence/run_benchmark_evidence.ps1`. When benchmarks and tests are
enabled, CMake adds `vnm_terminal_benchmark_evidence_smoke` if the input-echo
and surface-stress benchmark executables and PowerShell are available. Run it
as structural smoke validation:

```powershell
cmake --build build --target vnm_terminal_benchmark_evidence_smoke --config Release
ctest --test-dir build -C Release -R "^vnm_terminal_benchmark_evidence_smoke$" --output-on-failure
```

The script can also be run directly with built
`vnm_terminal_input_echo_catchup_benchmark` and
`vnm_terminal_surface_stress_benchmark` executables. `-Mode smoke` is the
small local/CI structural lane; `-Mode evidence` runs the repeated matrix for a
decision artifact. Both modes emit `vnm_terminal_benchmark_evidence_run`
schema version 2. Each stage's version 2 summary keys `metric_summaries` by
`recipe_id`, then metric name. Percentiles summarize repeated trial metrics
for one recipe. For instance, the p95 of trial medians describes variation
across trials. Use the raw files for individual input timings. The runner
reports MAD outliers and retains every sample. Compare `case_records` across
matched runs by `recipe_id` and `repeat_index`. Pass/fail covers execution,
schema, queue-contract, dirty-row and matrix checks only.

Surface stress measures elapsed time through model ingest, snapshot and
CPU-side frame construction, including time spent descheduled. It excludes
scene graph rendering and presentation. Its default `atlas` mode retains the
renderer's five state-layer descriptors and skips row and content-layer
descriptors. Use `--build-descriptors` for the structural probe. Each mode has
a distinct recipe ID. The 873-column endpoint of the column sweep shares
the eight-dirty-row, stride-seven case in `dirty_row_scale`.

The benchmark supports `--list-scenarios`, repeated `--scenario <name>`,
`--iterations`, `--warmup`, `--grid`, `--window-size`, sparse
surface-session sweep controls `--dirty-rows` and `--dirty-row-stride`, JSON
output, hierarchical profile output, `--validate-json`,
and `--require-requested-grid`.
Profile flags such as `--profile`, `--profile-json`, and `--profile-text`
require a `VNM_TERMINAL_ENABLE_PROFILING=ON` build.

Benchmark JSON uses `schema_version` 29. Profile JSON uses
`profile_schema_version` 4, `time_unit` `ns`, and
`thread_semantics` `separate_thread_trees`, with separate GUI and render thread
trees. Schema 29 includes sparse dirty-row sweep metadata
`sparse_dirty_row_sweep_applicable`, `configured_sparse_dirty_rows`, and
`configured_sparse_dirty_row_stride`; per-scenario requested and actual grid
metadata through `requested_rows`, `requested_columns`, `rows`, `columns`,
`actual_grid_matches_request`, and `grid_semantics`; root
`requested_grid_required`; and the exact
atlas renderer evidence. It includes measured atlas elapsed evidence through
`atlas_prepare_elapsed_ns_delta` and
`atlas_render_elapsed_ns_delta`, computed between the post-warmup baseline and
the final measured report. Schema 29 also includes measured atlas sparse-row
evidence through `atlas_frame_dirty_rows_total` and
`atlas_frame_full_dirty_rows_total`. Sparse dirty-row validation requires
measured atlas dirty-row evidence to cover the requested dirty rows. Full
repaint is rejected, and at most one cursor carry-over row is allowed per
measured frame. Profiling builds also require the profile dirty-row counts to
satisfy the same bounds.

Schema 29 changes the mandatory `lifecycle_delta` object to retain only surface
lifecycle and root-node counts. It retires `render_text_resources_created_delta`,
`render_text_resources_destroyed_delta`, `render_rect_resources_created_delta`,
`render_rect_resources_destroyed_delta`, `live_text_resources`, and
`live_rect_resources`, along with the `text_resource_lifecycle` and
`rect_resource_lifecycle` pressure classifications. The atlas renderer did not
produce these resource counters; their zeros do not establish an absence of
resource churn. Stored results keep their original schema version and values,
and must not be relabeled as schema 29. The validator accepts the schema emitted
by this executable; readers of historical results must use the recorded schema
and producer revision. Atlas renderer evidence remains separate from these
surface lifecycle counts.

The schema 29 `session_profile_stats.consumer_materialization_counters` object
has exactly `available=true`,
`schema_semantics="geometry_derived_snapshot_materialization_counters"`,
`owner_semantics="terminal_session_profile_stats"`, and numeric counters
`geometry_derived_snapshot_calls`, `geometry_derived_snapshot_rows`, and
`geometry_derived_snapshot_cells`. Geometry-derived
counters are produced by geometry-derived snapshot direct-output boundaries.
Stale top-level materialization numeric
counters are rejected by exact key validation.

The `surface_session_selection_snapshot` scenario is a session snapshot contract
and validates `selection_snapshot_spans_observed`, not renderer overlay
counters. The `surface_session_resize_smoke_boundary`,
`surface_session_viewport_change_smoke_boundary`,
`surface_session_alternate_buffer_smoke_boundary`,
`surface_session_style_color_mode_smoke_boundary`, and
`surface_session_hyperlink_smoke_boundary` scenarios are decision-boundary
smoke scenarios. The public-projection boundary scenario is validated in profiling builds by
requiring nonzero `public_projection_scroll_requests` and
`public_projection_scroll_publications`. Geometry-derived direct-output
counting is validated separately by the
`surface_session_geometry_derived_boundary` scenario, which requires a
height-changing resize boundary, `geometry_derived_snapshot_calls` matching the
observed geometry boundary count, `geometry_derived_snapshot_rows` matching the
adapted output rows, and `geometry_derived_snapshot_cells` matching the adapted
output cells observed at the boundary.
On Windows, the supported readback benchmark invocation is the CTest wrapper or
an equivalent `cmake -E env ... cmd.exe /d /c call <benchmark>.exe` command
from the benchmark working directory that supplies the Qt runtime path, the
`windows` QPA platform, D3D11 RHI, and scale-factor environment. Launching the
benchmark executable directly from PowerShell without that wrapper/environment
is not a supported benchmark lane.
Readback readiness validation also requires visible pixels, atlas render
signals (`atlas_frame_observed`, `atlas_render_observed`,
`atlas_instances_observed`, `atlas_budget_valid`, and
`atlas_failures_zero`), and measured atlas elapsed evidence
(`atlas_elapsed_observed`, `atlas_prepare_elapsed_ns_delta`, and
`atlas_render_elapsed_ns_delta`). The elapsed deltas come from top-level
recorder-lifetime counters; nested atlas instance, budget, and failure signals
are latest report summaries. Profiling validation waits for the atlas
render-thread sequence and requires `Qsg_atlas_render_node::prepare`,
`Qsg_atlas_render_node::prepare_atlas_instances`, and
`Qsg_atlas_render_node::render` scopes before accepting a scenario profile.

`vnm_terminal_embedded_benchmark_validate` is structural validation under the
configured Qt runtime path, not a performance comparison.
`vnm_terminal_embedded_benchmark_require_requested_grid_rejects_mismatch`
expects a deliberate requested-grid mismatch to fail and validates the emitted
schema fields and diagnostic.
`vnm_terminal_embedded_benchmark_profile_validate` covers sparse text output,
selection, public projection, resize, viewport, alternate-buffer,
style/color/mode, and hyperlink scenarios for schema, profile, and scope-timing
validation. It is not an interleaved A/B performance decision run.
Use no-profile Release benchmark runs for user-visible timing. Use
profiling-enabled Release runs only for attribution and scope timing.

Benchmark comparisons should record the generator, build directory, build
type/configuration, relevant CMake cache flags, profiling state, Qt version,
Qt/QPA/RHI/render-loop/scale environment, text renderer mode and effective
glyph/MSDF path, resolved font family, font pixel size, device pixel ratio,
native backend identity, scenario list, grid, window size, warmup count,
iteration count, command line, output JSON, any profile artifacts, and machine
state notes such as power mode and competing process load.

Sparse surface-session settlement evidence must use the sparse surface-session
scenarios with `--require-requested-grid` so a window-manager clamp cannot
silently substitute another grid. The decision-grade full-size matrix is
`--grid 235x873 --window-size 6984x3760 --dirty-rows 8 --dirty-row-stride 7`
for both `surface_session_sparse_ascii_output` and
`surface_session_sparse_block_graphics_output`. If the machine cannot create
that requested grid, the run must fail validation and move to a reviewed
machine requirement or matrix amendment instead of being treated as substitute
evidence. The local `48x160` CTest lanes are structural validation, not
decision-grade performance evidence.

## CMake Consumers

Sibling source checkouts can include the surface directly:

```cmake
set(VNM_TERMINAL_SURFACE_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("../vnm_terminal_surface" "${CMAKE_BINARY_DIR}/_deps/vnm_terminal_surface")
target_link_libraries(my_terminal PRIVATE
    vnm_terminal_surface::vnm_terminal_surface)
```

For a backend-free canvas consumer, configure the dependency with
`VNM_TERMINAL_SURFACE_BUILD_FULL=OFF` and link only the renderer target:

```cmake
set(VNM_TERMINAL_SURFACE_BUILD_FULL OFF CACHE BOOL "" FORCE)
set(VNM_TERMINAL_SURFACE_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("../vnm_terminal_surface" "${CMAKE_BINARY_DIR}/_deps/vnm_terminal_surface")
target_link_libraries(my_canvas PRIVATE
    vnm_terminal_surface::vnm_terminal_surface_renderer)
```

Installed consumers can use the exported package:

Package producers require an installed `vnm_msdf_text` with `qt_lcd`, even
when MSDF atlas rendering is disabled. Configure the producer with
`VNM_TERMINAL_MSDF_TEXT_RENDERER_USE_SYSTEM_LIBS=ON` and provide that package
through `CMAKE_PREFIX_PATH` or `vnm_msdf_text_DIR`. An atlas-enabled producer
also requires the provider's `atlas` component. Missing requested components
are errors; package discovery never falls back to a second source provider.

Source development builds keep their source dependencies. Their registered
package tests stage a genuine LCD-only provider and a separate atlas-disabled
surface package producer, then check normal, renderer-only and Qt-minor-mismatch
consumers. Installed-atlas builds exercise those package tests against their
atlas-enabled producer.

The source-only test driver `cmake/prepare_source_package.cmake` is shared with
the maintained terminal application. It takes explicit `msdf_source_dir` and
`producer_source_dir` checkouts, `package_root`, `package_binary_dir`,
`package_context`, `install_config`, and the generated `VNM_TOOLCHAIN_CONTEXT`
and `VNM_PACKAGE_DEPENDENCY_CONTEXT` cache files. It builds the real top-level
LCD package and an atlas-disabled producer, then writes the installed-provider
cache context for that producer's public-consumer tests. It is not an installed
package API; source callers select the owning surface checkout explicitly.

```cmake
find_package(vnm_terminal_surface CONFIG REQUIRED)
target_link_libraries(my_terminal PRIVATE
    vnm_terminal_surface::vnm_terminal_surface)
```

Every installed package exports
`vnm_terminal_surface::vnm_terminal_surface_renderer` with
`vnm_terminal/terminal_canvas_frame.h` and
`vnm_terminal/vnm_terminal_canvas.h`. A full package also exports
`vnm_terminal_surface::vnm_terminal_surface` with
`vnm_terminal/backend_output_capture.h`, `vnm_terminal/font_metrics.h`,
`vnm_terminal/terminal_process_owner.h`, `vnm_terminal/process_cpu_time.h`,
`vnm_terminal/terminal_canvas_export.h`,
`vnm_terminal/terminal_message_submission.h`,
`vnm_terminal/vnm_terminal_surface.h`, and the public diagnostics headers.
Source-tree headers under
`include/vnm_terminal/internal` are implementation and test contracts, not
installed consumer API.

### Remote transport terminals

Remote transport attachment requires a source checkout of the full surface.
Use the `add_subdirectory` integration above and implement
`vnm_terminal::internal::Terminal_backend` from
`vnm_terminal/internal/backend_contract.h` in that checkout. This internal
contract includes `vnm_terminal/internal/metrics_contract.h`; neither header
is installed. The installed surface header declares
`start_transport_terminal()`, but the package alone does not provide the
contract needed to implement its backend. Source integrations must follow
changes to these internal types, which have no source- or binary-stability
guarantee.

A remote viewer using this source integration can attach its authorized terminal
transport with `VNM_TerminalSurface::start_transport_terminal()` and transfer
ownership on the surface's GUI thread. The surface supplies its grid and output
limits, parses remote bytes, encodes keyboard and pointer input, and keeps its
normal scrollback, selection, and rendering behavior.

Transport sessions encode keys as portable VT bytes on every viewer platform.
Windows viewers therefore send terminal text and escape sequences instead of
local ConPTY key records. Keyboard-layout text and negotiated terminal modes
still apply, including application cursor/keypad modes; alternate-screen wheel
keys use the same policy. Mouse, paste, focus, and image protocols retain their
normal negotiated encoding. Native sessions keep their platform key encoding.

This path never selects a native process backend or inherits the viewer's
process environment. The backend's startup argv is a transport marker, not a
shell command. Resolve and launch the selected shell on the remote host before
attaching the transport; the transport owns authorization, acknowledgements,
backpressure, and disconnect/close policy. A failed attachment has no native
fallback. Destroying the surface retires its backend using the same lifecycle
contract as other terminal sessions.

### Windows ConPTY Runtime

Windows hosts linking the full surface target must call
`vnm_terminal_deploy_conpty(their_executable)` after creating their executable.
An executable that runs from somewhere other than its build output directory,
or that was created in another directory, passes
`vnm_terminal_deploy_conpty(their_executable DESTINATION <directory>)` instead.
The global property `vnm_terminal_conpty_deploy_destination_supported` is `TRUE`
where that form is available, so a consumer that requires it can say so itself
rather than fail inside the helper.

For distribution, call
`vnm_terminal_install_conpty(DESTINATION bin COMPONENT runtime)` with the
executable's install directory and component. These helpers preserve the native
and emulated architecture host layout and the Microsoft MIT license; they are
available with both source and installed surface packages. Source-built
packages also deploy their shared shaders and combined dependency notices as
described under [Local Windows Build](#local-windows-build).

## Generated And Provenance Artifacts

- `tools/unicode_width/generate_unicode_width_tables.py` is network-free. With
  `--source-dir`, it consumes Unicode 16.0.0 files and emits deterministic
  generated artifacts. Without a source directory, it emits a representative
  authored table for self-tests and local smoke checks.
- The generated table artifacts are
  `include/vnm_terminal/internal/unicode_width_tables.h` and
  `src/unicode_width_tables.cpp`. The source exposes
  `unicode_width_tables_manifest_json()` with generator command, generator
  version, Unicode version, input URLs, and input hashes.
- `tools/conformance/fetch_unicode_data.ps1` and
  `tools/conformance/fetch_unicode_data.sh` create local Unicode conformance
  data directories with manifests. Unicode source data is not vendored.
- Authored terminal fixtures use provenance headers. The relevant checked-in
  file kinds are `*.vnm_fixture`, `*.vnm_capture`, and `*.vnm_seed`.
- The conformance fixture readers validate checked-in fixture provenance.
  `tests/conformance/captures` stores authored capture replay fixtures, and
  `tests/parser_randomized` stores authored parser seeds.
- `tests/conformance/README.md` defines the fixture, capture, and seed formats.
  Use it before adding or changing fixture data.

## Reference And Licensing Boundaries

The project is licensed under the GNU General Public License version 3 only.
Dependency and reference boundaries are part of the build contract:

- Qt Core, Gui, and Quick are allowed through the commercial or LGPL routes.
  The static LGPL route requires consumer-owned relinking artifacts; the dynamic
  route requires separately replaceable shared libraries. GPL-only Qt modules
  are not allowed in the product dependency graph.
- The renderer contract is the documented QSG atlas path, including its
  QRhi/private-Qt integration under the project Qt posture checks. Per-cell
  `QQuickItem` trees and production row/frame `QImage` text rendering remain
  outside that contract.
- `THIRD_PARTY/*.toml` records reviewed dependency metadata. Qt and Unicode data
  are not vendored dependency source trees.
- `THIRD_PARTY_NOTICES.md` records project notices for Qt and Unicode data.
- `docs/terminal_conformance_oracles.md` records which sources may establish
  terminal behavior.
- `docs/terminal_reference_inventory.md` records external terminal references,
  import decisions, and forbidden uses.
- The parser is owned in-tree. External terminal projects and parser suites may
  inform behavior questions only within the oracle and provenance rules.
- Unicode width behavior is defined by generated Unicode 16.0.0 tables and
  [Unicode width policy](unicode_width_policy.md), not by Qt shaping metrics or
  copied `wcwidth` tables.
- Strong-copyleft tools may be installed and run locally for behavior questions
  when the oracle policy allows it. Do not check in their source, test names,
  transcripts, captured output, byte streams, fixture bytes, or goldens.
- Checked-in fixtures must be independently authored or pass the documented
  provenance gate. Candidate reference projects do not authorize material import
  by themselves.

## Reading Pointers

- Build shape: `CMakeLists.txt`, `tests/CMakeLists.txt`,
  `benchmarks/CMakeLists.txt`.
- Runtime architecture: `docs/architecture.md`.
- Public component API: `docs/public_surface.md` and
  `include/vnm_terminal/vnm_terminal_surface.h`.
- Terminal behavior matrix: `docs/terminal_sequence_matrix.md`.
- Reference and licensing policy: `docs/terminal_conformance_oracles.md`,
  `docs/terminal_reference_inventory.md`, `THIRD_PARTY_NOTICES.md`, and
  `THIRD_PARTY/`.
- Fixture format: `tests/conformance/README.md`.
- Unicode width policy: `docs/unicode_width_policy.md` and
  `tools/unicode_width/generate_unicode_width_tables.py`.
- Qt rendering policy: `docs/qt_rendering_policy.md`.
