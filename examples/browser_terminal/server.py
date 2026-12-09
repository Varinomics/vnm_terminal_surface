#!/usr/bin/env python3
"""Serve the browser terminal example and one native PTY per authenticated socket."""

import argparse
import asyncio
import contextlib
import errno
import fcntl
import json
import os
from pathlib import Path
import secrets
import signal
import struct
import sys
import termios


def shell_child(command):
    # The fresh process owns a session; acquire its controlling terminal before exec.
    fcntl.ioctl(0, termios.TIOCSCTTY, 0)
    os.execvpe(command[0], command, os.environ)


if __name__ == "__main__" and sys.argv[1:2] == ["--pty-child"]:
    shell_child(sys.argv[2:])


from aiohttp import WSMsgType, web


OUTPUT_BYTES = 16_384
MAX_MESSAGE_BYTES = 1_048_576
MAX_PENDING_INPUT_BYTES = 4 * MAX_MESSAGE_BYTES
PIDFD_SIGNAL_PROCESS_GROUP = 1 << 2


def signal_retained_group(descriptor, requested_signal):
    with contextlib.suppress(ProcessLookupError):
        signal.pidfd_send_signal(descriptor, requested_signal, None, PIDFD_SIGNAL_PROCESS_GROUP)


@contextlib.contextmanager
def retain_process_group(group, session):
    # Match the native backend's custody: retain the kernel identity across shell exit/reaping.
    descriptor = os.open(f"/proc/{group}", os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
    try:
        with os.fdopen(os.open("stat", os.O_RDONLY, dir_fd=descriptor)) as status:
            fields = status.read().rsplit(")", 1)[1].split()
        if int(fields[2]) != group or int(fields[3]) != session:
            raise ProcessLookupError("The terminal process group no longer belongs to its session.")
        signal_retained_group(descriptor, 0)
        yield descriptor
    finally:
        os.close(descriptor)


def require_process_group_signals():
    descriptor = os.open("/proc/self", os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
    try:
        signal_retained_group(descriptor, 0)
    finally:
        os.close(descriptor)


async def descriptor_ready(descriptor, write=False):
    loop = asyncio.get_running_loop()
    ready = loop.create_future()
    remove = loop.remove_writer if write else loop.remove_reader

    def completed():
        remove(descriptor)
        if not ready.done():
            ready.set_result(None)

    add = loop.add_writer if write else loop.add_reader
    add(descriptor, completed)
    try:
        await ready
    finally:
        remove(descriptor)


def grid_size(message):
    columns, rows = message.get("columns"), message.get("rows")
    if not all(type(value) is int and 1 <= value <= 1_000 for value in (columns, rows)):
        raise ValueError("Terminal dimensions must be integers between 1 and 1000.")
    return columns, rows


def control_message(message):
    if message.type != WSMsgType.TEXT:
        raise ValueError("A terminal control message was expected.")
    control = json.loads(message.data)
    if not isinstance(control, dict) or not isinstance(control.get("type"), str):
        raise ValueError("The terminal control message is invalid.")
    return control


class Pty_session:
    def __init__(self, process, master):
        self.process = process
        self.master = master
        self.ack = None
        self.pending_bytes = 0
        self.input_queue = asyncio.Queue()
        self.pending_input_bytes = 0

    @classmethod
    async def start(cls, command, directory, columns, rows):
        master, slave = os.openpty()
        try:
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))
            environment = dict(os.environ, TERM="xterm-256color", COLORTERM="truecolor")
            process = await asyncio.create_subprocess_exec(
                sys.executable, str(Path(__file__).resolve()), "--pty-child", *command,
                stdin=slave, stdout=slave, stderr=slave, cwd=directory,
                env=environment, start_new_session=True,
            )
            os.set_blocking(master, False)
            return cls(process, master)
        except BaseException:
            os.close(master)
            raise
        finally:
            os.close(slave)

    def resize(self, columns, rows):
        fcntl.ioctl(self.master, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))

    def signal_foreground(self, requested_signal):
        try:
            foreground = os.tcgetpgrp(self.master)
            if foreground > 0:
                os.killpg(foreground, requested_signal)
        except ProcessLookupError:
            pass

    def enqueue_input(self, data):
        if self.pending_input_bytes + len(data) > MAX_PENDING_INPUT_BYTES:
            raise ValueError("The terminal input queue is full.")
        self.pending_input_bytes += len(data)
        self.input_queue.put_nowait(data)

    async def input(self):
        # Output acknowledgements must remain readable while a paste waits for the PTY.
        while True:
            remaining = memoryview(await self.input_queue.get())
            while remaining:
                try:
                    written = os.write(self.master, remaining)
                    self.pending_input_bytes -= written
                    remaining = remaining[written:]
                except BlockingIOError:
                    await descriptor_ready(self.master, write=True)

    def acknowledge(self, byte_count):
        if type(byte_count) is not int or byte_count != self.pending_bytes or self.ack is None:
            raise ValueError("The terminal output acknowledgement is invalid.")
        self.pending_bytes = 0
        self.ack.set_result(None)
        self.ack = None

    async def output(self, socket):
        while True:
            try:
                data = os.read(self.master, OUTPUT_BYTES)
            except BlockingIOError:
                await descriptor_ready(self.master)
                continue
            except OSError as error:
                # Linux reports the final slave close as EIO rather than a zero-byte read.
                if error.errno != errno.EIO:
                    raise
                break
            if not data:
                break
            self.pending_bytes = len(data)
            self.ack = asyncio.get_running_loop().create_future()
            acknowledged = self.ack
            await socket.send_bytes(data)
            await acknowledged
        code = await self.process.wait()
        await socket.send_json({"type": "exit", "code": code})
        await socket.close()

    async def stop(self):
        groups = {self.process.pid}
        foreground = os.tcgetpgrp(self.master)
        if foreground > 0:
            groups.add(foreground)
        with contextlib.ExitStack() as ownership:
            retained = []
            for group in groups:
                try:
                    retained.append(ownership.enter_context(retain_process_group(group, self.process.pid)))
                except (FileNotFoundError, ProcessLookupError):
                    continue
            for descriptor in retained:
                signal_retained_group(descriptor, signal.SIGHUP)
            try:
                await asyncio.wait_for(self.process.wait(), 1)
            except TimeoutError:
                pass
            finally:
                # Foreground jobs may ignore HUP even when the shell has already exited.
                for descriptor in retained:
                    signal_retained_group(descriptor, signal.SIGKILL)
            await self.process.wait()

    async def close(self):
        try:
            await self.stop()
        finally:
            os.close(self.master)


class Development_server:
    def __init__(self, directory, command, working_directory, port):
        require_process_group_signals()
        self.directory = directory
        self.command = command
        self.working_directory = working_directory
        self.origin = f"http://127.0.0.1:{port}"
        self.token = secrets.token_urlsafe(32)
        self.sockets = set()

    @web.middleware
    async def restrict_host(self, request, handler):
        if request.host != self.origin.removeprefix("http://"):
            raise web.HTTPForbidden(text="This server accepts its loopback origin only.")
        return await handler(request)

    async def response_headers(self, request, response):
        response.headers["Cross-Origin-Opener-Policy"] = "same-origin"
        response.headers["Cross-Origin-Embedder-Policy"] = "require-corp"
        response.headers["Cross-Origin-Resource-Policy"] = "same-origin"
        response.headers["Referrer-Policy"] = "no-referrer"
        response.headers["Cache-Control"] = "no-store"

    async def index(self, request):
        raise web.HTTPFound("/browser_terminal.html")

    async def terminal(self, request):
        if request.headers.get("Origin") != self.origin:
            raise web.HTTPForbidden(text="The terminal requires the example page's origin.")
        socket = web.WebSocketResponse(max_msg_size=MAX_MESSAGE_BYTES, compress=False)
        await socket.prepare(request)
        self.sockets.add(socket)
        session = None
        tasks = []
        try:
            message = control_message(await socket.receive(timeout=10))
            supplied_token = message.get("token")
            if (message["type"] != "auth" or not isinstance(supplied_token, str)
                    or not supplied_token.isascii()
                    or not secrets.compare_digest(supplied_token, self.token)):
                await socket.close(code=1008, message=b"Invalid development capability.")
                return socket
            await socket.send_json({"type": "ready"})
            message = control_message(await socket.receive(timeout=10))
            if message["type"] != "start":
                raise ValueError("A terminal start request was expected.")
            columns, rows = grid_size(message)
            session = await Pty_session.start(
                self.command, self.working_directory, columns, rows,
            )
            await socket.send_json({"type": "started"})
            tasks = [
                asyncio.create_task(session.output(socket)),
                asyncio.create_task(session.input()),
                asyncio.create_task(self.receive(socket, session)),
            ]
            completed, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            for task in completed:
                task.result()
        except (ValueError, OSError, TimeoutError) as error:
            if not socket.closed:
                await socket.send_json({"type": "error", "message": str(error)})
                await socket.close(code=1011)
        finally:
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)
            try:
                if session is not None:
                    await session.close()
            finally:
                self.sockets.discard(socket)
        return socket

    async def receive(self, socket, session):
        async for message in socket:
            if message.type == WSMsgType.BINARY:
                session.enqueue_input(message.data)
                continue
            if message.type == WSMsgType.ERROR:
                break
            control = control_message(message)
            kind = control["type"]
            if kind == "ack":
                session.acknowledge(control.get("bytes"))
            elif kind == "resize":
                columns, rows = grid_size(control)
                resize_id = control.get("id")
                if not isinstance(resize_id, str) or not resize_id.isascii() or not resize_id.isdecimal():
                    raise ValueError("The terminal resize identifier is invalid.")
                session.resize(columns, rows)
                await socket.send_json({
                    "type": "resized", "id": resize_id, "columns": columns, "rows": rows,
                })
            elif kind == "interrupt":
                session.signal_foreground(signal.SIGINT)
            elif kind == "terminate":
                await session.stop()
            else:
                raise ValueError("The terminal control message is unknown.")

    async def shutdown(self, application):
        await asyncio.gather(*(socket.close(code=1001) for socket in list(self.sockets)))

    def application(self):
        application = web.Application(middlewares=[self.restrict_host])
        application.on_response_prepare.append(self.response_headers)
        application.on_shutdown.append(self.shutdown)
        application.router.add_get("/", self.index)
        application.router.add_get("/terminal", self.terminal)
        application.router.add_static("/", self.directory, show_index=False, follow_symlinks=False)
        return application


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", required=True, type=Path, help="directory of the Wasm build")
    parser.add_argument("--cwd", type=Path, default=Path.cwd(), help="shell working directory")
    parser.add_argument("--port", type=int, default=8765, help="loopback HTTP and WebSocket port")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="shell command after -- (default: /bin/sh -i)")
    arguments = parser.parse_args()
    command = arguments.command
    if command[:1] == ["--"]:
        command = command[1:]
    command = command or ["/bin/sh", "-i"]
    directory = arguments.directory.resolve(strict=True)
    working_directory = arguments.cwd.resolve(strict=True)
    if not (directory / "browser_terminal.html").is_file():
        parser.error("--directory must contain browser_terminal.html from the Wasm build")
    if not working_directory.is_dir() or not 1 <= arguments.port <= 65535:
        parser.error("--cwd must be a directory and --port must be between 1 and 65535")
    try:
        server = Development_server(directory, command, working_directory, arguments.port)
    except (AttributeError, OSError) as error:
        parser.error(f"Linux retained process-group signals are required: {error}")
    print(f"Open {server.origin}/browser_terminal.html#{server.token}", flush=True)
    web.run_app(server.application(), host="127.0.0.1", port=arguments.port, access_log=None, print=None)


if __name__ == "__main__":
    main()
