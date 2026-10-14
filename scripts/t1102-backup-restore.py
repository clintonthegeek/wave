#!/usr/bin/env python3
"""Prove a stopped whole-tree provider backup restores usable Wave history."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
DOMAIN = "pilot.invalid"
ATTACHMENT = b"t1102 immutable attachment payload\0with binary"


def clean_wave_environment():
    result = os.environ.copy()
    for key in tuple(result):
        if key.startswith("WAVE_"):
            result.pop(key)
    return result


def run(command, *, env, label):
    completed = subprocess.run(command, env=env, text=True, capture_output=True, timeout=50)
    if completed.returncode:
        diagnostic = (completed.stdout + completed.stderr).strip()
        raise RuntimeError(f"{label} failed ({completed.returncode}): {diagnostic}")
    return completed.stdout.strip()


def free_port(excluded=()):
    while True:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        if port not in excluded:
            return port


def create_test_certificate(root):
    certificate = root / "test-ca-and-server.pem"
    private_key = root / "test-server-key.pem"
    result = subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
         "-keyout", str(private_key), "-out", str(certificate), "-days", "1",
         "-subj", "/CN=Wave T-1102 disposable test CA",
         "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
         "-addext", "basicConstraints=critical,CA:TRUE"],
        text=True, capture_output=True, timeout=30,
    )
    if result.returncode:
        raise RuntimeError(f"could not make test TLS identity: {result.stderr.strip()}")
    certificate.chmod(0o600)
    private_key.chmod(0o600)
    return certificate, private_key


def new_server(binary, data, certificate, private_key, log_path, requested_port):
    env = clean_wave_environment()
    env.update(WAVE_SERVER_DATA=str(data), WAVE_HOST=DOMAIN,
               WAVE_CLIENT_BIND_ADDRESS="127.0.0.1",
               WAVE_CLIENT_TLS_CERT=str(certificate), WAVE_CLIENT_TLS_KEY=str(private_key))
    log_path.touch(mode=0o600, exist_ok=True)
    offset = log_path.stat().st_size
    log = log_path.open("ab", buffering=0)
    process = subprocess.Popen([str(binary), "serve", str(requested_port)], env=env,
                               stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        if process.poll() is not None:
            log.close()
            raise RuntimeError(f"server exited during startup:\n{read_log(log_path, offset)}")
        content = read_log(log_path, offset)
        for line in content.splitlines():
            if line.startswith("listening "):
                port = int(line.split()[1])
                if port <= 0 or (requested_port and port != requested_port):
                    raise RuntimeError(f"service started on unexpected port {port}")
                return process, log, port
        time.sleep(0.05)
    stop_server(process, log)
    raise RuntimeError(f"server startup timed out:\n{read_log(log_path, offset)}")


def read_log(path, offset):
    with path.open("rb") as source:
        source.seek(offset)
        return source.read().decode("utf-8", errors="replace")


def stop_server(process, log):
    if process and process.poll() is None:
        os.killpg(process.pid, signal.SIGINT)
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=5)
    if log:
        log.close()
    if process and process.poll() is None:
        raise RuntimeError("server did not exit; refusing to archive a live state tree")


def sqlite_rows(database, query, parameters=()):
    uri = f"file:{database}?mode=ro"
    with sqlite3.connect(uri, uri=True, timeout=5) as connection:
        result = connection.execute(query, parameters).fetchall()
    return [[value.hex() if isinstance(value, bytes) else value for value in row] for row in result]


def check_db_integrity(database):
    with sqlite3.connect(f"file:{database}?mode=ro", uri=True, timeout=5) as connection:
        result = connection.execute("PRAGMA integrity_check").fetchone()[0]
    if result != "ok":
        raise RuntimeError(f"SQLite integrity check failed for {database}: {result}")


def schema_versions(data):
    databases = {
        "wave.db": data / "wave.db",
        "server.db": data / "server.db",
        "document-producers/local.db": data / "document-producers" / "local.db",
    }
    result = {}
    for name, database in databases.items():
        with sqlite3.connect(f"file:{database}?mode=ro", uri=True, timeout=5) as connection:
            result[name] = connection.execute("PRAGMA user_version").fetchone()[0]
    return result


def snapshot_state(data, manifest, actors, *, allow_continuation=False):
    wave_db = data / "wave.db"
    server_db = data / "server.db"
    producer_db = data / "document-producers" / "local.db"
    for database in (wave_db, server_db, producer_db):
        if not database.is_file():
            raise RuntimeError(f"required provider state is missing: {database}")
        check_db_integrity(database)

    root = manifest["root"]
    child = manifest["child"]
    root_events = sqlite_rows(wave_db,
        "SELECT seq,event_id,actor,type,payload,prev_hash,history_hash,origin_host "
        "FROM event WHERE conversation_id=? ORDER BY seq", (root,))
    child_events = sqlite_rows(wave_db,
        "SELECT seq,event_id,actor,type,payload,prev_hash,history_hash,origin_host "
        "FROM event WHERE conversation_id=? ORDER BY seq", (child,))
    expected_root_count = manifest["rootSeq"] + (1 if allow_continuation else 0)
    if len(root_events) != expected_root_count or len(child_events) != manifest["childSeq"]:
        raise RuntimeError("canonical event count differs from the process-client manifest")
    if (not allow_continuation and root_events[-1][6] != manifest["rootHash"]) \
            or child_events[-1][6] != manifest["childHash"]:
        raise RuntimeError("canonical event hash differs from the process-client manifest")

    receipt = sqlite_rows(wave_db,
        "SELECT actor,batch_id,first_seq,last_seq,outcome,conversation_id,content_hash,results "
        "FROM applied_batch WHERE actor=? AND batch_id=?",
        (actors[0], manifest["receiptBatch"]))
    if len(receipt) != 1 or receipt[0][4] != "applied" or receipt[0][5] != root \
            or receipt[0][3] != manifest["receiptSeq"]:
        raise RuntimeError("accepted duplicate receipt is absent or inconsistent")

    root_members = sqlite_rows(wave_db,
        "SELECT actor,role,left_seq FROM participant WHERE conversation_id=? ORDER BY actor", (root,))
    child_members = sqlite_rows(wave_db,
        "SELECT actor,role,left_seq FROM participant WHERE conversation_id=? ORDER BY actor", (child,))
    if {row[0] for row in root_members if row[2] is None} != set(actors):
        raise RuntimeError("root participant set differs from the fixture")
    if {row[0] for row in child_members if row[2] is None} != {actors[0], actors[1]}:
        raise RuntimeError("private child participant set differs from its invitees")

    users = sqlite_rows(server_db, "SELECT address,display_name,password_hash,created_at,disabled FROM user ORDER BY address")
    if {row[0] for row in users} != set(actors):
        raise RuntimeError("provider credentials do not contain exactly the fixture accounts")
    producer_rows = sqlite_rows(producer_db,
        "SELECT conversation_id,block_id,primitive,document_epoch,actor_id,next_counter "
        "FROM document_producer ORDER BY conversation_id,block_id,primitive,document_epoch")
    local_history = sqlite_rows(producer_db,
        "SELECT conversation_id,block_id,primitive,document_epoch,snapshot "
        "FROM document_local_history ORDER BY conversation_id,block_id,primitive,document_epoch")
    wave_producers = sqlite_rows(wave_db,
        "SELECT actor_id,source,principal,conversation_id,block_id,document_epoch,last_counter "
        "FROM document_producer ORDER BY actor_id")

    digest = manifest["attachmentDigest"].removeprefix("sha256:")
    blob = data / "attachments" / "sha256" / digest
    if not blob.is_file() or blob.read_bytes() != ATTACHMENT:
        raise RuntimeError("referenced attachment bytes are missing or changed")

    return {
        "root_events": root_events,
        "child_events": child_events,
        "receipt": receipt,
        "root_members": root_members,
        "child_members": child_members,
        "users": users,
        "local_producers": producer_rows,
        "local_history": local_history,
        "wave_producers": wave_producers,
        "attachment_sha256": hashlib.sha256(blob.read_bytes()).hexdigest(),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default="build-dev", help="Wave build directory")
    parser.add_argument("--server-binary", type=Path, help="packaged wave-server path")
    parser.add_argument("--restore-server-binary", type=Path,
                        help="candidate wave-server used on the restored copy (defaults to --server-binary)")
    parser.add_argument("--recovery-server-binary", type=Path,
                        help="baseline wave-server used to verify recovery from the original archive")
    parser.add_argument("--source-build-id", default="unspecified",
                        help="exact build identity of the binary creating the baseline fixture")
    parser.add_argument("--client-binary", type=Path, help="t1102-client path")
    parser.add_argument("--keep", action="store_true", help="retain disposable state and test keys")
    options = parser.parse_args()
    bin_dir = (ROOT / options.build_dir / "bin").resolve()
    server = (options.server_binary or bin_dir / "wave-server").resolve()
    restore_server = (options.restore_server_binary or server).resolve()
    recovery_server = (options.recovery_server_binary or server).resolve()
    client = (options.client_binary or bin_dir / "t1102-client").resolve()
    if not all(binary.is_file() for binary in (server, restore_server, recovery_server, client)):
        raise RuntimeError("build wave-server and t1102-client before running the restore gate")
    candidate_result = subprocess.run([str(restore_server), "version"],
                                      env=clean_wave_environment(), text=True,
                                      capture_output=True, timeout=10)
    try:
        candidate_info = json.loads(candidate_result.stdout) if candidate_result.returncode == 0 else None
    except json.JSONDecodeError:
        candidate_info = None
    if candidate_info is None:
        if options.restore_server_binary is not None:
            raise RuntimeError("explicit candidate provider did not expose machine-readable build identity")
        candidate_info = {"build_id": "unreported by this legacy binary"}

    run_root = Path(tempfile.mkdtemp(prefix="wave-t1102-restore-"))
    run_root.chmod(0o700)
    source = run_root / "source" / "server"
    source.mkdir(parents=True, mode=0o700)
    restored_parent = run_root / "restored"
    restored_parent.mkdir(mode=0o700)
    recovered_parent = run_root / "recovered"
    recovered_parent.mkdir(mode=0o700)
    certificate, private_key = create_test_certificate(run_root)
    server_log = run_root / "server.log"
    actors = [f"alice@{DOMAIN}", f"bob@{DOMAIN}", f"carol@{DOMAIN}"]
    passwords = {actor: secrets.token_urlsafe(32) for actor in actors}
    base_env = clean_wave_environment()
    base_env.update(WAVE_SERVER_DATA=str(source), WAVE_HOST=DOMAIN)
    original_process = restored_process = recovered_process = None
    original_log = restored_log = recovered_log = None
    try:
        for address, display in zip(actors, ("Alice", "Bob", "Carol")):
            env = base_env.copy()
            env["WAVE_ADMIN_PASSWORD"] = passwords[address]
            run([str(server), "create-user", address, display], env=env,
                label=f"provisioning {address}")

        original_process, original_log, original_port = new_server(
            server, source, certificate, private_key, server_log, 0)
        endpoint = f"wss://127.0.0.1:{original_port}"
        alice_env = clean_wave_environment()
        alice_env["WAVE_PASSWORD"] = passwords[actors[0]]
        fixture_text = run([str(client), "seed", endpoint, actors[0], actors[1], actors[2],
                            DOMAIN, str(certificate)], env=alice_env, label="seeding WSS backup fixture")
        manifest = json.loads(fixture_text)
        baseline = snapshot_state(source, manifest, actors)
        fixture_record = {
            **manifest,
            "source_provider_build_id": options.source_build_id,
            "candidate_provider_build": candidate_info,
            "schema_versions": schema_versions(source),
        }
        fixture_manifest = run_root / "fixture-manifest.json"
        fixture_manifest.write_text(json.dumps(fixture_record, sort_keys=True, indent=2) + "\n")
        fixture_manifest.chmod(0o600)
        print(f"PASS: fixture accepted root {manifest['root']} at {manifest['rootSeq']} and private child "
              f"{manifest['child']} at {manifest['childSeq']}")
        print("PASS: canonical hashes, user credentials, participant ACLs, receipt, producer tables and attachment verified")

        stop_server(original_process, original_log)
        original_process = original_log = None
        if any(Path(str(path) + suffix).exists()
               for path in (source / "wave.db", source / "server.db", source / "document-producers" / "local.db")
               for suffix in ("-wal", "-shm")):
            # A stopped WAL database may retain sidecars; the complete tree archive below includes them.
            print("NOTE: stopped SQLite WAL sidecars are present and will be archived with the databases")

        archive = run_root / "provider-state.tar"
        with archive.open("wb") as output:
            subprocess.run(["tar", "--numeric-owner", "--acls", "--xattrs", "-cpf", "-",
                            "-C", str(source.parent), source.name], check=True, stdout=output)
        archive.chmod(0o600)
        archive_hash = hashlib.sha256(archive.read_bytes()).hexdigest()
        (run_root / "provider-state.tar.sha256").write_text(f"{archive_hash}  {archive.name}\n")
        (run_root / "provider-state.tar.sha256").chmod(0o600)
        subprocess.run(["tar", "--numeric-owner", "--same-owner", "--acls", "--xattrs",
                        "-xpf", str(archive), "-C", str(restored_parent)], check=True)
        restored = restored_parent / "server"
        if hashlib.sha256(archive.read_bytes()).hexdigest() != archive_hash:
            raise RuntimeError("provider archive checksum changed")
        restored_snapshot = snapshot_state(restored, manifest, actors)
        if restored_snapshot != baseline:
            raise RuntimeError("restored logical SQLite/blob state differs before service startup")
        print("PASS: stopped whole-tree archive checksum and isolated pre-start restore match exact state")

        restored_port = free_port({original_port})
        restored_process, restored_log, observed_port = new_server(
            restore_server, restored, certificate, private_key, server_log, restored_port)
        if observed_port == original_port:
            raise RuntimeError("restored provider reused the original listener port")
        restore_endpoint = f"wss://127.0.0.1:{observed_port}"
        manifest_args = [manifest["root"], manifest["child"], str(manifest["rootSeq"]),
                         manifest["rootHash"], str(manifest["childSeq"]), manifest["childHash"],
                         manifest["attachmentDigest"]]

        for actor, receipt_batch in ((actors[1], "-"), (actors[0], manifest["receiptBatch"])):
            env = clean_wave_environment()
            env["WAVE_PASSWORD"] = passwords[actor]
            output = run([str(client), "verify", restore_endpoint, actor, *manifest_args,
                          receipt_batch, manifest["rootBlock"], str(certificate)], env=env,
                         label=f"restored {actor} history/attachment check")
            if not output.startswith("PASS: restored root/child hashes"):
                raise RuntimeError(f"restored client returned unexpected result: {output}")

        carol_env = clean_wave_environment()
        carol_env["WAVE_PASSWORD"] = passwords[actors[2]]
        outsider = run([str(client), "outsider", restore_endpoint, actors[2],
                        manifest["child"], str(certificate)], env=carol_env,
                       label="restored parent-only private access check")
        if not outsider.startswith("PASS:"):
            raise RuntimeError(f"private child ACL check failed: {outsider}")
        print("PASS: Alice retried the exact retained receipt; Bob reconnected; Carol received no child content")

        stop_server(restored_process, restored_log)
        restored_process = restored_log = None
        after = snapshot_state(restored, manifest, actors, allow_continuation=True)
        if len(after["root_events"]) != len(baseline["root_events"]) + 1 \
                or after["root_events"][:-1] != baseline["root_events"]:
            raise RuntimeError("restored producer continuation did not append exactly one event after the retained history")
        continuation = after["root_events"][-1]
        if continuation[3] != "block.replace_body" \
                or json.loads(continuation[4]).get("body") != "restored producer continuation":
            raise RuntimeError("new restored producer event is not the requested continuation edit")
        for key in ("child_events", "receipt", "local_history"):
            if after[key] != baseline[key]:
                raise RuntimeError(f"restored reconnect/retry changed canonical {key}")
        if len(after["local_producers"]) != len(baseline["local_producers"]):
            raise RuntimeError("restored update changed producer stream identity")
        for before, current in zip(baseline["local_producers"], after["local_producers"]):
            if before[:5] != current[:5] or int(current[5], 16) <= int(before[5], 16):
                raise RuntimeError("restored producer counter did not advance monotonically on the same stream")
        if len(after["wave_producers"]) != len(baseline["wave_producers"]):
            raise RuntimeError("canonical producer claim count changed unexpectedly")
        for before, current in zip(baseline["wave_producers"], after["wave_producers"]):
            if before[:6] != current[:6] or int(current[6], 16) <= int(before[6], 16):
                raise RuntimeError("canonical producer claim did not advance on its existing identity")
        if after["attachment_sha256"] != baseline["attachment_sha256"]:
            raise RuntimeError("restored reconnect changed attachment bytes")
        if after["root_events"][-1][0] != manifest["rootSeq"] + 1:
            raise RuntimeError("restored producer continuation did not use exactly the next sequence")
        print("PASS: exact duplicate retry added no event; the next restored text update advanced the existing producer counter")
        print(f"PASS: isolated restore served {observed_port}, distinct from stopped source port {original_port}")

        # Independently recover the untouched preflight archive with the baseline
        # binary. This proves the documented rollback route after candidate testing.
        subprocess.run(["tar", "--numeric-owner", "--same-owner", "--acls", "--xattrs",
                        "-xpf", str(archive), "-C", str(recovered_parent)], check=True)
        recovered = recovered_parent / "server"
        if snapshot_state(recovered, manifest, actors) != baseline:
            raise RuntimeError("recovered archive differs from its original baseline state")
        recovered_port = free_port({original_port, observed_port})
        recovered_process, recovered_log, recovered_observed_port = new_server(
            recovery_server, recovered, certificate, private_key, server_log, recovered_port)
        recovery_endpoint = f"wss://127.0.0.1:{recovered_observed_port}"
        for actor in (actors[1], actors[0]):
            env = clean_wave_environment()
            env["WAVE_PASSWORD"] = passwords[actor]
            output = run([str(client), "verify", recovery_endpoint, actor, *manifest_args,
                          "-", manifest["rootBlock"], str(certificate)], env=env,
                         label=f"baseline recovery {actor} history/attachment check")
            if not output.startswith("PASS: restored root/child hashes"):
                raise RuntimeError(f"baseline recovery client returned unexpected result: {output}")
        stop_server(recovered_process, recovered_log)
        recovered_process = recovered_log = None
        if snapshot_state(recovered, manifest, actors) != baseline:
            raise RuntimeError("baseline recovery changed its retained event history")
        print("PASS: untouched preflight archive restored under the baseline binary with exact history and access")
        if options.keep:
            print(f"Disposable evidence retained at {run_root}")
        else:
            shutil.rmtree(run_root)
        return 0
    except Exception:
        stop_server(original_process, original_log)
        stop_server(restored_process, restored_log)
        stop_server(recovered_process, recovered_log)
        print(f"Failure evidence retained at {run_root}", file=sys.stderr)
        raise


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
