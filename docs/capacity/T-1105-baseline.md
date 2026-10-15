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
safety reserve. The workspace and `/tmp` did not have enough free space. The
user authorized a private scratch directory on the removable ext4 volume; it
had 42,873,315,328 bytes available. The selected WSS command started there and
was interrupted after approximately 257 seconds when the provider remained
CPU-bound on one core. It had accepted 3,582 canonical events across four
conversations (three complete; the fourth at 507 events). No attachments or
latency/catch-up measurements were reached. Before the end-append optimization
below, a naive linear extrapolation of the short run was about 20.5 hours for
seed events alone, and is not a capacity
result. See the [raw partial capture](t1105-wss-selected-partial.json); the
partial database and service log remain in the authorized scratch folder for
follow-up profiling. Ctrl-C cleanup in `scripts/t1105-network.py` now terminates
the disposable provider and was checked with a separate interrupted run.

The expanded WSS probe's preflight estimates 19,287,515,136 bytes including
reserve. The local probe estimates 19,408,969,728 bytes. Both target sizes fit
the removable volume; elapsed service work, rather than storage, is now the
immediate blocker. T-1105 remains open. The post-optimization one-conversation
Release WSS run took 60.9 s to seed; a simple linear estimate for 1,000
conversations is about 16.9 hours before uploads and final catch-up. This is an
extrapolation, not a capacity claim. Do not claim a supported envelope without
complete measurements and user-approved thresholds.

### Profile of a single 1,000-block thread

To isolate the append path before changing it, the instrumented Release local
probe seeded one conversation with 1,000 128-byte paragraphs and two
participants. Its profile and timing capture are
[here](t1105-gprof-local-1000-events-before.txt) and
[here](t1105-profile-local-1000-before.json). The profile attributes 26.4% of
sampled time to `QHash<BlockProjection>::detach`, 24.3% to projection-state
destruction, 16.7% to heap sorting, and 9.1% to `threadOrder`; the main hot
functions each ran about 503,500 times. This is consistent with rebuilding
thread order for each end append and copying growing implicitly-shared
projection maps. Instrumented seed time was 60.9 s, with local append p50/p95
46/162 ms. These figures locate work but are not normal Release latency claims.
The selected full WSS result remains incomplete; one-core saturation and its
partial counts are captured in
[the partial WSS report](t1105-wss-selected-partial.json).

The bounded optimization scans for the greatest sort key when an insertion has
no position intent or specifies `end`; it preserves the total `(sort_key,
block_id)` order because the id tiebreak cannot alter the greatest sort key.
In the matched instrumented one-conversation local runs, seed time fell from
60.9 to 42.7 seconds, append p50 from 46.2 to 32.0 ms, and p95 from 161.7 to
114.0 ms. This is a single before/after pair with profiler overhead; it is
directional evidence, not a stable promise. The ordering regression and full
27-target suite pass.

A normal Release WSS run then used 25 independently authenticated sessions,
one conversation, 1,000 128-byte text contributions, no attachments, and 20
body edits plus 20 live updates. It took 60.9 s to seed and 5.75 s for all
sessions to connect. Contribution acknowledgement p50/p95 were 54.2/130.1 ms;
edit acceptance was 185.4/192.1 ms; all-peer live update was 107.4/132.4 ms.
Bob received 1,045 events in 41.9 ms, and the other 23 peers received the same
history in 1.02 s total. Provider peak RSS was 103 MiB and data occupied 6.97
MB. Raw output is [here](t1105-wss-25x1x1000-release-after.json). It exercises
25 users and the selected per-conversation text size, but not 1,000
conversations, 10 GB of attachments, recovery, or accepted performance limits.

The profile also exposed the larger remaining cost: `LocalTransport::admit`
reconstructs a throwaway projection by replaying persisted history for each
submitted operation. The 1,000-event profile executed about 503,500 folds
and block-hash detachments, consistent with repeated prefix replay. A follow-up
must avoid that repeated replay while preserving precommit document validation,
all-or-nothing batches, and the existing `Document` and event-log boundaries.
Treat validation-document reuse/forking as a design problem before changing
those semantics. The selected 1,000-conversation run remains open.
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

## Validation-cache optimization and selected-scale result (2026-10-14)

The repeated-prefix admission cost was addressed with a bounded four-conversation
validator cache in `LocalTransport`. It is disposable validation state, keyed to
the canonical event frontier; a stale frontier triggers a rebuild, and failed
or rolled-back appends invalidate it. The regression exercises an aborted batch,
an external append, and cache reconstruction. Release builds and all 27 CTest
targets pass. In the matched 25-session, one-conversation, 1,000-event Release
sample, seed time fell from 60.9 s to 9.7 s. Contribution acknowledgement
p50/p95 changed from 54.2/130.1 ms to 5.6/7.8 ms, and peer live-update p50/p95
from 107.4/132.4 ms to 12.7/15.1 ms. Edit acceptance in the later sample was
151/244 ms p50/p95, so it did not improve consistently. The later raw result is
[`t1105-wss-25x1x1000-validation-cache.json`](t1105-wss-25x1x1000-validation-cache.json).

The selected 25-user, 1,000-conversation, 1,000-event, 1,000 × 10 MiB WSS
workload then ran on the authorized scratch volume with the optimized Release
build. It stopped during conversation 566 after 579,852 canonical events:
565 conversations had 1,000 blocks, and the partial conversation had 702.
The next contribution produced no `Applied` outcome. The probe's generic
failure path does not distinguish an explicit refusal/failure from its
30-second no-response timeout; the provider log has no diagnostic and there is
no kernel OOM-kill record. At failure the database occupied 1.06 GB and the
scratch volume still had about 39 GiB free. No attachments were uploaded, and
catch-up, edit, live-update and restore timings were not measured. The host's
`/tmp` tmpfs was full near the end, but retained evidence cannot attribute the
operation failure to that condition. See the incomplete machine-readable record
[`t1105-wss-25x1000x1000-10000MiB-partial.json`](t1105-wss-25x1000x1000-10000MiB-partial.json).
This is a selected-scale non-completion, not a support result. It demonstrates
that the optimized path created 566 conversations, recorded 14,150 participant
memberships, and committed nearly 580,000 canonical events before the first
observed failed contribution. The database remained about 1.06 GB; the workload
had not reached its first attachment upload. This is useful evidence that the
optimized path can build substantial history, but it also shows a failure
before the nominal target. Missing outcome detail and the full `/tmp` prevent
attributing it to a specific product defect or host condition. Treat 566 as an
observed partial scale, not a verified conversation capacity or safe v1 ceiling.

The user considers this scale already far beyond likely v1 usage and has
declined another full-target run. Do not spend another multi-hour run to complete
the synthetic target. Keep the failure diagnostic improvement for any future
small, targeted investigation. Acceptable latency and restore limits remain
unset, so there is no formal support envelope. The separate 25-session,
one-conversation sample gives interaction latency evidence at that smaller
shape: contribution acknowledgement p95 7.8 ms and peer live update p95
15.1 ms; edit acceptance p95 was 244 ms. It does not predict those values at
566 conversations or include attachment transfer.

The user has accepted this measurement package as sufficient to continue v1
development and has declined another full-target run. T-1105 is therefore
closed as a measurement/optimization task, with the incomplete workload retained
as a limitation. This acceptance does not certify the 1,000-conversation target
or establish a supported operating envelope; the real operator shakedown and
acceptance of limits remain T-1106.
