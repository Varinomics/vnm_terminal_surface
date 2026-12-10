# Browser demo benchmarks

Use the native-process page, `browser_terminal.html`, to display locally
generated demo output through VNM in the browser. The path is:

**native producer → Linux PTY → loopback WebSocket → browser transport →
VNM parser/model → Qt scene graph → browser presentation.**

`browser_demo.html` runs a separate Wasmer Bash environment. It cannot launch
these native demo executables. The existing [development server](server.md)
owns the executable, arguments and working directory; the browser supplies
terminal input and dimensions. No benchmark-specific transport is needed.

## Workloads and supported producer routes

| Workload | Maintained source and variant | Route through this browser server |
| --- | --- | --- |
| Nelostie | CMDG scene `AssemblyWinter2025`, vendored in `vnm_terminal/THIRD_PARTY/CMDG` | The vendored producer calls Win32 console APIs during initialization. Its established benchmark route uses Windows. It cannot be launched as a Linux-native producer by this server. |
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
provide the missing Windows PTY bridge. A browser Nelostie result requires a
supported producer/backend pairing; record it as **blocked** until that pairing
is supplied. A native Nelostie result remains a separate measurement.

## Prepare prebuilt inputs

Preparation checks existing inputs. It does not install dependencies, configure
or build software, start a server, open a browser, or execute the demo.

Use these prerequisites:

- A completed Release [browser build](README.md#build), including
  `browser_terminal.html`, `browser_terminal.js`, `browser_terminal.wasm` and
  `qtloader.js`. The native-process page uses the uncompressed Qt assets.
- A verified Linux `ig2g2025-benchmark` executable from the standalone recipe,
  with its source revision and patch recorded. That producer requires its
  Qt Gui/OpenGL libraries and a working desktop OpenGL compatibility context.
  The maintained Linux recipe uses Xvfb/xcb/Mesa. Its producer GL renderer must
  be recorded separately from the browser GPU; changing it changes the workload
  generation cost.
- The [server's Linux/Python requirements](server.md), including `aiohttp` and
  retained process-group signal support. Use the same Python environment for
  preparation and the server.
- A fresh artifact directory for each workload, baseline/candidate and repeat.

From the surface repository root, prepare one run:

```sh
run_dir=/path/to/results/ig2g2025/baseline/repeat_1
mkdir -p "$run_dir"
python3 examples/browser_terminal/prepare_benchmark.py \
    --directory /path/to/browser-build \
    --producer /path/to/ig2g2025-build/ig2g2025-benchmark \
    --report "$run_dir/producer-report.json" \
    > "$run_dir/preparation.json"
```

The command checks the four browser entry assets, the producer's Linux ELF
header and execute permission, the report location, Python dependencies and
the server's own kernel capability probe. It does not verify binary provenance,
shared-library loading, the producer's OpenGL context, or browser capabilities.
`preparation: "checked"` means those limited prerequisite checks passed;
`benchmark_result` remains `"not_run"`. A blocked preparation exits nonzero and
records the concrete missing prerequisites. It never writes the producer's
report or replaces a preceding run.

The successful record contains a shell-quoted `server_command` and its
`server_argv`. The command delegates to `server.py` with the producer's directory
as its working directory and the existing arguments:

```text
ig2g2025-benchmark --benchmark-sixel --wait-start --report /absolute/path/to/producer-report.json
```

The preparation record is usable for planning a run; it is not rendering or
performance evidence. Keep it alongside the completed producer report and
browser evidence when the run is later performed.

## Execute a prepared run

1. Run the recorded `server_command` in the prepared Linux environment. Open
   its printed `http://127.0.0.1:8765/browser_terminal.html#...` URL. The
   fragment is the capability for that server session; exclude it from shared
   result records. Use the selected port if `--port` changed it.
2. The producer starts after the browser connects, prints
   `IG2G BENCHMARK READY`, writes a ready report, and waits for Enter. Set the
   viewport and start the chosen browser capture before pressing Enter. Keep
   the page visible and the geometry unchanged during the sample. Reloading
   or opening another tab creates another producer with the same report path
   and can replace the preceding producer report. Stop the server and prepare
   a fresh report path before another run.
3. Capture the prelude-to-Sixel transition, coarse cube, refinement and refined
   cube. The source-built workload leaves the final image visible. Inspect that
   final output after the producer completes and the browser has finished
   displaying it. Preserve backend errors and rendering failures as failures.
4. Save the producer report, browser trace and final-screen evidence in that
   run's directory. Closing the page closes the connection and tears down its
   PTY process groups; stop the server with Ctrl+C. Prepare a fresh report path
   for the next run.

A Windows browser can use the Linux/WSL backend when its loopback forwarding
reaches the exact printed origin and the kernel probe succeeds. This remains a
Linux producer with a Windows browser; record both environments. A Windows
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
the browser example's defaults automatically.

| Boundary | Useful evidence | What it establishes |
| --- | --- | --- |
| Producer | Complete producer report, GL identity, generated/written counts, media phases, output-write intervals and errors | Workload generation and successful output drain. Write intervals include blocking and are not CPU time. |
| PTY and WebSocket | Transport trace or separately instrumented byte counts and timings, errors and disconnects | Output delivery and backpressure. Byte-credit ACKs do not count painted frames. |
| Browser rendering | Browser presentation trace, visible phase/final-image inspection, and explicitly identified renderer counters when available | Work actually rendered or presented at the boundary the capture observes. Browser animation callbacks alone are not painted-frame counts. |
| Interaction and resources | A consistent interaction sample under load, browser/backend CPU and memory observations | Responsiveness and resource cost under the recorded conditions. |

The browser example does not export the native application's metrics JSON.
For renderer instrumentation, use the existing
[public diagnostics APIs](../../docs/diagnostics_api_usage.md), including the
paint/atlas frame counters and atlas/backend-drain serializers, and label their
measurement boundaries. A Qt paint or frame-swapped counter is not physical
display scanout evidence. Missing browser render or drain evidence remains
unverified; do not infer it from a successful producer report, ACK, or process
exit. Media-driven producer frame counts also must not be relabelled as browser
FPS or used to assume identical generated frames across runs.

Use this compact record beside each set of artifacts:

| Field | Record |
| --- | --- |
| Sources/builds | Surface, browser build and owned dependency revisions; Release configuration; Qt/Emscripten versions; producer source/patch and executable identity |
| Environments | Backend OS/kernel/Python, producer GL vendor/renderer, browser/version/OS, browser GPU/driver, hardware and relevant contention |
| Workload/transport | Exact variant and command, working directory, output report, loopback or named remote topology |
| Geometry/rendering | Canvas pixels, zoom, DPR, grid, font, GLYPH/LCD settings, clipping and page visibility |
| Experiment | Baseline/candidate, repeat number and order, capture/instrumentation, selected measurement interval and interaction sample |
| Observations | Producer completeness, transport errors, visible phase/final output, browser frame/latency evidence, CPU/memory, paths to raw artifacts |
| Disposition | `not_run`, `blocked`, `failed`, `inconclusive`, or `passed` for the named evidence boundary; explain missing evidence or a repeatable regression |

## Before a browser release

Record both workload dispositions for the browser candidate before publishing
a browser release. Nelostie stays blocked while its producer/backend pairing
is unavailable; a successful ig2g2025 run does not cover that workload. A
preparation record or a native-only result cannot make the browser gate pass.
Unrun, blocked, failed or inconclusive evidence must be resolved, or the owner
must explicitly change the scope of that browser release before publication.

Use a successful visible run to establish correctness, then comparable repeated
measurements to assess performance. Investigate repeatable regressions at their
measured boundary. Set numerical acceptance limits only from an accepted
baseline and its variation; this preparation defines no speculative FPS or
latency threshold. This browser gate does not replace the coordinated native
release checks or make browser evidence a prerequisite for an unrelated native
release.
