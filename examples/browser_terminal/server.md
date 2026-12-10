# Run the development native terminal server

The browser runs the terminal surface; a native process runs on the server's
machine. One Python `aiohttp` server owns the loopback HTTP/WebSocket endpoint
and starts a connection-scoped `browser_terminal_backend` helper. The helper
uses the surface's existing Windows ConPTY or POSIX PTY backend, including its
process ownership, asynchronous resize, output buffering, and cleanup.

Windows can run Windows workloads directly. Linux, including WSL, runs Linux
workloads. A Windows browser can connect to either server. A Linux/WSL helper
does not provide Windows ConPTY custody for a Windows executable.

## Build the native helper

Build the browser assets as described in [README.md](README.md), then build the
helper with a **desktop Qt 6.12 or newer** kit in a separate build directory.
From the repository root on Linux:

```sh
/path/to/Qt/desktop/bin/qt-cmake -S . -B build/browser_backend -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    -DVNM_TERMINAL_BUILD_BROWSER_BACKEND=ON
cmake --build build/browser_backend --target browser_terminal_backend
```

On Windows, follow [the repository toolchain policy](../../AGENTS.md#local-windows-toolchain)
and the user-wide policy it identifies for the developer environment, compiler,
generator and build queue. Configure and regenerate through that queue in the
required developer environment; use a fresh Release build directory when its
compiler or generator changes. Add these project arguments to that
policy-selected configure command:

```text
-S . -B build/browser_backend
-DCMAKE_BUILD_TYPE=Release
-DBUILD_TESTING=OFF
-DVNM_TERMINAL_BUILD_BROWSER_BACKEND=ON
```

Build the `browser_terminal_backend` target through the same queue using the
selected generator's build command. Use its actual output path for `--backend`
below; a multi-configuration generator may put it under a `Release` directory.
This example has no separate Windows toolchain exception.

The Windows target uses the existing `vnm_terminal_deploy_conpty` helper to
stage `conpty.dll`, the architecture-specific `OpenConsole.exe` directories,
resources and notices. It also copies linked Qt runtime DLLs. Keep that staged
layout beside `browser_terminal_backend.exe`; copying only the executable is
insufficient. The helper is an internal framed-stdio companion, not an
interactive terminal executable or a second HTTP server.

## Start the loopback server

Use Python 3.11 or newer and install `aiohttp` in the same interpreter used to
run the server. Linux example:

```sh
python3 -m venv /tmp/vnm-terminal-python
/tmp/vnm-terminal-python/bin/python -m pip install aiohttp
/tmp/vnm-terminal-python/bin/python examples/browser_terminal/server.py \
    --directory /path/to/browser-build \
    --backend build/browser_backend/browser_terminal_backend \
    --cwd /path/to/working-directory \
    -- /bin/bash --noprofile --norc -i
```

Windows example:

```powershell
python -m venv .venv-browser
& ./.venv-browser/Scripts/python.exe -m pip install aiohttp
& ./.venv-browser/Scripts/python.exe examples/browser_terminal/server.py `
    --directory C:/work/browser-build `
    --backend build/browser_backend/browser_terminal_backend.exe `
    --cwd C:/work `
    -- powershell.exe -NoLogo -NoProfile
```

`--backend` is required; the earlier Python-only Linux PTY path has been
replaced. The native command after `--` and its working directory are selected
by the server operator. For a demo, replace the shell command with its existing
native producer invocation. Environment variables are inherited from the
server. Use [browser benchmark preparation](benchmark.md) for the Nelostie and
Impulse GERP 2025 recipes and measurement boundaries.

Open the printed `http://127.0.0.1:8765/browser_terminal.html#...` URL. Its
fragment contains a capability generated for that server run. Each authenticated
connection gets its own helper, PTY and process. Reloading starts another
instance with the same server-selected argv and cwd. Closing the connection
closes the helper's input, revokes callbacks, and invokes native backend cleanup.
Python drains the helper's output during shutdown; after five seconds it kills
an unresponsive helper. Native process-family custody and its platform limits
are those of the existing backend. The bridge adds no detached-process
reattachment or ownership mechanism. Stop the server with Ctrl+C.

The server binds to `127.0.0.1` and accepts its exact loopback Host and Origin.
It verifies the capability before starting the helper; the helper starts the
configured command only after a valid terminal start request. It supplies the
COOP/COEP headers required by the threaded WebAssembly build. `--port` selects
another loopback port. A tunnel to another machine must preserve the same
loopback host and port; record that topology separately for measurements.

## Transport contract

The authenticated WebSocket carries binary terminal bytes and JSON controls.
Browser controls never select a command, working directory or environment.

| Direction | Control | Meaning |
| --- | --- | --- |
| Browser → server | `auth {token}` | Authenticate this connection. |
| Server → browser | `ready {backend, fixed_cell_pixel_size, owns_screen_buffers}` | Establish native capabilities before the terminal session is constructed. |
| Browser → server | `start {columns, rows, cell_pixel_size}` | Start the configured command; the optional cell object has `width` and `height`. |
| Server → browser | `started` | Native start was accepted; output may follow. |
| Browser → server | `ack {bytes}` | Return credit for exactly the last binary output packet. |
| Browser → server | `resize {id, columns, rows}` | Request a resize with a decimal-string transaction identifier. |
| Server → browser | `resized {id, columns, rows, superseded, error}` | Report the native resize completion; `error` is null or a message. |
| Browser → server | `cell_size {width, height}` | Update the display's cell pixels without a grid transaction. |
| Browser → server | `interrupt` / `terminate` | Invoke the owned backend's operation. |
| Server → browser | `exit {code, reason}` / `error {message}` | Report native disposition or connection failure. |

Windows advertises the backend's fixed 10×20 pixel cell and ownership of primary
and alternate screen buffers. The transport caches these before authentication
is published to the surface, matching the session's initialization contract.
For a backend without a fixed cell, the browser sends its display cell before
start and when it changes, so POSIX `winsize` pixel fields remain meaningful.

The Python/native pipe uses a one-byte kind (`J` for UTF-8 JSON, `B` for bytes),
a four-byte big-endian payload length and that payload. Its initial `configure`
JSON carries only the server's argv/cwd. This keeps Unicode arguments out of a
second command-line parsing layer on Windows. The remaining controls match the
WebSocket contract; the pipe is not exposed as a network service.

Only one output packet of at most 16 KiB may be unacknowledged. The helper pauses
delivery through the native backend and retains its existing bounded pipe
drain; callbacks do not wait for browser credit. Native resize/stop controls
continue while credit is withheld, and Python keeps reading their completion
messages. Native exit drain can ignore pause, so the helper has a separate
4 MiB tail limit with an explicit overflow failure. It sends `exit` only after
that queued output and the outstanding packet have been acknowledged.

WebSocket messages and pipe controls are limited to 1 MiB. Input is split into
64 KiB pipe packets; the Python input queue is limited to 4 MiB and the native
backend retains its own write admission limit. Malformed packets and fatal
backend errors end the connection; resize errors complete their transaction.
Byte credit measures transport
acceptance, and `exit` reports the process disposition. Neither proves final
screen presentation or physical display scanout.

## Validation

With `BUILD_TESTING=ON`, the Linux and Windows native builds register
`vnm_terminal_browser_native_bridge`. It uses a small child to check argv/cwd,
startup capabilities and pixel geometry, held-credit resize progress, bounded
packets, final output before exit, malformed input, loopback authentication,
and cleanup on EOF/disconnect. The existing native CI builds this helper and
runs that test using its `aiohttp` environment. These are implementation checks;
the demo performance runs described in `benchmark.md` remain separate evidence.
