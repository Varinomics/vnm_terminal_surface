# Browser terminal example

This example runs `VNM_TerminalSurface` in a browser using Qt WebAssembly.
The terminal parser, screen model, input encoder, and glyph renderer run in the
browser. A development server starts a separate native shell for each connection
and carries its PTY bytes over WebSocket.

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
options. The example uses Qt's static LGPL build route by default; distributors
must follow the [Qt linkage and distribution contract](../../docs/qt_rendering_policy.md).

## Run

On Linux, install `aiohttp` in a Python environment, then serve the
generated files:

```sh
python3 -m pip install aiohttp
python3 examples/browser_terminal/server.py \
    --directory build/browser_terminal -- /bin/sh -i
```

Open the URL printed by the server in a browser with WebGL 2 and WebAssembly
threads. The page contains the terminal surface. Type commands normally;
resizing the page resizes the remote PTY. Exiting the shell leaves its last
screen visible. Reloading starts a new shell.

Press **Tab** after opening the page to move keyboard focus into the terminal.
In the tested Chromium and Qt 6.12.1 combination, clicking the surface alone
does not activate Qt's browser keyboard target; press Tab again if input loses
focus. Resolving pointer activation is a follow-up for this prototype.

The server binds to loopback and supplies the isolation headers required by
WebAssembly threads. Each printed URL includes the development access token in
its fragment. For access to a server on another machine, use a tunnel that
preserves the loopback host and port. See [server usage and protocol](server.md)
for the command, lifecycle, and transport contract.

## Prototype boundary

This example exercises a dedicated remote shell through the real surface's
transport attachment. It uses the glyph renderer and bundled font; it does not
enable MSDF. The server is a development companion, with connection-scoped
shells and no session reattachment. Browser keyboard reservations, clipboard
permissions, and text composition remain subject to the browser and Qt's
WebAssembly platform integration.
