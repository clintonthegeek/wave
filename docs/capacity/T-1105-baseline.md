# T-1105 capacity baseline

These are reproducible synthetic measurements, not a supported capacity
envelope. They were collected on 2026-10-14 on Manjaro Linux x86_64, kernel
6.18.49, Intel i7-1185G7, 15 GiB RAM, Qt 6.11.2, GCC 16.2.1. The Release
local-store run used build `758ed595`; the authenticated service run used
`39cb0ca`. The JSON build identities record their source commit and dirty flag
at capture time; raw environment and build details are preserved here:

- [Local store and shell run](t1105-local-release.json)
- [Authenticated WSS service run](t1105-wss-release.json)
- [Before and after local runs](t1105-local-release-after-pointer.json) and
  [second after run](t1105-local-release-after-pointer-2.json)
- [Two post-change WSS runs](t1105-wss-release-after-pointer.json) and
  [repeat](t1105-wss-release-after-pointer-2.json)
- [Instrumented gprof profile before](t1105-gprof-local.txt) and
  [after](t1105-gprof-local-after-pointer.txt)

The local run seeded 10 conversations, 100 text blocks per conversation,
5 participants per conversation, and 10 referenced 1 MiB typed attachments:
1,060 canonical events and 16.1 MB on disk. Release measurements were 26.97 s
to seed, 571 ms for warm process reopen/projection rebuild, 74 ms to materialize
a 101-block source view, 199 ms to open/render that conversation in an already
shown main window, and 21 ms to read all
1,060 events in 140 indexed pages of eight. Across 1,000 appends, p50/p95 were
22.6/36.6 ms. Simulated key insertion took 313 μs; peak RSS was 64.8 MiB.

## Profiled cost and bounded fix

GNU gprof is available here; `perf` and Valgrind are not. An isolated Release
build with `-pg -g` profiled the same 1,060-event workload before and after a
small change to `ProjectionState::threadOrder`. The sort comparator previously
looked up and copied two complete `BlockProjection` values (including their
paragraph text) for each comparison. Sorting borrowed references to stable hash
entries preserves the existing `(sort_key, block_id)` total order. The
`orderKeyIsTotalEvenForTies` regression and all other tests still pass.

In the gprof call counts, `BlockProjection` copies fell from 23,817,549 to
159,681 (99.3% fewer); the 23,659,290 `QHash` lookups previously made inside
the comparator disappeared. Full instrumented call graphs are preserved as
[before](t1105-gprof-local.txt) and [after](t1105-gprof-local-after-pointer.txt).
Instrumentation changes timing, so those profiles support the cause and code
path, not latency claims.

Two normal Release runs after the change are recorded in
[run 1](t1105-local-release-after-pointer.json) and
[run 2](t1105-local-release-after-pointer-2.json). Append p50 was 19.6–19.9 ms
and p95 29.6–32.3 ms; warm reopen/rebuild was 320–559 ms. These overlap the
earlier two-run append baseline (p50 19.2–20.2 ms, p95 28.4–31.4 ms) and
reopen range (443–551 ms); the 101-block source view measured 55–75 ms. The
whole conversation-open/render interval varied from 100 to 284 ms, so no stable
window-latency improvement is claimed from this sample. The profile confirms
less copying; it does not justify a wider renderer or storage rewrite.

Two matched five-participant WSS runs after the change are in
[run 1](t1105-wss-release-after-pointer.json) and
[run 2](t1105-wss-release-after-pointer-2.json). Edit p50/p95 ranged
22.2–25.5/33.8–41.2 ms, contribution append 12.3–13.0/15.5–17.4 ms, live peer
update 15.3–18.1/21.8–26.8 ms, and cold catch-up 5.3–10.3 ms. The single
matched pre-change WSS sample had larger outliers; these loopback samples are
too small and noisy to establish a reliable service latency gain or supported
envelope. Both runs verified all 72 seeded events and 20 live updates.

The authenticated WSS run used two conversations, 20 text contributions each,
five participant records per conversation, two 1 MiB typed attachments, and 20
`ReplaceBody` edits: 72 seeded canonical events, followed by 20 live
contributions. Alice and Bob used separate authenticated WebSocket sessions in
one client process; the provider ran as a separate process on loopback TLS. Bob
received all 72 history events and all 20 later live updates. Cold-peer catch-up
took 7.9 ms (9.1k events/s). Write-ack p50/p95 were 32.8/61.1 ms for the 20
body edits and 23.2/109.5 ms for 40 contributions. Two 1 MiB uploads took
25.9/108.5 ms p50/p95; provider data occupied 6.84 MB. Client and provider peak
RSS were 36.0 MiB and 100.1 MiB.

These are synthetic observations on one host. The provider was warm, the peer
history cache was empty, and the two clients shared one process. The local
transport timings do not represent WSS. These WSS runs are not a remote-network,
outage/restore or fresh-operator test. The profiler runs use gprof
instrumentation and are not latency runs. The earlier 5-member shape
authenticated only two users. These numbers do not establish a support promise.

## Twenty-five authenticated-session smoke check

After extending the runner to provision and authenticate every requested user,
a small Release loopback run used 25 sessions, 2 conversations, 3 text events
per conversation, 25 members per conversation and no attachments. It verified
all 76 seeded canonical events, including the 20 edits; Bob received both
complete histories, and the other 23 peers caught up on the first
conversation. All 24 receiving clients got every one of 20 live updates. Session
setup took 6.05 s; edit acceptance p50/p95 were 19.2/25.4 ms and all-peer live
fanout p50/p95 were 19.8/39.6 ms. The client process peaked at 37.7 MiB RSS;
the server at 103.5 MiB. Raw evidence is
[`t1105-wss-25-session-smoke.json`](t1105-wss-25-session-smoke.json).

Reproduce this small smoke shape with:

```bash
scripts/t1105-network.py --build-dir build-release --users 25 \
  --conversations 2 --events 3 --body-bytes 128 --attachments 0 \
  --attachment-bytes 0
```

This proves the harness and service can exercise 25 real authenticated accounts
and verifies small-shape fanout. It does not establish throughput or a capacity
promise for the selected 1,000-conversation million-event workload, and all
clients still share one process on loopback TLS.

## Selected pilot target and current gate

The user selected 25 users, 1,000 conversations, 1,000 text events per
conversation and 1,000 attachments of 10 MiB each. The selection did not
specify text body size; 128 bytes is provisionally assumed to match the probe
preset. The user is unsure of acceptable p95 edit, live-update and catch-up
latencies and maximum restore time, so this report sets no thresholds.

The local probe estimates 19,408,969,728 bytes for this workload with its
safety reserve. The exact offscreen command exits 2 before writing and reports
that only 15,534,854,144 bytes are available. At the earlier target-selection
check, 15,829,893,120 bytes were free. `/tmp` is a nearly full tmpfs. The
router-share mount has about 409 GB free but is read-only; the removable ext4
mount is also read-only and has about 9 GB free. No writable volume currently
has enough free space. The expanded WSS probe accepts the selected
dimensions and estimates 19,287,515,136 bytes including reserve. Its exact
command exits at preflight: it needs 19,287,515,136 bytes and only
15,534,747,648 bytes are available. It stops before creating a disposable run
directory. The chosen full-scale target remains unmeasured. Run it on a volume
with adequate free space, then compare results with user-approved limits; until
then, these smoke measurements do not establish support.

The exact preflight commands were:

```bash
QT_QPA_PLATFORM=offscreen build-release/bin/t1105-capacity \
  --conversations 1000 --events 1000 --body-bytes 128 --users 25 \
  --attachments 1000 --attachment-bytes 10485760

scripts/t1105-network.py --build-dir build-release --users 25 \
  --conversations 1000 --events 1000 --body-bytes 128 \
  --attachments 1000 --attachment-bytes 10485760
```

The local command refuses before creating data; the WSS runner reports required
and available bytes before creating its run directory.

Reproduce after building both presets with `-j 10`:

```bash
QT_QPA_PLATFORM=offscreen build-release/bin/t1105-capacity \
  --conversations 10 --events 100 --body-bytes 128 --users 5 \
  --attachments 10 --attachment-bytes 1048576

scripts/t1105-network.py --build-dir build-release --users 5 \
  --conversations 2 --events 20 --body-bytes 128 \
  --attachments 2 --attachment-bytes 1048576
```

The WSS command binds loopback TLS sockets and therefore needs loopback access
in restricted environments. It creates disposable accounts, TLS material and
provider state, removes them after success, and retains failure evidence.
