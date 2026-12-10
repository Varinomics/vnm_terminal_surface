#!/usr/bin/env python3
"""Serve browser terminal assets and a connection-scoped native terminal backend."""

import argparse
import asyncio
import json
from pathlib import Path
import secrets
import struct

from aiohttp import WSMsgType, web


OUTPUT_BYTES = 16_384
INPUT_BYTES = 65_536
MAX_MESSAGE_BYTES = 1_048_576
MAX_PENDING_INPUT_BYTES = 4 * MAX_MESSAGE_BYTES


def grid_size(message):
    columns, rows = message.get("columns"), message.get("rows")
    if not all(type(value) is int and 1 <= value <= 1_000 for value in (columns, rows)):
        raise ValueError("Terminal dimensions must be integers between 1 and 1000.")
    return columns, rows


def cell_size(message):
    if not isinstance(message, dict):
        raise ValueError("The terminal cell size is invalid.")
    width, height = message.get("width"), message.get("height")
    if not all(type(value) is int and 1 <= value <= 2_147_483_647 for value in (width, height)):
        raise ValueError("Terminal cell dimensions must be positive integers.")
    return {"width": width, "height": height}


def control_message(message):
    if message.type != WSMsgType.TEXT:
        raise ValueError("A terminal control message was expected.")
    control = json.loads(message.data)
    if not isinstance(control, dict) or not isinstance(control.get("type"), str):
        raise ValueError("The terminal control message is invalid.")
    return control


class Native_session:
    def __init__(self, process):
        self.process = process
        self.writer_lock = asyncio.Lock()
        self.pending_bytes = 0
        self.input_queue = asyncio.Queue()
        self.pending_input_bytes = 0

    @classmethod
    async def create(cls, backend, command, directory):
        process = await asyncio.create_subprocess_exec(
            str(backend), stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
            limit=MAX_MESSAGE_BYTES,
        )
        session = cls(process)
        try:
            # Launch configuration comes only from the server, before browser controls.
            await session.send_control({"type": "configure", "argv": command, "cwd": str(directory)})
        except BaseException:
            await session.close()
            raise
        return session

    async def send_packet(self, kind, data):
        async with self.writer_lock:
            self.process.stdin.write(struct.pack("!cI", kind, len(data)) + data)
            await self.process.stdin.drain()

    async def send_control(self, control):
        data = json.dumps(control, ensure_ascii=False).encode("utf-8")
        if len(data) > MAX_MESSAGE_BYTES:
            raise ValueError("The native backend control packet exceeds its size limit.")
        await self.send_packet(b"J", data)

    async def receive_packet(self):
        kind, count = struct.unpack("!cI", await self.process.stdout.readexactly(5))
        limit = OUTPUT_BYTES if kind == b"B" else MAX_MESSAGE_BYTES
        if kind not in (b"B", b"J") or not 1 <= count <= limit:
            raise ValueError("The native backend packet is invalid.")
        data = await self.process.stdout.readexactly(count)
        if kind == b"B":
            return data
        message = json.loads(data)
        if not isinstance(message, dict) or not isinstance(message.get("type"), str):
            raise ValueError("The native backend control packet is invalid.")
        return message

    async def expect_control(self, kind):
        message = await asyncio.wait_for(self.receive_packet(), 10)
        if isinstance(message, dict) and message["type"] == "error":
            raise ValueError(message["message"])
        if not isinstance(message, dict) or message["type"] != kind:
            raise ValueError(f"The native backend did not report {kind}.")
        return message

    def enqueue_input(self, data):
        if self.pending_input_bytes + len(data) > MAX_PENDING_INPUT_BYTES:
            raise ValueError("The terminal input queue is full.")
        self.pending_input_bytes += len(data)
        self.input_queue.put_nowait(data)

    async def input(self):
        while True:
            data = await self.input_queue.get()
            for offset in range(0, len(data), INPUT_BYTES):
                chunk = data[offset:offset + INPUT_BYTES]
                await self.send_packet(b"B", chunk)
                self.pending_input_bytes -= len(chunk)

    async def acknowledge(self, byte_count):
        if type(byte_count) is not int or byte_count == 0 or byte_count != self.pending_bytes:
            raise ValueError("The terminal output acknowledgement is invalid.")
        self.pending_bytes = 0
        await self.send_control({"type": "ack", "bytes": byte_count})

    async def output(self, socket):
        while True:
            message = await self.receive_packet()
            if isinstance(message, bytes):
                if self.pending_bytes:
                    raise ValueError("The native backend exceeded its output allowance.")
                self.pending_bytes = len(message)
                await socket.send_bytes(message)
                # Continue reading controls: resize completion can unblock a
                # browser that has paused ingress and withheld byte credit.
                continue
            if message["type"] not in ("resized", "exit", "error"):
                raise ValueError("The native backend sent an unexpected control message.")
            if message["type"] == "exit" and self.pending_bytes:
                raise ValueError("The native backend exited with unacknowledged output.")
            await socket.send_json(message)
            if message["type"] in ("exit", "error"):
                await socket.close()
                return

    async def close(self):
        self.process.stdin.close()

        async def retire():
            # EOF revokes native callbacks. Keep draining bounded chunks so
            # shutdown callbacks cannot block on a full stdout pipe.
            while await self.process.stdout.read(INPUT_BYTES):
                pass
            await self.process.wait()

        try:
            await asyncio.wait_for(retire(), 5)
        except TimeoutError:
            if self.process.returncode is None:
                try:
                    self.process.kill()
                except ProcessLookupError:
                    pass
            await self.process.wait()


class Development_server:
    def __init__(self, directory, backend, command, working_directory, port):
        self.backend = backend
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
            session = await Native_session.create(self.backend, self.command, self.working_directory)
            await socket.send_json(await session.expect_control("ready"))
            message = control_message(await socket.receive(timeout=10))
            if message["type"] != "start":
                raise ValueError("A terminal start request was expected.")
            columns, rows = grid_size(message)
            cell = message.get("cell_pixel_size")
            await session.send_control({
                "type": "start", "columns": columns, "rows": rows,
                "cell_pixel_size": None if cell is None else cell_size(cell),
            })
            await socket.send_json(await session.expect_control("started"))
            tasks = [
                asyncio.create_task(session.output(socket)),
                asyncio.create_task(session.input()),
                asyncio.create_task(self.receive(socket, session)),
            ]
            completed, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            for task in completed:
                task.result()
        except (ValueError, OSError, TimeoutError, asyncio.IncompleteReadError) as error:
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
                await session.acknowledge(control.get("bytes"))
            elif kind == "resize":
                columns, rows = grid_size(control)
                resize_id = control.get("id")
                if not isinstance(resize_id, str) or not resize_id.isascii() or not resize_id.isdecimal():
                    raise ValueError("The terminal resize identifier is invalid.")
                await session.send_control({
                    "type": "resize", "id": resize_id, "columns": columns, "rows": rows,
                })
            elif kind == "interrupt":
                await session.send_control({"type": "interrupt"})
            elif kind == "terminate":
                await session.send_control({"type": "terminate"})
            elif kind == "cell_size":
                await session.send_control({"type": "cell_size", **cell_size(control)})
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
    parser.add_argument("--backend", required=True, type=Path, help="prebuilt browser_terminal_backend executable")
    parser.add_argument("--cwd", type=Path, default=Path.cwd(), help="shell working directory")
    parser.add_argument("--port", type=int, default=8765, help="loopback HTTP and WebSocket port")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="native command after --")
    arguments = parser.parse_args()
    command = arguments.command
    if command[:1] == ["--"]:
        command = command[1:]
    if not command:
        parser.error("name the native command after --")
    directory = arguments.directory.resolve(strict=True)
    backend = arguments.backend.resolve(strict=True)
    working_directory = arguments.cwd.resolve(strict=True)
    if not (directory / "browser_terminal.html").is_file():
        parser.error("--directory must contain browser_terminal.html from the Wasm build")
    if not backend.is_file():
        parser.error("--backend must name the prebuilt browser_terminal_backend executable")
    if not working_directory.is_dir() or not 1 <= arguments.port <= 65535:
        parser.error("--cwd must be a directory and --port must be between 1 and 65535")
    server = Development_server(directory, backend, command, working_directory, arguments.port)
    print(f"Open {server.origin}/browser_terminal.html#{server.token}", flush=True)
    web.run_app(server.application(), host="127.0.0.1", port=arguments.port, access_log=None, print=None)


if __name__ == "__main__":
    main()
