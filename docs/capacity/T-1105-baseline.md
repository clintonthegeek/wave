# T-1105 capacity baseline

These are reproducible synthetic measurements, not a supported capacity
envelope. They were collected on 2026-10-14 on Manjaro Linux x86_64, kernel
6.18.49, Intel i7-1185G7, 15 GiB RAM, Qt 6.11.2, GCC 16.2.1. The Release
local-store run used build `758ed595`; the authenticated service run used
`39cb0ca`. The WSS JSON's dirty flag reflects these new, untracked evidence
files at run time; its source commit identifies the code. Raw JSON records full
environment and build details:

- [Local store and shell run](t1105-local-release.json)
- [Authenticated WSS service run](t1105-wss-release.json)

The local run seeded 10 conversations, 100 text blocks per conversation,
5 participants per conversation, and 10 referenced 1 MiB typed attachments:
1,060 canonical events and 16.1 MB on disk. Release measurements were 26.97 s
to seed, 571 ms for warm process reopen/projection rebuild, 74 ms to materialize
a 101-block source view, 199 ms to open/render the window, and 21 ms to read all
1,060 events in 140 indexed pages of eight. Across 1,000 appends, p50/p95 were
22.6/36.6 ms. Simulated key insertion took 313 μs; peak RSS was 64.8 MiB.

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

These are single-run observations on one host. The provider was warm, the peer
history cache was empty, and the two clients shared one process. The local
transport timings do not represent WSS. The WSS run is not a remote-network,
independent-user, outage/restore or fresh-operator test. No function-level
profiler was available and no bottleneck has been optimized. The 5-member shape
has only two authenticated users. No pilot scale or acceptance thresholds have
been selected, so these numbers do not establish a support promise.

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
