#!/usr/bin/env python3
"""Finite native-helper and authenticated loopback checks with a small child."""

import argparse
import asyncio
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import unittest

from aiohttp import ClientSession, WSServerHandshakeError, web


def write_output(data):
    remaining = memoryview(data)
    while remaining:
        written = os.write(1, remaining)
        if written <= 0:
            raise OSError("Child output write made no progress")
        remaining = remaining[written:]


if sys.argv[1:2] == ["--child"]:
    mode, marker, argument = sys.argv[2:5]
    child_record = {"pid": os.getpid(), "argument": argument, "cwd": str(Path.cwd())}
    if sys.platform == "linux":
        import fcntl
        import termios

        def terminal_size():
            return struct.unpack("HHHH", fcntl.ioctl(0, termios.TIOCGWINSZ, b"\0" * 8))

        child_record["initial_size"] = terminal_size()
    Path(marker).write_text(json.dumps(child_record))
    write_output(b"BRIDGE_CHILD_READY\r\n")
    if mode in ("burst", "reply_tail"):
        sys.stdin.buffer.readline()
        if sys.platform == "linux":
            child_record["final_size"] = terminal_size()
            Path(marker).write_text(json.dumps(child_record))
        if mode == "reply_tail":
            write_output(b"\x1b[6n" + b"x" * 40_000 + b"\r\nBRIDGE_EXIT_TAIL_FINAL\r\n")
        else:
            write_output(b"x" * 100_000 + b"\r\nBRIDGE_FINAL_OUTPUT\r\n")
    else:
        sys.stdin.buffer.read()
    sys.exit(0)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--backend", required=True, type=Path)
arguments, remaining = parser.parse_known_args()
BACKEND = arguments.backend.resolve()
SERVER_PATH = Path(__file__).resolve().parents[2] / "examples/browser_terminal/server.py"
spec = importlib.util.spec_from_file_location("browser_development_server", SERVER_PATH)
server = importlib.util.module_from_spec(spec)
spec.loader.exec_module(server)


@contextlib.contextmanager
def observe_child_exit(pid):
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        handle = kernel.OpenProcess(0x00100000, False, pid)
        if not handle:
            raise OSError(ctypes.get_last_error(), "Could not retain the child process for the EOF check")
        try:
            yield lambda: kernel.WaitForSingleObject(handle, 5000) == 0
        finally:
            kernel.CloseHandle(handle)
    else:
        import select

        descriptor = os.pidfd_open(pid)
        try:
            yield lambda: bool(select.select([descriptor], [], [], 5)[0])
        finally:
            os.close(descriptor)


class Native_bridge_tests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="vnm bridge ")
        self.directory = Path(self.temporary.name)
        self.marker = self.directory / "child Ω.json"
        self.argument = 'argument with spaces, Ω and "quotes"'
        self.sessions = []

    async def asyncTearDown(self):
        for session in self.sessions:
            await session.close()
        self.temporary.cleanup()

    def command(self, mode):
        return [sys.executable, "-u", str(Path(__file__).resolve()),
                "--child", mode, str(self.marker), self.argument]

    def check_capabilities(self, ready):
        self.assertEqual(ready["type"], "ready")
        if sys.platform == "win32":
            self.assertEqual(ready["backend"], "windows_conpty")
            self.assertTrue(ready["owns_screen_buffers"])
            self.assertEqual(ready["fixed_cell_pixel_size"], {"width": 10, "height": 20})
        else:
            self.assertEqual(ready["backend"], "posix_pty")
            self.assertFalse(ready["owns_screen_buffers"])
            self.assertIsNone(ready["fixed_cell_pixel_size"])

    async def started_session(self, mode):
        session = await server.Native_session.create(BACKEND, self.command(mode), self.directory)
        self.sessions.append(session)
        self.check_capabilities(await session.expect_control("ready"))
        self.assertFalse(self.marker.exists(), "handshake must not start the native command")
        await session.send_control({"type": "start", "columns": 80, "rows": 24,
                                    "cell_pixel_size": {"width": 9, "height": 18}})
        await session.expect_control("started")
        output = bytearray()
        while b"BRIDGE_CHILD_READY" not in output:
            message = await asyncio.wait_for(session.receive_packet(), 10)
            self.assertIsInstance(message, bytes, message)
            self.assertLessEqual(len(message), server.OUTPUT_BYTES)
            output.extend(message)
            if b"BRIDGE_CHILD_READY" not in output:
                await session.send_control({"type": "ack", "bytes": len(message)})
        child = json.loads(self.marker.read_text())
        self.assertEqual(child["argument"], self.argument)
        self.assertEqual(Path(child["cwd"]), self.directory)
        if sys.platform == "linux":
            self.assertEqual(child["initial_size"], [24, 80, 720, 432])
        return session, len(message), child["pid"]

    async def test_credit_preserves_resize_progress_and_final_output(self):
        session, credit, unused_pid = await self.started_session("burst")
        await session.send_control({"type": "cell_size", "width": 10, "height": 20})
        for identifier, columns in (("1", 81), ("2", 82), ("3", 83)):
            await session.send_control({"type": "resize", "id": identifier, "columns": columns, "rows": 25})
        completed = {}
        while len(completed) != 3:
            message = await asyncio.wait_for(session.receive_packet(), 10)
            self.assertIsInstance(message, dict, "another output packet crossed the held credit")
            self.assertEqual(message["type"], "resized", message)
            self.assertIsNone(message["error"])
            self.assertIsInstance(message["superseded"], bool)
            completed[message["id"]] = message
        for identifier, columns in (("1", 81), ("2", 82), ("3", 83)):
            self.assertEqual(completed[identifier]["columns"], columns)
            self.assertEqual(completed[identifier]["rows"], 25)
        self.assertFalse(completed["3"]["superseded"])
        await session.send_packet(b"B", b"continue\r")
        await session.send_control({"type": "ack", "bytes": credit})
        output = bytearray()
        while True:
            message = await asyncio.wait_for(session.receive_packet(), 10)
            if isinstance(message, dict):
                self.assertEqual(message["type"], "exit", message)
                self.assertEqual(message["code"], 0)
                self.assertEqual(message["reason"], "exited")
                break
            self.assertLessEqual(len(message), server.OUTPUT_BYTES)
            output.extend(message)
            await session.send_control({"type": "ack", "bytes": len(message)})
        self.assertIn(b"BRIDGE_FINAL_OUTPUT", output)
        if sys.platform == "linux":
            self.assertEqual(json.loads(self.marker.read_text())["final_size"], [25, 83, 830, 500])

    async def test_rejects_oversized_input_without_starting_child(self):
        session = await server.Native_session.create(BACKEND, self.command("idle"), self.directory)
        self.sessions.append(session)
        self.check_capabilities(await session.expect_control("ready"))
        # A rejected length must not wait for or allocate its claimed payload.
        session.process.stdin.write(struct.pack("!cI", b"B", server.INPUT_BYTES + 1))
        await session.process.stdin.drain()
        message = await asyncio.wait_for(session.receive_packet(), 10)
        self.assertEqual(message["type"], "error", message)
        self.assertFalse(self.marker.exists())

    async def test_terminal_reply_during_exit_tail_preserves_output(self):
        session, credit, pid = await self.started_session("reply_tail")
        with observe_child_exit(pid) as exited:
            await session.send_packet(b"B", b"finish\r")
            self.assertTrue(exited(), "finite tail child did not exit while READY credit was held")
        # Native wait revokes input before draining output. A valid resize's
        # requires-running rejection observes that state, without a sleep or
        # depending on the relative scheduling of our and the backend's waits.
        deadline = asyncio.get_running_loop().time() + 5
        while True:
            await session.send_control({"type": "resize", "id": "1", "columns": 80, "rows": 24})
            completed = await asyncio.wait_for(session.receive_packet(), 5)
            self.assertEqual(completed["type"], "resized", completed)
            if isinstance(completed["error"], str) and "requires a running process" in completed["error"]:
                break
            self.assertLess(asyncio.get_running_loop().time(), deadline,
                            "native wait did not revoke input after observed child exit")
        await session.send_control({"type": "ack", "bytes": credit})
        first_tail = await asyncio.wait_for(session.receive_packet(), 10)
        self.assertIsInstance(first_tail, bytes, first_tail)
        self.assertLessEqual(len(first_tail), server.OUTPUT_BYTES)
        # Simulate the browser's CPR reply while it is consuming exit-tail
        # output. ConPTY may answer the child query itself, so the incoming
        # reply is explicit on both platforms instead of assuming passthrough.
        await session.send_packet(b"B", b"\x1b[1;1R")
        await session.send_control({"type": "ack", "bytes": len(first_tail)})
        output = bytearray(first_tail)
        while True:
            message = await asyncio.wait_for(session.receive_packet(), 10)
            if isinstance(message, dict):
                self.assertEqual(message["type"], "exit", message)
                self.assertEqual(message["code"], 0)
                self.assertEqual(message["reason"], "exited")
                break
            self.assertLessEqual(len(message), server.OUTPUT_BYTES)
            output.extend(message)
            await session.send_control({"type": "ack", "bytes": len(message)})
        self.assertIn(b"BRIDGE_EXIT_TAIL_FINAL", output)
        if sys.platform == "linux":
            self.assertIn(b"\x1b[6n", output)

    async def test_stop_and_eof_with_output_credit_held(self):
        session, unused_credit, pid = await self.started_session("idle")
        with observe_child_exit(pid) as exited:
            await session.send_control({"type": "terminate"})
            await session.send_control({"type": "resize", "id": "1", "columns": 90, "rows": 30})
            message = await asyncio.wait_for(session.receive_packet(), 10)
            self.assertEqual(message["type"], "resized", message)
            self.assertTrue(message["superseded"] or isinstance(message["error"], str))
            await session.close()
            self.sessions.remove(session)
            self.assertTrue(exited(), "native child survived stop/EOF while output credit was held")

    async def test_authenticated_loopback_and_disconnect(self):
        (self.directory / "browser_terminal.html").write_text("browser fixture")
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        port = listener.getsockname()[1]
        companion = server.Development_server(
            self.directory, BACKEND, self.command("idle"), self.directory, port)
        runner = web.AppRunner(companion.application())
        await runner.setup()
        try:
            await web.SockSite(runner, listener).start()
            async with ClientSession() as client:
                response = await client.get(companion.origin + "/browser_terminal.html")
                self.assertEqual(response.status, 200)
                self.assertEqual(response.headers["Cross-Origin-Opener-Policy"], "same-origin")
                self.assertEqual(response.headers["Cross-Origin-Embedder-Policy"], "require-corp")
                await response.read()
                response = await client.get(companion.origin + "/", headers={"Host": "localhost"})
                self.assertEqual(response.status, 403)
                await response.read()
                with self.assertRaises(WSServerHandshakeError):
                    await client.ws_connect(companion.origin + "/terminal", origin="http://localhost")
                async with client.ws_connect(companion.origin + "/terminal", origin=companion.origin) as connection:
                    await connection.send_json({"type": "auth", "token": "invalid"})
                    await connection.receive()
                    self.assertEqual(connection.close_code, 1008)
                self.assertFalse(self.marker.exists())
                async with client.ws_connect(companion.origin + "/terminal", origin=companion.origin) as connection:
                    await connection.send_json({"type": "auth", "token": companion.token})
                    self.check_capabilities(await connection.receive_json())
                    self.assertFalse(self.marker.exists())
                    await connection.send_json({"type": "start", "columns": 80, "rows": 24,
                                                "cell_pixel_size": {"width": 8, "height": 16}})
                    self.assertEqual((await connection.receive_json())["type"], "started")
                    output = bytearray()
                    while b"BRIDGE_CHILD_READY" not in output:
                        message = await connection.receive()
                        self.assertEqual(message.type, server.WSMsgType.BINARY)
                        output.extend(message.data)
                        if b"BRIDGE_CHILD_READY" not in output:
                            await connection.send_json({"type": "ack", "bytes": len(message.data)})
                    child = json.loads(self.marker.read_text())
                    pid = child["pid"]
                    if sys.platform == "linux":
                        self.assertEqual(child["initial_size"], [24, 80, 640, 384])
                    await connection.send_json({"type": "cell_size", "width": 11, "height": 21})
                    await connection.send_json({"type": "resize", "id": "1", "columns": 90, "rows": 30})
                    completed = await connection.receive_json(timeout=10)
                    self.assertEqual(completed["type"], "resized", completed)
                    self.assertEqual(completed["id"], "1")
                    self.assertIsNone(completed["error"])
                    self.assertFalse(completed["superseded"])
                    with observe_child_exit(pid) as exited:
                        await connection.close()
                        await runner.cleanup()
                        self.assertTrue(exited(), "disconnect left the native child alive")
        finally:
            await runner.cleanup()
            listener.close()


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *remaining])
