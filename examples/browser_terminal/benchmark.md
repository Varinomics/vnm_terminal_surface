# Browser demo benchmarks

Use the native-process page, `browser_terminal.html`, to display locally
generated demo output through VNM in the browser. The path is:

**native producer → owned Windows ConPTY or Linux PTY backend → loopback
WebSocket → browser transport → VNM parser/model → Qt scene graph → browser
presentation.**

The native helper route and opt-in browser measurements are implemented. Their
Windows/browser integration and the workload benchmarks remain **unverified**
until the documented runs are performed; this guide contains no run results.

`browser_demo.html` runs a separate Wasmer Bash environment. It cannot launch
these native demo executables. The existing [development server](server.md)
owns the executable, arguments and working directory and launches the prebuilt
`browser_terminal_backend` helper. That helper reuses the surface's native
backend implementation; the browser supplies terminal input and dimensions.
The CMDG executable and media run on Windows unchanged.

## Workloads and supported producer routes

| Workload | Maintained source and variant | Route through this browser server |
| --- | --- | --- |
| Nelostie | CMDG scene `AssemblyWinter2025`, vendored in `vnm_terminal/THIRD_PARTY/CMDG` | Windows server and `browser_terminal_backend.exe`, using the owned ConPTY backend. The implementation is available; execution and benchmark evidence remain unverified. |
| Impulse GERP 2025 (`ig2g2025`) | The source-built shortened `ig2g2025-benchmark` in `logonomic/tests/workloads/ig2g2025` | Use its Linux executable with the preparation command below. Its own Qt/OpenGL runtime must also be available. |

The Sixel workload is the **Impulse GERP 2025 rotating cube**. The maintained
[standalone producer recipe](https://github.com/Varinomics/logonomic/blob/master/tests/workloads/ig2g2025/README.md)
builds the original text effect, cube shader and Sixel encoder, with a shortened
media interval. It uses an 800×600 framebuffer, starts at beat 120 and stops
before beat 196; audio is disabled. Generation follows the media clock and
backpressure can change which media times are generated. Preserve that exact
variant when comparing results. The original complete Windows demo and the
downloaded `ig2g2025-sixel-fixed.exe` have different provenance; the latter's
source relationship is not established by that recipe.

For Nelostie, preserve the existing
[native CMDG benchmark recipe](https://github.com/Varinomics/vnm_terminal/blob/master/benchmarks/cmdg_nelostie/README.md)
and its scene, frame-limit, audio, cursor and startup settings. The
[initialization path](https://github.com/Varinomics/vnm_terminal/blob/master/THIRD_PARTY/CMDG/CMDG/Util.cs)
calls `kernel32.dll` functions even when benchmark mode disables audio. Running
the same assembly with Linux `dotnet`, or placing its EXE in WSL, does not
provide the Windows console environment. Use the Windows pairing below. A
native-only Nelostie result remains a separate measurement from that producer
displayed through the browser.

## Prepare prebuilt inputs

Preparation checks existing inputs. It does not install dependencies, configure
or build software, start a server, open a browser, or execute the demo.

Use these prerequisites:

- A completed Release [browser build](README.md#build), including
  `browser_terminal.html`, `browser_terminal.js`, `browser_terminal.wasm` and
  `qtloader.js`. The native-process page uses the uncompressed Qt assets.
- A Release native `browser_terminal_backend` for the server's operating
  system. Enable `VNM_TERMINAL_BUILD_BROWSER_BACKEND=ON` in the surface's native
  configure and build the `browser_terminal_backend` target through the
  repository's applicable toolchain workflow. This is a separate native build
  from the WebAssembly application. Keep its deployed runtime files beside the
  executable, including the owned ConPTY runtime on Windows. See
  [server usage](server.md) for native helper setup.
- A verified Linux `ig2g2025-benchmark` executable from the standalone recipe,
  with its source revision and patch recorded. That producer requires its
  Qt Gui/OpenGL libraries and a working desktop OpenGL compatibility context.
  The maintained Linux recipe uses Xvfb/xcb/Mesa. Its producer GL renderer must
  be recorded separately from the browser GPU; changing it changes the workload
  generation cost.
- The [server's Python requirements](server.md): Python 3.11 or newer and
  `aiohttp`. Use the same Python environment for preparation and the server.
  Native process creation and cleanup use the owned backend, including its
  platform capability requirements.
- A fresh artifact directory for each workload, baseline/candidate and repeat.

From the surface repository root, prepare one Linux cube run:

```sh
run_dir=/path/to/results/ig2g2025/baseline/repeat_1
mkdir -p "$run_dir"
python3 examples/browser_terminal/prepare_benchmark.py \
    --directory /path/to/browser-build \
    --backend /path/to/native-build/browser_terminal_backend \
    --producer /path/to/ig2g2025-build/ig2g2025-benchmark \
    --report "$run_dir/producer-report.json" \
    > "$run_dir/preparation.json"
```

The command checks the four browser entry assets, prebuilt helper and producer
paths and executable headers, the report location and Python dependencies. On
Linux it checks ELF headers and execute permission; the corresponding Windows
preparation accepts native MZ executable headers. These checks do not verify
binary provenance, runtime DLL/shared-library loading, native backend operation,
the producer's OpenGL context, or browser capabilities.
`preparation: "checked"` means those limited prerequisite checks passed;
`benchmark_result` remains `"not_run"`. A blocked preparation exits nonzero and
records the concrete missing prerequisites. It never writes the producer's
report or replaces a preceding run.

The successful record contains a platform-quoted `server_command` and its
`server_argv`. The command delegates to `server.py` with the producer's directory
as its working directory and the existing arguments:

```text
ig2g2025-benchmark --benchmark-sixel --wait-start --report /absolute/path/to/producer-report.json
```

The preparation record is usable for planning a run; it is not rendering or
performance evidence. Keep it alongside the completed producer report and
browser evidence when the run is later performed.

## Windows Nelostie invocation

Use the prebuilt Windows CMDG executable and its copied media from the maintained
native recipe. Its default output directory is
`vnm_terminal/THIRD_PARTY/CMDG/CMDG/bin/Release/net8.0`. Preserve that directory as
the working directory; changing it can break scene asset loading.

The following command uses the environment contract from the maintained
[native runner](https://github.com/Varinomics/vnm_terminal/blob/master/benchmarks/cmdg_nelostie/run_cmdg_nelostie.cmake):
`AssemblyWinter2025`, 1,000 scene frames, 5,000 ms producer windows, audio and
startup adjustment/splash disabled, and the cursor hidden during the benchmark.
Match these values to the native baseline if it used different settings. The
browser collector does not reproduce the native runner's periodic timeline or
automatic acceptance checks.

From the surface repository root in PowerShell, use a child PowerShell process
to keep the `CMDG_*` values scoped to the server and its descendants. Replace
the paths with existing browser, native helper and CMDG builds. This command
starts the server; CMDG starts when the browser connects.

```powershell
powershell -NoProfile -Command {
    $cmdg_dir = 'C:\work\vnm_terminal\THIRD_PARTY\CMDG\CMDG\bin\Release\net8.0'
    $run_dir = 'C:\results\nelostie\baseline\repeat_1'
    if (Test-Path $run_dir) { throw 'Choose a fresh artifact directory for this run.' }
    New-Item -ItemType Directory -Path $run_dir | Out-Null

    $env:CMDG_BENCHMARK = '1'
    $env:CMDG_SCENE = 'AssemblyWinter2025'
    $env:CMDG_DISABLE_AUDIO = '1'
    $env:CMDG_ADJUST_SCREEN = '0'
    $env:CMDG_SPLASH_SCREEN = '0'
    $env:CMDG_BENCHMARK_FRAME_LIMIT = '1000'
    $env:CMDG_BENCHMARK_METRICS = Join-Path $run_dir 'producer-report.json'
    $env:CMDG_BENCHMARK_WINDOW_MS = '5000'
    $env:CMDG_BENCHMARK_HIDE_CURSOR = '1'

    python examples/browser_terminal/server.py `
        --directory 'C:\build\browser_terminal' `
        --backend 'C:\build\native\Release\browser_terminal_backend.exe' `
        --cwd $cmdg_dir `
        -- (Join-Path $cmdg_dir 'CMDG.exe')
}
```

These values configure the producer's environment. The server command chooses
the executable and environment. Native CMDG
benchmark mode starts the scene without an Enter-to-start hold when adjustment
and splash are disabled. Prepare any external trace before opening the browser
URL. Do not copy the cube's `--wait-start` option or its READY/Enter procedure to
Nelostie. Use the collection timing described below and preserve the producer's
complete report, including its exit reason and scene-frame count.

## Execute a prepared cube run

1. Run the recorded `server_command` in the prepared Linux environment. Open
   its printed `http://127.0.0.1:8765/browser_terminal.html#...` URL, adding
   `?benchmark=1` before the fragment when collecting the metrics below. The
   fragment is the capability for that server session; exclude it from shared
   result records. Use the selected port if `--port` changed it.
2. The producer starts after the browser connects, prints
   `IG2G BENCHMARK READY`, writes a ready report, and waits for Enter. Set the
   viewport and start the chosen browser capture before pressing Enter. Call
   `vnm_terminal_benchmark.begin()` at that ready boundary when using the
   collector. Keep the page visible and the geometry unchanged during the
   sample. Reloading
   or opening another tab creates another producer with the same report path
   and can replace the preceding producer report. Stop the server and prepare
   a fresh report path before another run.
3. Capture the prelude-to-Sixel transition, coarse cube, refinement and refined
   cube. The source-built workload leaves the final image visible. Inspect that
   final output after the producer completes and the browser has finished
   displaying it. Preserve backend errors and rendering failures as failures.
4. Save the producer report, downloaded browser metrics, browser trace and
   final-screen evidence in that run's directory. Closing the page closes the
   connection and requests cleanup through the owned native backend; stop the
   server with Ctrl+C. Prepare a fresh report path for the next run.

A Windows browser can use the Linux/WSL backend when its loopback forwarding
reaches the exact printed origin and the owned Linux backend's requirements
are met. This remains a Linux producer with a Windows browser; record both
environments. A Windows
producer needs a Windows backend. WSL does not remove that distinction.

### Remote hosts

Use loopback on the same machine as the reference measurement. Remote output
can use the server's existing tunnel route, preserving the port and exact
loopback origin. For example, with the server on `benchmark-host`:

```sh
ssh -N -L 8765:127.0.0.1:8765 user@benchmark-host
```

Open the printed URL through that local port. Record the tunnel, host and link
conditions as a separate topology. The bridge sends one output chunk of up to
16 KiB, then waits for byte-credit acknowledgement before sending another.
Remote latency therefore contributes to throughput and producer backpressure.
Do not mix remote and loopback samples in one regression comparison. Loopback
still includes PTY, WebSocket and scheduling costs; it removes the external
network from that path.

## Collect opt-in browser measurements

Use the complete printed page path and insert the query before the access-token
fragment:

```text
http://127.0.0.1:8765/browser_terminal.html?benchmark=1#TOKEN
```

Keep the selected port and token from that server run. The server's `/` redirect
does not preserve the query, so use `/browser_terminal.html` explicitly. The
collector never writes the page URL or access token to the report. With the
query absent, there is no collector or metrics console API.

The collector attaches before the backend starts. From that point, host counters
are cumulative. The browser console exposes these three operations:

```javascript
vnm_terminal_benchmark.begin()     // retain a baseline; do not reset counters
vnm_terminal_benchmark.snapshot()  // inspect the current sample
vnm_terminal_benchmark.download()  // save browser-metrics.json
```

The download contains `baseline` and `sample` snapshots. `begin()` replaces the
baseline only; it does not start, pause or restart a producer. Without `begin()`,
`baseline` is `null` and the sample retains measurements since collector
attachment. Save each download under the corresponding run directory.

For the cube, call `begin()` while `IG2G BENCHMARK READY` is visible, then press
Enter. Download after capturing the final visible image. The difference between
the two samples includes the manual Enter delay and any tail or inspection time
before download. Record those boundaries; it is not automatically the producer's
media interval.

For Nelostie, use the automatic attachment and download without `begin()` when
the intended evidence is the whole connection. The sample includes connection,
initialization and any time after the scene until download. Calling `begin()`
manually after connection measures only a later interval and can miss the start
or the entire short scene; label it as such. Pre-arm an external browser trace
when startup timing or aligned workload phases are required. Neither procedure
claims an automatically synchronized producer/render interval.

The report separates these measurements:

| Report section | Meaning |
| --- | --- |
| `backend.received_output` | Validated WebSocket binary bytes, packets and first/last receipt times, before terminal delivery. These are not processed bytes or rendered frames. |
| `backend` and `errors` | Authenticated backend metadata, process start/exit observations, readiness, geometry synchronization, and host/backend error events. Unknown exit data stays `null`. |
| `backend_drain` | Existing terminal callback drain, session processing and synchronization counters/timings. |
| `qsg_atlas`, `render_invalidation`, surface frame counters | Existing renderer diagnostics and frame evidence at their named boundaries. |
| `presentation` | `QQuickWindow::frameSwapped` count, explicitly a Qt presentation proxy. |
| `retained_history` | Existing live history-storage diagnostics. |
| `geometry`, `runtime`, `browser` | Grid, cell/surface/window geometry, font, Qt/browser DPR, Qt/Emscripten/build metadata, browser identity, isolation and page visibility history. |

Counter and nanosecond fields are decimal strings. Parse them as integers;
converting large counters to JavaScript `Number` can lose precision. Compare
cumulative counters using baseline/current deltas. The shared
[diagnostics API](../../docs/diagnostics_api_usage.md) defines which atlas fields
are cumulative and which nested blocks describe the latest report; do not
subtract every numeric field. Samples are not atomic across GUI and rendering
threads, and neither collection operation resets surface-owned counters.

`browser.wasm_heap_bytes` is Wasm heap capacity, not browser process resident
memory. Process CPU and memory are explicitly unavailable and require external
measurement. Browser-local Wasmer reports WebSocket receive counters unavailable.
Page visibility changes are recorded; keep the page visible and the geometry
unchanged for comparable observations. The export has no automatic FPS or pass
calculation. Final display drain, physical scanout and `benchmark_result` remain
explicitly unverified even after process exit. Preserve errors and investigate
them before assigning an external run disposition.

## Comparable settings and evidence

Compare a candidate browser build with a prior browser build on the same host,
browser, producer and workload variant. Choose a bounded repeat count before
starting; interleave baseline/candidate runs and report their variation. Keep
instrumentation and workload settings identical. Under contention, record the
load and use the repeated observations; an inconclusive signal is inconclusive.

The browser example selects GLYPH, embeds the VNM Ubuntu Sans Mono derivative,
uses a 15-pixel font, and excludes MSDF. Its WebGL/OpenGL ES path has no
dual-source LCD glyph blending. The native application defaults to AUTO, so a
comparison of those defaults also measures a renderer-policy difference. For
a controlled native comparison, select `--text-renderer glyph
--lcd-subpixel none` and match the font, actual grid and pixel geometry. Keep
native-default results separately when that product experience is the question.

Record the actual canvas size, browser zoom, device-pixel ratio, terminal rows
and columns, font and visible clipping. Matching outer window dimensions is
insufficient. Fit the full intended Sixel image and text into the observed
viewport. Nelostie's configured 310×75 scene cells also require deliberate
geometry; its native benchmark's 10-pixel font and 1920×1080 window do not match
the browser example's defaults automatically. Verify at least the intended
310×75 scene grid is visible for Nelostie and that the full 800×600 image fits
for the cube. Use the observed geometry in the exported sample and visible
evidence; the helper does not resize the browser to the producer's preferred
window size. A clipped or differently scaled scene is not a matched comparison.

| Boundary | Useful evidence | What it establishes |
| --- | --- | --- |
| Producer | Complete producer report, GL identity, generated/written counts, media phases, output-write intervals and errors | Workload generation and successful output drain. Write intervals include blocking and are not CPU time. |
| PTY and WebSocket | Exported receive counters/timings, backend metadata, errors and disconnects; a transport trace when needed | Delivery to the browser receiver and backpressure. Byte-credit ACKs do not count painted frames. |
| Browser rendering | Exported shared renderer counters and Qt presentation proxy, browser trace, visible phase/final-image inspection | Work observed at each named rendering/presentation boundary. Browser animation callbacks alone are not painted-frame counts. |
| Interaction and resources | A consistent interaction sample under load, browser/backend CPU and memory observations | Responsiveness and resource cost under the recorded conditions. |

The browser capture has its own schema and timing boundaries while reusing the
surface's diagnostic serializers. It is not the native application's complete
metrics/timeline export. A Qt paint or frame-swapped counter is not physical
display scanout evidence. Missing browser render or drain evidence remains
unverified; do not infer it from a successful producer report, ACK, or process
exit. Media-driven producer frame counts also must not be relabelled as browser
FPS or used to assume identical generated frames across runs.

Use this compact record beside each set of artifacts:

| Field | Record |
| --- | --- |
| Sources/builds | Surface, browser build, native helper and owned dependency revisions; Release configuration; Qt/Emscripten versions; producer source/patch and executable identity |
| Environments | Backend OS/kernel/Python, producer GL vendor/renderer, browser/version/OS, browser GPU/driver, hardware and relevant contention |
| Workload/transport | Exact variant and command, working directory, output report, loopback or named remote topology |
| Geometry/rendering | Canvas pixels, zoom, DPR, grid, font, GLYPH/LCD settings, clipping and page visibility |
| Experiment | Baseline/candidate, repeat number and order, capture/instrumentation, selected measurement interval and interaction sample |
| Observations | Producer completeness, transport errors, visible phase/final output, browser frame/latency evidence, CPU/memory, paths to raw artifacts |
| Disposition | `not_run`, `blocked`, `failed`, `inconclusive`, or `passed` for the named evidence boundary; explain missing evidence or a repeatable regression |

## Before a browser release

Record both workload dispositions for the browser candidate before publishing
a browser release. Nelostie's Windows producer/backend route is implemented,
but its browser benchmark remains `not_run` until executed and assessed. Missing
runtime prerequisites make that particular run `blocked`; a successful ig2g2025
run does not cover Nelostie. A preparation record, implemented bridge, or
native-only result cannot make the browser gate pass.
Unrun, blocked, failed or inconclusive evidence must be resolved, or the owner
must explicitly change the scope of that browser release before publication.

Use a successful visible run to establish correctness, then comparable repeated
measurements to assess performance. Investigate repeatable regressions at their
measured boundary. Set numerical acceptance limits only from an accepted
baseline and its variation; this preparation defines no speculative FPS or
latency threshold. This browser gate does not replace the coordinated native
release checks or make browser evidence a prerequisite for an unrelated native
release.
