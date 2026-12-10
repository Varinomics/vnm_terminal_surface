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
    if sys.platform != "linux":
        return ["Run preparation and server.py in Linux, including a compatible WSL environment."]
    if sys.version_info < (3, 11):
        return ["server.py requires Python 3.11 or newer."]
    try:
        # Reuse the server's capability probe so preparation follows its host contract.
        import server

        server.require_process_group_signals()
    except (ImportError, AttributeError, OSError) as error:
        return [f"The server's Python or retained process-group prerequisite is unavailable: {error}"]
    return []


def prepare(directory, producer, report, port):
    blockers = host_blockers()
    missing_assets = [name for name in BROWSER_ASSETS if not (directory / name).is_file()]
    if missing_assets:
        blockers.append(f"Browser build assets are missing: {', '.join(missing_assets)}")
    if not producer.is_file():
        blockers.append(f"The prebuilt ig2g2025-benchmark executable is missing: {producer}")
    else:
        with producer.open("rb") as executable:
            if executable.read(4) != b"\x7fELF":
                blockers.append("Use the Linux ELF build of the source-built ig2g2025-benchmark workload.")
        if not os.access(producer, os.X_OK):
            blockers.append(f"The workload does not have execute permission: {producer}")
    if not report.parent.is_dir():
        blockers.append(f"Create the run's artifact directory before preparation: {report.parent}")
    if report.exists():
        blockers.append(f"Choose a fresh report path to preserve the preceding run: {report}")

    command = [
        sys.executable, str(Path(__file__).with_name("server.py").resolve()),
        "--directory", str(directory), "--cwd", str(producer.parent), "--port", str(port),
        "--", str(producer), "--benchmark-sixel", "--wait-start", "--report", str(report),
    ]
    return {
        "workload": "ig2g2025-benchmark (source-built shortened Impulse GERP 2025)",
        "preparation": "blocked" if blockers else "checked",
        "benchmark_result": "not_run",
        "blockers": blockers,
        "not_checked": [
            "Producer Qt/OpenGL runtime, binary provenance and workload output.",
            "Browser capabilities, terminal geometry, rendered frames and performance.",
        ],
        "producer_executable": str(producer),
        "producer_report": str(report),
        "browser_build_directory": str(directory),
        "topology": "loopback",
        "server_argv": command if not blockers else None,
        "server_command": shlex.join(command) if not blockers else None,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", required=True, type=Path, help="directory of a completed browser build")
    parser.add_argument("--producer", required=True, type=Path, help="prebuilt Linux ig2g2025-benchmark executable")
    parser.add_argument("--report", required=True, type=Path, help="fresh producer JSON path in an existing directory")
    parser.add_argument("--port", type=int, default=8765, help="loopback HTTP and WebSocket port")
    arguments = parser.parse_args()
    if not 1 <= arguments.port <= 65535:
        parser.error("--port must be between 1 and 65535")
    try:
        preparation = prepare(
            arguments.directory.resolve(), arguments.producer.resolve(),
            arguments.report.resolve(), arguments.port,
        )
    except OSError as error:
        parser.error(str(error))
    print(json.dumps(preparation, indent=2))
    return 1 if preparation["blockers"] else 0


if __name__ == "__main__":
    sys.exit(main())
