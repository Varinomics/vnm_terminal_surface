# Run the development shell server

Use a Linux host with Python 3.11 or newer, `aiohttp`, and kernel support for
`pidfd_send_signal` with `PIDFD_SIGNAL_PROCESS_GROUP`. The server checks that
capability at startup. After building the browser example, run this from the
repository root:

```sh
python3 -m venv /tmp/vnm-terminal-python
/tmp/vnm-terminal-python/bin/pip install aiohttp
/tmp/vnm-terminal-python/bin/python examples/browser_terminal/server.py \
    --directory /path/to/browser-build \
    --cwd /path/to/working-directory \
    -- /bin/bash --noprofile --norc -i
```

Open the printed `http://127.0.0.1:8765/browser_terminal.html#...` URL. The
fragment contains a capability generated for this server run; it grants access
to the configured shell. Each browser connection gets its own PTY and process.
Reloading opens a new shell. Closing the connection hangs up the foreground
job and shell, then kills any survivors in those retained process groups.
Deliberately detached processes are outside this example's lifetime management.
Stop the server with Ctrl+C.

The server accepts its exact loopback Host and Origin and verifies the
capability before starting a process. It also supplies the COOP and COEP
headers required by the threaded WebAssembly build. `--port` selects another
loopback port. The executable and working directory are chosen by the server's
command line; the browser supplies terminal input and grid dimensions.

Use [browser benchmark preparation](benchmark.md) to check prebuilt native demo
inputs and prepare a reproducible loopback run without starting the workload.
