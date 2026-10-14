#!/usr/bin/env python3
"""Exercise secure single-provider writes from separate client processes."""

import argparse
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
DOMAIN = "pilot.invalid"
BODY = "secure service persistence proof"


def clean_wave_environment():
    result = os.environ.copy()
    for key in tuple(result):
        if key.startswith("WAVE_"):
            result.pop(key)
    return result


def run(command, *, env, label):
    completed = subprocess.run(command, env=env, text=True, capture_output=True, timeout=40)
    if completed.returncode:
        diagnostic = (completed.stdout + completed.stderr).strip()
        raise RuntimeError(f"{label} failed ({completed.returncode}): {diagnostic}")
    return completed.stdout.strip()


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def make_test_certificate(root):
    certificate = root / "test-ca-and-server.pem"
    private_key = root / "test-server-key.pem"
    completed = subprocess.run(
        [
            "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-keyout", str(private_key), "-out", str(certificate), "-days", "1",
            "-subj", "/CN=Wave T-1101 disposable test CA",
            "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
            "-addext", "basicConstraints=critical,CA:TRUE",
        ],
        text=True,
        capture_output=True,
        timeout=20,
    )
    if completed.returncode:
        raise RuntimeError(f"could not make disposable TLS certificate: {completed.stderr.strip()}")
    private_key.chmod(0o600)
    certificate.chmod(0o600)
    return certificate, private_key


def start_server(binary, data, certificate, private_key, log_path, requested_port):
    env = clean_wave_environment()
    env.update(
        WAVE_SERVER_DATA=str(data),
        WAVE_HOST=DOMAIN,
        WAVE_CLIENT_BIND_ADDRESS="127.0.0.1",
        WAVE_CLIENT_TLS_CERT=str(certificate),
        WAVE_CLIENT_TLS_KEY=str(private_key),
    )
    log_path.touch(mode=0o600, exist_ok=True)
    offset = log_path.stat().st_size
    log = log_path.open("ab", buffering=0)
    process = subprocess.Popen(
        [str(binary), "serve", str(requested_port)],
        env=env,
        stdout=log,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        if process.poll() is not None:
            log.close()
            raise RuntimeError(f"secure server exited during startup:\n{read_new_log(log_path, offset)}")
        content = read_new_log(log_path, offset)
        match = re.search(r"^listening (\d+)$", content, flags=re.MULTILINE)
        if match:
            port = int(match.group(1))
            if port <= 0:
                process.terminate()
                process.wait(timeout=5)
                log.close()
                raise RuntimeError("server reported an invalid TLS listener port")
            return process, log, port
        time.sleep(0.05)
    process.terminate()
    process.wait(timeout=5)
    log.close()
    raise RuntimeError(f"secure server startup timed out:\n{read_new_log(log_path, offset)}")


def read_new_log(path, offset):
    with path.open("rb") as source:
        source.seek(offset)
        return source.read().decode("utf-8", errors="replace")


def stop_server(process, log):
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=8)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)
    if log:
        log.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default="build-dev", help="configured Wave build directory")
    parser.add_argument("--server-binary", type=Path, help="installed wave-server path (defaults to build-dir)")
    parser.add_argument("--client-binary", type=Path, help="separate t1101-client path (defaults to build-dir)")
    parser.add_argument("--keep", action="store_true", help="retain disposable databases, keys and logs on success")
    options = parser.parse_args()

    binary_dir = (ROOT / options.build_dir / "bin").resolve()
    server_binary = (options.server_binary or (binary_dir / "wave-server")).resolve()
    client_binary = (options.client_binary or (binary_dir / "t1101-client")).resolve()
    if not server_binary.is_file() or not client_binary.is_file():
        raise RuntimeError(f"build wave-server and t1101-client first in {binary_dir}")

    run_root = Path(tempfile.mkdtemp(prefix="wave-t1101-smoke-"))
    run_root.chmod(0o700)
    server_data = run_root / "server-state"
    server_data.mkdir(mode=0o700)
    certificate, private_key = make_test_certificate(run_root)
    server_log = run_root / "server.log"
    actors = (
        ("alice", f"alice@{DOMAIN}", "Alice"),
        ("bob", f"bob@{DOMAIN}", "Bob"),
    )
    passwords = {address: secrets.token_urlsafe(24) for _, address, _ in actors}
    base_env = clean_wave_environment()
    base_env.update(WAVE_SERVER_DATA=str(server_data), WAVE_HOST=DOMAIN)
    process = server_log_handle = None
    try:
        for _, address, display in actors:
            env = base_env.copy()
            env["WAVE_ADMIN_PASSWORD"] = passwords[address]
            run([str(server_binary), "create-user", address, display], env=env,
                label=f"provisioning {address}")
            env.pop("WAVE_ADMIN_PASSWORD", None)

        process, server_log_handle, port = start_server(
            server_binary, server_data, certificate, private_key, server_log, 0
        )
        endpoint = f"wss://127.0.0.1:{port}"
        create_env = clean_wave_environment()
        create_env["WAVE_PASSWORD"] = passwords[actors[0][1]]
        created = run(
            [str(client_binary), "create", endpoint, actors[0][1], DOMAIN,
             actors[1][1], str(certificate)],
            env=create_env,
            label="separate Alice WSS create/write process",
        )
        match = re.fullmatch(r"created ([a-z0-9]{32}@pilot\.invalid) frontier 3", created)
        if not match:
            raise RuntimeError(f"client returned an unexpected creation result: {created}")
        conversation = match.group(1)
        stop_server(process, server_log_handle)
        process = server_log_handle = None

        process, server_log_handle, restarted_port = start_server(
            server_binary, server_data, certificate, private_key, server_log, port
        )
        if restarted_port != port:
            raise RuntimeError(f"service restart changed endpoint port from {port} to {restarted_port}")

        verify_outputs = []
        for _, address, _ in actors:
            env = clean_wave_environment()
            env["WAVE_PASSWORD"] = passwords[address]
            verified = run(
                [str(client_binary), "verify", endpoint, address, conversation, "3", str(certificate)],
                env=env,
                label=f"separate {address} WSS history verification process",
            )
            expected = f"verified {conversation} frontier 3 actor {address}"
            if verified != expected:
                raise RuntimeError(f"unexpected verification result for {address}: {verified}")
            verify_outputs.append(verified)

        stop_server(process, server_log_handle)
        process = server_log_handle = None
        status_env = base_env.copy()
        status = run([str(server_binary), "status"], env=status_env, label="post-restart canonical log status")
        if conversation not in status or "committed seq 3" not in status:
            raise RuntimeError(f"canonical server log did not retain the expected id/frontier:\n{status}")

        print("PASS: two accounts provisioned without password arguments")
        print(f"PASS: separate Wave client process created {conversation} over verified WSS")
        print("PASS: service restarted on the same endpoint and state path")
        for line in verify_outputs:
            print(f"PASS: {line}")
        print("PASS: canonical server log retains the same conversation at frontier 3")
        if options.keep:
            print(f"Disposable evidence retained at {run_root}")
        else:
            shutil.rmtree(run_root)
        return 0
    except Exception:
        stop_server(process, server_log_handle)
        print(f"Failure evidence retained at {run_root}", file=sys.stderr)
        raise


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
