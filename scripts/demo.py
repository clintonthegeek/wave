#!/usr/bin/env python3
"""Run the isolated two-provider Wave demo; supervise all child processes."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parent.parent
STATE = ROOT / '.demo'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', nargs='?', default='start',
                        choices=['start', 'verify', 'reset', 'status'])
    parser.add_argument('--build-dir', type=Path, default=ROOT / 'build-dev')
    parser.add_argument('--carol', action='store_true', help='also open a parent-only third client (same provider as Alice)')
    parser.add_argument('--no-clients', action='store_true', help='run providers only')
    parser.add_argument('--capture', action='store_true', help='capture both real windows and exit (headless-capable)')
    parser.add_argument('--extras', action='store_true', help='seed additional conversations for a richer demo')
    args = parser.parse_args()
    if args.capture and (args.no_clients or args.command != 'start'):
        parser.error('--capture requires start with clients')
    if args.extras and args.command != 'start':
        parser.error('--extras requires start')
    STATE.mkdir(mode=0o700, exist_ok=True)
    lock_path = ROOT / '.demo.lock'
    with lock_path.open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            if args.command == 'status':
                print('Demo supervisor is running. Endpoints:',
                      (STATE / 'endpoints.json').read_text() if (STATE / 'endpoints.json').exists() else 'starting')
                return 0
            parser.error('Demo is running. Stop its foreground command with Ctrl-C first.')
        if args.command == 'status':
            print('Demo is stopped. Saved data:', STATE)
            return 0
        if args.command == 'reset':
            shutil.rmtree(STATE)
            print('Removed demo data; the next start seeds a fresh demo.')
            return 0
        binary = args.build_dir.resolve() / 'bin'
        for name in ['wave-demo-host', 'wave']:
            if not (binary / name).is_file():
                parser.error(f'Missing {binary / name}. Run cmake --preset dev and cmake --build --preset dev -j 10.')
        if not shutil.which('openssl'):
            parser.error('openssl is required to create local demo certificates.')
        endpoints = STATE / 'endpoints.json'
        endpoints.unlink(missing_ok=True)
        children = []
        logs = []
        def stop(_signum, _frame):
            raise KeyboardInterrupt
        signal.signal(signal.SIGTERM, stop)
        signal.signal(signal.SIGINT, stop)
        signal.signal(signal.SIGHUP, stop)
        try:
            host_log = (STATE / 'host.log').open('w')
            logs.append(host_log)
            host = subprocess.Popen([str(binary / 'wave-demo-host'), str(STATE)] +
                                    (['--verify'] if args.command == 'verify' else []) +
                                    (['--extras'] if args.extras else []),
                                    stdout=host_log, stderr=subprocess.STDOUT)
            children.append(host)
            deadline = time.monotonic() + 65
            while not endpoints.exists():
                if host.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError('Demo host failed or timed out:\n' + (STATE / 'host.log').read_text())
                time.sleep(0.1)
            if args.command == 'verify':
                code = host.wait(timeout=65)
                print((STATE / 'host.log').read_text())
                return code
            ports = json.loads(endpoints.read_text())
            print(f'Demo ready. Data and logs: {STATE}\nAlice: alpha.localhost; Bob: beta.localhost.\nWalkthrough: docs/DEMO.md\nCtrl-C stops all demo processes.', flush=True)
            if not args.no_clients:
                identities = [('alice', 'alpha.localhost', 'demo-alice', 'alpha'),
                              ('bob', 'beta.localhost', 'demo-bob', 'beta')]
                if args.carol:
                    identities.append(('carol', 'alpha.localhost', 'demo-carol', 'alpha'))
                for name, domain, password, provider in identities:
                    env = os.environ.copy()
                    # Do not inherit a developer's separate server/XMPP configuration.
                    for key in list(env):
                        if key.startswith('WAVE_'):
                            del env[key]
                    client_root = STATE / 'clients' / name
                    for key, folder in [('XDG_DATA_HOME', 'data'), ('XDG_CONFIG_HOME', 'config'),
                                        ('XDG_CACHE_HOME', 'cache')]:
                        env[key] = str(client_root / folder)
                    env.update(WAVE_ACTOR=f'{name}@{domain}', WAVE_PASSWORD=password,
                               WAVE_HOST=domain, WAVE_SERVER=f'ws://127.0.0.1:{ports[provider]}')
                    log = (STATE / f'{name}.log').open('w')
                    logs.append(log)
                    options = ['--open', '11111111111111111111111111111111@alpha.localhost']
                    if args.capture:
                        env.setdefault('QT_QPA_PLATFORM', 'offscreen')
                        options = ['--capture', str(STATE / f'{name}.png'), '--open',
                                   '11111111111111111111111111111111@alpha.localhost']
                    children.append(subprocess.Popen([str(binary / 'wave')] + options,
                                                     env=env, stdout=log, stderr=subprocess.STDOUT))
            if args.capture:
                for client in children[1:]:
                    require_code = client.wait(timeout=45)
                    if require_code:
                        raise RuntimeError(f'Client capture failed ({require_code}); inspect alice.log and bob.log')
                print('Captured real clients:', ', '.join(str(STATE / f'{name}.png') for name, *_ in identities))
                return 0
            while host.poll() is None:
                if len(children) > 1 and all(p.poll() is not None for p in children[1:]):
                    if any(p.returncode for p in children[1:]):
                        raise RuntimeError('A client failed; inspect .demo/alice.log and .demo/bob.log')
                    return 0
                time.sleep(0.25)
            raise RuntimeError('Demo host exited; inspect .demo/host.log')
        except KeyboardInterrupt:
            print('\nDemo stopped; accepted data is retained.')
            return 0
        finally:
            for process in reversed(children):
                if process.poll() is None:
                    process.terminate()
            for process in reversed(children):
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            for log in logs:
                log.close()


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (RuntimeError, subprocess.TimeoutExpired, OSError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
