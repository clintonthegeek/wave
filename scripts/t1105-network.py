#!/usr/bin/env python3
"""Run an authenticated multi-session WSS capacity probe against disposable local state."""

import argparse
import json
import os
from pathlib import Path
import platform
import re
import secrets
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
DOMAIN = "capacity.invalid"


def cpu_model():
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return "unavailable"


def total_memory_kib():
    try:
        for line in Path("/proc/meminfo").read_text().splitlines():
            if line.startswith("MemTotal:"):
                return int(line.split()[1])
    except (OSError, ValueError):
        pass
    return -1


def process_peak_rss_kib(pid):
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("VmHWM:"):
                return int(line.split()[1])
    except (OSError, ValueError):
        pass
    return -1


def clean_wave_environment():
    env = os.environ.copy()
    for key in tuple(env):
        if key.startswith("WAVE_"):
            env.pop(key)
    return env


def run(command, *, env, label, timeout=40):
    result = subprocess.run(command, env=env, text=True, capture_output=True, timeout=timeout)
    if result.returncode:
        detail = (result.stdout + result.stderr).strip()
        raise RuntimeError(f"{label} failed ({result.returncode}): {detail}")
    return result.stdout.strip()


def make_certificate(root):
    cert = root / "test-ca-and-server.pem"
    key = root / "test-server-key.pem"
    result = subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
         "-keyout", str(key), "-out", str(cert), "-days", "1",
         "-subj", "/CN=Wave T-1105 disposable test CA",
         "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
         "-addext", "basicConstraints=critical,CA:TRUE"],
        text=True, capture_output=True, timeout=30,
    )
    if result.returncode:
        raise RuntimeError(f"could not create disposable test certificate: {result.stderr.strip()}")
    key.chmod(0o600)
    cert.chmod(0o600)
    return cert, key


def available_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def start_server(binary, data_dir, cert, key, log_path):
    env = clean_wave_environment()
    env.update(WAVE_SERVER_DATA=str(data_dir), WAVE_HOST=DOMAIN,
               WAVE_CLIENT_BIND_ADDRESS="127.0.0.1",
               WAVE_CLIENT_TLS_CERT=str(cert), WAVE_CLIENT_TLS_KEY=str(key))
    log_path.touch(mode=0o600)
    output = log_path.open("ab", buffering=0)
    requested_port = available_port()
    process = subprocess.Popen([str(binary), "serve", str(requested_port)], env=env,
                               stdout=output, stderr=subprocess.STDOUT,
                               start_new_session=True)
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        if process.poll() is not None:
            output.close()
            raise RuntimeError(f"test service exited during startup; inspect {log_path}")
        content = ""
        try:
            with log_path.open("rb") as reader:
                content = reader.read().decode("utf-8", errors="replace")
        except OSError:
            pass
        match = re.search(r"^listening (\d+)$", content, re.MULTILINE)
        if match:
            return process, output, int(match.group(1))
        time.sleep(0.05)
    process.terminate()
    process.wait(timeout=5)
    output.close()
    raise RuntimeError(f"test service startup timed out; inspect {log_path}")


def stop_server(process, output):
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=8)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)
    if output:
        output.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default="build-dev")
    parser.add_argument("--server-binary", type=Path)
    parser.add_argument("--client-binary", type=Path)
    parser.add_argument("--work-dir", type=Path,
                        help="parent directory for a private disposable run tree")
    parser.add_argument("--conversations", type=int, default=2)
    parser.add_argument("--users", type=int, default=2,
                        help="authenticated users and participants per conversation (2-25)")
    parser.add_argument("--events", type=int, default=20)
    parser.add_argument("--body-bytes", type=int, default=128)
    parser.add_argument("--attachments", type=int, default=2)
    parser.add_argument("--attachment-bytes", type=int, default=1024 * 1024)
    parser.add_argument("--keep", action="store_true", help="retain the service data, CA and log")
    options = parser.parse_args()

    if not (2 <= options.users <= 25 and 1 <= options.conversations <= 1000 and 1 <= options.events <= 1000
            and 1 <= options.body_bytes <= 1024 * 1024 and 0 <= options.attachments <= 1000
            and 0 <= options.attachment_bytes <= 10 * 1024 * 1024
            and (options.attachments == 0 or options.attachment_bytes > 0)
            and options.conversations * (options.events + options.users) <= 1_050_000
            and options.attachments * options.attachment_bytes <= 10 * 1024 * 1024 * 1024):
        raise RuntimeError("requested synthetic workload exceeds the bounded probe limits")

    build_dir = (ROOT / options.build_dir / "bin").resolve()
    server = (options.server_binary or build_dir / "wave-server").resolve()
    client = (options.client_binary or build_dir / "t1105-network").resolve()
    if not server.is_file() or not client.is_file():
        raise RuntimeError("build wave-server and t1105-network first")

    parent = options.work_dir.resolve() if options.work_dir else build_dir
    parent.mkdir(parents=True, exist_ok=True)
    generated_events = (options.conversations * (options.users + options.events)
                        + options.attachments + 40)
    estimated = (options.conversations * options.events * options.body_bytes
                 + generated_events * 8192
                 + options.attachments * options.attachment_bytes + 256 * 1024 * 1024)
    available = shutil.disk_usage(parent).free
    if available < estimated:
        raise RuntimeError(f"estimated workload plus 256 MiB reserve needs {estimated} bytes; "
                           f"only {available} bytes are available")

    run_root = Path(tempfile.mkdtemp(prefix="wave-t1105-network-", dir=parent))
    run_root.chmod(0o700)
    data_dir = run_root / "server-state"
    data_dir.mkdir(mode=0o700)
    log_path = run_root / "server.log"
    cert, key = make_certificate(run_root)
    owner = f"alice@{DOMAIN}"
    peer = f"bob@{DOMAIN}"
    clients = [(owner, "Alice", secrets.token_urlsafe(24)),
               (peer, "Bob", secrets.token_urlsafe(24))]
    for index in range(2, options.users):
        clients.append((f"user-{index + 1}@{DOMAIN}", f"Load Tester {index + 1}",
                        secrets.token_urlsafe(24)))
    base_env = clean_wave_environment()
    base_env.update(WAVE_SERVER_DATA=str(data_dir), WAVE_HOST=DOMAIN)
    process = output = None
    try:
        for address, name, password in clients:
            env = base_env.copy()
            env["WAVE_ADMIN_PASSWORD"] = password
            run([str(server), "create-user", address, name], env=env,
                label=f"provisioning synthetic account {name}")

        process, output, port = start_server(server, data_dir, cert, key, log_path)
        env = clean_wave_environment()
        env["WAVE_CAPACITY_CLIENT_CREDENTIALS"] = json.dumps(
            [{"actor": address, "password": password} for address, _, password in clients])
        result = run([str(client), f"wss://127.0.0.1:{port}", owner, peer, DOMAIN,
                      str(options.users), str(options.conversations), str(options.events), str(options.body_bytes),
                      str(options.attachments), str(options.attachment_bytes), str(cert)],
                     env=env, label="authenticated multi-session capacity workload", timeout=6 * 60 * 60)
        report = json.loads(result)
        server_peak_rss = process_peak_rss_kib(process.pid)
        stop_server(process, output)
        process = output = None

        db = sqlite3.connect(f"file:{data_dir / 'wave.db'}?mode=ro", uri=True)
        try:
            committed = db.execute("SELECT COUNT(*) FROM event").fetchone()[0]
        finally:
            db.close()
        expected = (options.conversations * (options.users + options.events)
                    + options.attachments + 40)
        if committed != expected:
            raise RuntimeError(f"canonical server event count {committed} did not match expected {expected}")
        report["server"] = {
            "build_identity": json.loads(run([str(server), "version"], env=clean_wave_environment(),
                                              label="reading provider build identity")),
            "peak_rss_kib": server_peak_rss,
            "canonical_event_count_after_live_samples": committed,
            "data_bytes_after_run": sum(p.stat().st_size for p in data_dir.rglob("*") if p.is_file()),
        }
        disk = shutil.disk_usage(parent)
        report["environment"] = {
            "os": platform.platform(),
            "cpu_model": cpu_model(),
            "total_memory_kib": total_memory_kib(),
            "filesystem_total_bytes": disk.total,
            "filesystem_available_bytes_after_run": disk.free,
        }
        report["run_data"] = "retained after successful run" if options.keep else "removed at exit"
        print(json.dumps(report, indent=2, sort_keys=True))
        if options.keep:
            print(f"Evidence retained at {run_root}", file=sys.stderr)
        else:
            shutil.rmtree(run_root)
        return 0
    except BaseException:
        # KeyboardInterrupt (for example, Ctrl-C during a long synthetic run)
        # must stop the disposable provider too.  Keep the partial run tree so
        # the committed-event frontier and service log remain inspectable.
        stop_server(process, output)
        print(f"Interrupted or failed run evidence retained at {run_root}", file=sys.stderr)
        raise


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
