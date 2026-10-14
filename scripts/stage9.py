#!/usr/bin/env python3
"""Run an isolated, empty Stage-9 single-server walkthrough."""

import getpass
import os
from pathlib import Path
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
ACTORS = (
    ("alice", "Alice"),
    ("bob", "Bob"),
    ("carol", "Carol"),
    ("dave", "Dave"),
)
DOMAIN = "stage9.local"


def clean_wave_environment():
    environment = os.environ.copy()
    for key in list(environment):
        if key.startswith("WAVE_"):
            del environment[key]
    return environment


def free_local_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def make_accounts(server_binary: Path, data: Path):
    environment = clean_wave_environment()
    environment.update(WAVE_SERVER_DATA=str(data), WAVE_HOST=DOMAIN)
    for local, display in ACTORS:
        actor = f"{local}@{DOMAIN}"
        password = getpass.getpass(
            f"Choose a disposable password for {actor} (remember it for the login dialog): "
        )
        if not password:
            raise RuntimeError(f"A non-empty password is required for {actor}.")
        create_environment = environment.copy()
        create_environment["WAVE_ADMIN_PASSWORD"] = password
        try:
            result = subprocess.run(
                [str(server_binary), "create-user", actor, display],
                env=create_environment,
                check=True,
                text=True,
                capture_output=True,
            )
        except subprocess.CalledProcessError as error:
            detail = (error.stdout or "") + (error.stderr or "")
            raise RuntimeError(f"Could not create {actor}: {detail.strip()}") from error
        finally:
            create_environment.pop("WAVE_ADMIN_PASSWORD", None)
            password = ""
        print(result.stdout.strip())


def start_server(binary: Path, data: Path, log_path: Path, port: int):
    environment = clean_wave_environment()
    environment.update(WAVE_SERVER_DATA=str(data), WAVE_HOST=DOMAIN)
    log = log_path.open("a", encoding="utf-8")
    process = subprocess.Popen(
        [str(binary), "listen", str(port)],
        env=environment,
        stdout=log,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    deadline = time.monotonic() + 20
    start_offset = log.tell()
    while time.monotonic() < deadline:
        if process.poll() is not None:
            log.close()
            raise RuntimeError(f"The test server stopped during startup. Read {log_path}.")
        log.flush()
        with log_path.open("r", encoding="utf-8") as reader:
            reader.seek(start_offset)
            output = reader.read()
        if f"listening {port}" in output:
            return process, log
        time.sleep(0.05)
    process.terminate()
    process.wait(timeout=5)
    log.close()
    raise RuntimeError(f"The test server did not become ready. Read {log_path}.")


def stop_server(process, log):
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
    if log:
        log.close()


def main():
    binary_dir = (ROOT / "build-dev" / "bin").resolve()
    server_binary = binary_dir / "wave-server"
    client_binary = binary_dir / "wave"
    if not server_binary.is_file() or not client_binary.is_file():
        raise RuntimeError("Build first with `cmake --preset dev && cmake --build --preset dev -j 10`.")
    if not sys.stdin.isatty():
        raise RuntimeError("Run this script in a terminal so it can securely prompt for disposable account passwords.")

    run_dir = Path(tempfile.mkdtemp(prefix="wave-stage9-"))
    run_dir.chmod(0o700)
    server_data = run_dir / "server"
    client_root = run_dir / "clients"
    client_root.mkdir(mode=0o700)
    server_log_path = run_dir / "server.log"
    print(f"Isolated test data: {run_dir}")
    print("This run starts with four empty accounts and an empty event log.")
    make_accounts(server_binary, server_data)

    port = free_local_port()
    (run_dir / "endpoint.txt").write_text(
        f"ws://127.0.0.1:{port}\n", encoding="utf-8"
    )
    server, server_log = start_server(server_binary, server_data, server_log_path, port)
    clients = []
    client_logs = []
    try:
        print(f"Server endpoint: ws://127.0.0.1:{port}")
        print(f"Conversation host: {DOMAIN}")
        for local, _display in ACTORS:
            root = client_root / local
            environment = clean_wave_environment()
            environment.update(
                XDG_DATA_HOME=str(root / "data"),
                XDG_CONFIG_HOME=str(root / "config"),
                XDG_CACHE_HOME=str(root / "cache"),
            )
            for folder in ("data", "config", "cache"):
                (root / folder).mkdir(parents=True, mode=0o700)
            client_log = (run_dir / f"{local}.log").open("w", encoding="utf-8")
            client_logs.append(client_log)
            clients.append(subprocess.Popen(
                [str(client_binary)], env=environment,
                stdout=client_log, stderr=subprocess.STDOUT,
            ))
        print("Four actual Wave client windows are opening. Each starts with an empty profile catalog.")
        print("In each dialog choose Wave server and enter the matching account, endpoint, host, and password.")
        print("Terminal commands: offline (stop only this server), online (restart it), status, quit.")
        print("Close the client windows when finished; the data remains in the printed test directory.")

        while clients:
            for index in range(len(clients) - 1, -1, -1):
                if clients[index].poll() is not None:
                    name = ACTORS[index][0]
                    print(f"{name} client exited; see {run_dir / (name + '.log')} if needed.")
                    clients.pop(index)
                    client_logs.pop(index).close()
            if not clients:
                break
            ready, _, _ = select.select([sys.stdin], [], [], 0.25)
            if not ready:
                continue
            command = sys.stdin.readline().strip().lower()
            if not command:
                break
            if command == "offline":
                if server and server.poll() is None:
                    stop_server(server, server_log)
                    server = server_log = None
                    print("Test server stopped. Clients remain open and may queue local edits.")
                else:
                    print("The test server is already stopped.")
            elif command == "online":
                if server and server.poll() is None:
                    print("The test server is already running.")
                else:
                    port = free_local_port() if not (run_dir / "endpoint.txt").exists() else port
                    server, server_log = start_server(server_binary, server_data, server_log_path, port)
                    print("Test server restarted on the same endpoint; clients can reconnect.")
            elif command == "status":
                state = "online" if server and server.poll() is None else "offline"
                print(f"Server {state}; {len(clients)} client window(s) remain.")
            elif command == "quit":
                break
            elif command:
                print("Use offline, online, status, or quit.")
    except KeyboardInterrupt:
        print("\nStopping the isolated Stage-9 run.")
    finally:
        for process in clients:
            if process.poll() is None:
                process.terminate()
        for process in clients:
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        for log in client_logs:
            if not log.closed:
                log.close()
        stop_server(server, server_log)
    print(f"Saved isolated test data and logs: {run_dir}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
