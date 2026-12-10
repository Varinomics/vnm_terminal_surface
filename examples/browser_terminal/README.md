# Browser terminal example

This example runs `VNM_TerminalSurface` in a browser using Qt WebAssembly.
The terminal parser, screen model, input encoder, and glyph renderer run in the
browser. It has two entry pages: a browser-local Bash demo and a development
client for a separate native shell over WebSocket.

## Build

Use a Qt 6.12 or newer **WebAssembly multithread** kit, the corresponding desktop
Qt host tools, and the Emscripten SDK supported by that Qt kit. The host tools
need Qt Base and Qt Declarative. CMake 3.25 or newer and Ninja are required for
the following commands.

From the repository root, activate Emscripten and configure the example:

```sh
source /path/to/emsdk/emsdk_env.sh
/path/to/Qt/wasm_multithread/bin/qt-cmake \
    -S examples/browser_terminal -B build/browser_terminal -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DQT_HOST_PATH=/path/to/Qt/desktop
cmake --build build/browser_terminal --target browser_terminal
```

Owned source dependencies follow their `master` branches. Sibling source
checkouts can be supplied through the library's existing CMake dependency
options. This opt-in browser example is a GPLv3 demonstration, including Qt's
WebAssembly platform plugin. Its distribution and corresponding-source contract
is in [browser demo distribution](demo_notices.md). The `lgpl_static` CMake value
checks static linkage; it is not the license designation of this browser
distribution. Normal native builds retain their
[Qt linkage contract](../../docs/qt_rendering_policy.md).

## Browser-local demo

After building, prepare the pinned browser runtime assets:

```sh
python3 examples/browser_terminal/prepare_demo.py build/browser_terminal
```

Serve that directory from an ordinary HTTPS static host, or from localhost
while developing, then open `browser_demo.html`. The bundled service worker
enables browser isolation and automatically reloads the first visit once. Qt
and the shell start after isolation is established; no shell backend or visitor
configuration is required.

Hosts that already provide these response headers start directly and bypass
the service worker helper:

```text
Cross-Origin-Opener-Policy: same-origin
Cross-Origin-Embedder-Policy: require-corp
```

The page starts an existing Bash port through the Wasmer browser runtime. It
needs no shell server, shell access token, Wasmer account, or runtime
configuration from the person opening it. Assets come from the same host as the
page. Keyboard focus activates on startup and returns when the terminal is
clicked.

The shell has an in-memory filesystem and a limited port of coreutils; files
reset when the page reloads. It cannot run arbitrary native Linux executables.
Use explicit paths under `/workspace` for file examples: some utilities in this
port do not inherit Bash's working directory consistently.

For example:

```sh
printf 'hello from Bash\n' > /workspace/demo.txt
cat /workspace/demo.txt
printf 'alpha\nbeta\n' | wc -l
printf '\033[32mgreen terminal text\033[0m\n'
```

`prepare_demo.py` verifies pinned upstream artifacts, installs their executable
assets and notices, and compresses the Qt, Wasmer, Bash, and coreutils binaries.
The demo decompresses those assets in the browser so static hosts transfer fewer
bytes without requiring response-header configuration. The preparation command
replaces its generated `runtime/` directory.
See [runtime notices](runtime_notices.txt) for versions and source references.

## Native shell

Build the desktop `browser_terminal_backend` companion as described in
[server usage and protocol](server.md). It uses the library's existing Windows
ConPTY or POSIX PTY backend. With Python 3.11 or newer and `aiohttp`, serve the
generated browser files and select the native command. For example, on Linux:

```sh
python3 -m pip install aiohttp
python3 examples/browser_terminal/server.py \
    --directory build/browser_terminal \
    --backend build/browser_backend/browser_terminal_backend -- /bin/sh -i
```

Open the URL printed by the server in a browser with WebGL 2 and WebAssembly
threads. The page contains the terminal surface. Type commands normally;
resizing the page resizes the native PTY. Exiting the shell leaves its last
screen visible. Reloading starts a new shell.

On Windows, use the deployed `browser_terminal_backend.exe` and a Windows shell
or workload. The server guide includes the native build and PowerShell commands.
`--backend` is a required prebuilt helper; no local toolchain is started by the
server. The browser-local Wasmer demo keeps its independent startup path.

The server binds to loopback and supplies the isolation headers required by
WebAssembly threads. Each printed URL includes the development access token in
its fragment. For access to a server on another machine, use a tunnel that
preserves the loopback host and port. See [server usage and protocol](server.md)
for the command, lifecycle, and transport contract.

For native Nelostie and Impulse GERP 2025 workloads, see
[browser benchmark preparation](benchmark.md) for the supported producer routes,
prebuilt-input checks, and measurement procedure.

## Prototype boundary

Both modes use the real surface's transport attachment, glyph renderer, and
bundled font; MSDF is disabled. The native server is a development companion,
with connection-scoped shells and no session reattachment. Browser keyboard
reservations, clipboard permissions, and text composition remain subject to
the browser and Qt's WebAssembly platform integration.
