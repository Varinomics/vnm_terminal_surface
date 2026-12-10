#!/usr/bin/env python3
"""Check prebuilt ig2g2025 browser-run inputs without starting a workload or server."""

import argparse
import json
import os
from pathlib import Path
import shlex
import sys


BROWSER_ASSETS = (
    "browser_terminal.html",
    "browser_terminal.js",
    "browser_terminal.wasm",
    "qtloader.js",
)


def host_blockers():
    if sys.platform not in ("linux", "win32"):
        return ["This preparation check verifies Linux and Windows native executables."]
    if sys.version_info < (3, 11):
        return ["server.py requires Python 3.11 or newer."]
    try:
        import aiohttp
    except ImportError as error:
        return [f"The server's aiohttp prerequisite is unavailable: {error}"]
    return []


def executable_blockers(path, name):
    if not path.is_file():
        return [f"The prebuilt {name} executable is missing: {path}"]
    blockers = []
    with path.open("rb") as executable:
        signature = executable.read(4)
    if sys.platform == "linux" and signature != b"\x7fELF":
        blockers.append(f"Use the Linux ELF build of {name}: {path}")
    if sys.platform == "win32" and not signature.startswith(b"MZ"):
        blockers.append(f"Use the Windows executable build of {name}: {path}")
    if sys.platform != "win32" and not os.access(path, os.X_OK):
        blockers.append(f"The executable does not have execute permission: {path}")
    return blockers


def prepare(directory, backend, producer, report, port):
    blockers = host_blockers()
    missing_assets = [name for name in BROWSER_ASSETS if not (directory / name).is_file()]
    if missing_assets:
        blockers.append(f"Browser build assets are missing: {', '.join(missing_assets)}")
    blockers.extend(executable_blockers(backend, "browser_terminal_backend"))
    blockers.extend(executable_blockers(producer, "ig2g2025-benchmark"))
    if not report.parent.is_dir():
        blockers.append(f"Create the run's artifact directory before preparation: {report.parent}")
    if report.exists():
        blockers.append(f"Choose a fresh report path to preserve the preceding run: {report}")

    command = [
        sys.executable, str(Path(__file__).with_name("server.py").resolve()),
        "--directory", str(directory), "--backend", str(backend),
        "--cwd", str(producer.parent), "--port", str(port),
        "--", str(producer), "--benchmark-sixel", "--wait-start", "--report", str(report),
    ]
    command_shell = "PowerShell" if sys.platform == "win32" else "POSIX shell"
    command_text = ("& " + " ".join("'" + part.replace("'", "''") + "'" for part in command)
                    if sys.platform == "win32" else shlex.join(command))
    return {
        "workload": "ig2g2025-benchmark (source-built shortened Impulse GERP 2025)",
        "preparation": "blocked" if blockers else "checked",
        "benchmark_result": "not_run",
        "blockers": blockers,
        "not_checked": [
            "Native helper, ConPTY deployment and producer Qt/OpenGL runtime or binary provenance.",
            "Native process launch, workload output and terminal transport behavior.",
            "Browser capabilities, terminal geometry, rendered frames and performance.",
        ],
        "producer_executable": str(producer),
        "backend_executable": str(backend),
        "producer_report": str(report),
        "browser_build_directory": str(directory),
        "topology": "loopback",
        "server_argv": command if not blockers else None,
        "server_command_shell": command_shell,
        "server_command": command_text if not blockers else None,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", required=True, type=Path, help="directory of a completed browser build")
    parser.add_argument("--backend", required=True, type=Path, help="prebuilt native browser_terminal_backend executable")
    parser.add_argument("--producer", required=True, type=Path, help="prebuilt native ig2g2025-benchmark executable")
    parser.add_argument("--report", required=True, type=Path, help="fresh producer JSON path in an existing directory")
    parser.add_argument("--port", type=int, default=8765, help="loopback HTTP and WebSocket port")
    arguments = parser.parse_args()
    if not 1 <= arguments.port <= 65535:
        parser.error("--port must be between 1 and 65535")
    try:
        preparation = prepare(
            arguments.directory.resolve(), arguments.backend.resolve(), arguments.producer.resolve(),
            arguments.report.resolve(), arguments.port,
        )
    except OSError as error:
        parser.error(str(error))
    print(json.dumps(preparation, indent=2))
    return 1 if preparation["blockers"] else 0


if __name__ == "__main__":
    sys.exit(main())
