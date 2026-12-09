const k_input_queue_bytes = 1024 * 1024;
const k_output_chunk_bytes = 16 * 1024;

/** One browser-local shell. The terminal returns output credit by resolving output(). */
export function create_browser_shell()
{
    const abort = new AbortController();
    let callbacks;
    let grid;
    let wasmer = null;
    let sandbox = null;
    let process = null;
    let start_task = null;
    let close_task = null;
    let input_task = Promise.resolve();
    let output_task = Promise.resolve();
    let queued_input_bytes = 0;
    let disposed = false;
    let failed = false;
    let ready_announced = false;
    let last_output_cr = false;

    async function load_compressed(path, content_type = "application/octet-stream")
    {
        const response = await fetch(new URL(path, import.meta.url), {signal: abort.signal});
        if (!response.ok) {
            throw new Error(`Unable to load browser shell assets: HTTP ${response.status}`);
        }
        const stream = response.body.pipeThrough(new DecompressionStream("gzip"));
        return new Response(stream, {headers: {"Content-Type": content_type}});
    }

    async function load_bytes(path)
    {
        const response = await load_compressed(path);
        return new Uint8Array(await response.arrayBuffer());
    }

    async function initialise()
    {
        const {Wasmer} = await import("./runtime/wasmer/dist/index.js");
        abort.signal.throwIfAborted();
        // A streamed Response preserves Wasm compilation during decompression.
        wasmer = new Wasmer({
            wasm: load_compressed("./runtime/wasmer/pkg/wasmer_sdk_js_bg.wasm.gz", "application/wasm"),
        });
        const [, bash_bytes, coreutils_bytes] = await Promise.all([
            wasmer.ready(),
            load_bytes("./runtime/bash.wasm.gz"),
            load_bytes("./runtime/coreutils.webc.gz"),
        ]);
        abort.signal.throwIfAborted();

        // The extracted module keeps the supplied Bash bytes while avoiding registry resolution.
        const bash = await wasmer.packages.create({
            modules: {bash: bash_bytes},
            commands: {bash: {module: "bash"}, sh: {module: "bash"}},
            entrypoint: "bash",
        });
        abort.signal.throwIfAborted();
        sandbox = await wasmer.sandboxes.create({
            packages: [bash, coreutils_bytes],
            // Readline writes its echo to stderr. Keep it ordered with command
            // output by joining the descriptors inside the actual shell.
            files: {"/workspace/.vnm-bashrc": "exec 2>&1\n"},
            env: {HOME: "/workspace", TERM: "xterm-256color", PS1: "browser:\\w$ "},
        });
        abort.signal.throwIfAborted();
        process = await sandbox.command("bash", [
            "--noprofile", "--rcfile", "/workspace/.vnm-bashrc", "-i",
        ]).spawn({
            terminal: {columns: grid.columns, rows: grid.rows},
        });
        abort.signal.throwIfAborted();
        // A resize accepted while spawn was pending must reach the new process.
        process.resizeTerminal(grid.columns, grid.rows);
    }

    async function deliver(bytes, announce_ready = true)
    {
        // WASIX streams use LF endings; supply the CR normally added by a native PTY.
        const normalized = new Uint8Array(bytes.length * 2);
        let length = 0;
        for (const byte of bytes) {
            if (byte === 10 && !last_output_cr) {
                normalized[length++] = 13;
            }
            normalized[length++] = byte;
            last_output_cr = byte === 13;
        }
        for (let offset = 0; offset < length && !disposed; offset += k_output_chunk_bytes) {
            await callbacks.output(normalized.subarray(offset, Math.min(offset + k_output_chunk_bytes, length)));
            if (announce_ready && !disposed && !ready_announced) {
                ready_announced = true;
                window.dispatchEvent(new Event("vnm-shell-ready"));
            }
        }
    }

    async function pump(stream)
    {
        for await (const bytes of stream) {
            if (disposed) {
                return;
            }
            // Both streams share one outstanding terminal delivery and its credit.
            output_task = output_task.then(() => deliver(bytes));
            await output_task;
        }
    }

    async function supervise(child)
    {
        await deliver(new TextEncoder().encode(
            "Browser-local Bash. Files reset when this page reloads.\r\n"), false);
        const [exit] = await Promise.all([
            child.wait(),
            pump(child.stdout),
            pump(child.stderr),
        ]);
        process = null;
        if (!disposed && !failed) {
            callbacks.exit(exit.exitCode);
        }
        await dispose();
    }

    function announce_error(error)
    {
        window.dispatchEvent(new CustomEvent("vnm-shell-error", {detail: String(error)}));
    }

    function fail(error)
    {
        if (disposed || failed) {
            return;
        }
        failed = true;
        announce_error(error);
        callbacks.error(String(error));
        void dispose().catch(console.error);
    }

    function start(dimensions, observers)
    {
        grid = dimensions;
        callbacks = observers;
        start_task = initialise();
        return start_task.then(() => {
            if (!disposed) {
                void supervise(process).catch(fail);
            }
        }, async error => {
            if (!disposed) {
                announce_error(error);
            }
            await dispose();
            throw error;
        });
    }

    function write(bytes)
    {
        if (disposed || failed || !start_task ||
            bytes.length > k_input_queue_bytes - queued_input_bytes)
        {
            return false;
        }
        const owned_bytes = bytes.slice();
        queued_input_bytes += owned_bytes.length;
        input_task = input_task.then(async () => {
            try {
                await start_task;
                if (!disposed && !failed && process) {
                    await process.stdin.write(owned_bytes);
                }
            }
            finally {
                queued_input_bytes -= owned_bytes.length;
            }
        }).catch(fail);
        return true;
    }

    function resize(columns, rows)
    {
        if (disposed || failed || !start_task) {
            return false;
        }
        grid = {columns, rows};
        try {
            if (process) {
                process.resizeTerminal(columns, rows);
            }
            return true;
        }
        catch (error) {
            fail(error);
            return false;
        }
    }

    function terminate()
    {
        if (disposed || failed || !start_task) {
            return false;
        }
        void start_task.then(async () => {
            if (!disposed && process) {
                await process.terminate();
            }
        }).catch(fail);
        return true;
    }

    function dispose()
    {
        if (close_task) {
            return close_task;
        }
        disposed = true;
        abort.abort();
        close_task = (async () => {
            await start_task?.catch(() => {});
            try {
                await sandbox?.close();
            }
            finally {
                await wasmer?.close();
            }
        })();
        return close_task;
    }

    return {start, write, resize, interrupt: () => write(Uint8Array.of(3)), terminate, dispose};
}
