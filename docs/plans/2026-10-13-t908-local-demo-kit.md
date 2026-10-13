# T-908 — Local demo kit and practical guide

## User request and scope

The engineering queue is complete, but the user has no running deployment or
visible demo. Deliver a foreground one-command local environment, seeded
conversations, a walkthrough and an honest inventory of GUI versus API features.
No new operation, schema, model decision or public deployment is required.

## Route

- `wave-demo-host` constructs independent Alpha/Beta production server stacks,
  embedded local QXmpp servers, explicit mutual provider trust, TLS certificates
  and the S2S routing proxy already exercised by `tst_provider_federation`.
  Independent stores/listeners retain the real socket boundaries; a shared host
  process is documented as a limit on failure-isolation evidence.
- `scripts/demo.py` supervises the host and two actual application processes,
  gives each client separate XDG roots, and preserves the isolated `.demo/`
  installation across restarts. Reset is locked against a live supervisor.
- Seeds use ordinary accepted operation batches, never projection SQL. The
  shared conversation, reply, checklist, historic edit and private child are
  recreated only on a fresh installation.
- Capture inspection also exposed the header's vertical stretch and typed rows
  measured only from an empty text label. Remove the header stretch and include
  native typed-content height in row sizing. The live checklist test now asserts
  every child fits inside the row and playback remains near the header.
- The client gains `--open` and `--capture` for authenticated window capture
  after content arrives; shell/model boundaries remain unchanged.
- Restarting the real demo exposed `SocketServer::listen` rejecting persisted
  foreign replicas even with a synchronizer attached. Allow that federated
  startup while retaining per-route `canServeReplica` and actor ACL gates. The
  provider test now reopens a consumer listener, checks pre-inventory exclusion,
  then checks fresh entitlement makes Bob's replica visible. The no-sync
  foreign-store rejection remains covered.
- `docs/DEMO.md` explains lifecycle, walkthrough and diagnosis;
  `docs/WHAT-WE-BUILT.md` explains components, limitations and standalone setup.

## Gate

Run fresh and restarted `scripts/demo.py verify`; inspect both real captures
from `scripts/demo.py start --capture`. Verify remote writes commit at home and
replicate, and Carol's socket membership excludes the private child. Full dev
CTest and release configure/build must pass. These checks do not claim a human
has completed the walkthrough or establish every private-data route; existing
wire ACL tests retain those responsibilities.

## Evidence

- Dev configure/build and release configure/build pass (`-j 10`, with
  `CCACHE_DIR=/tmp/wave-ccache` in the restricted filesystem).
- `scripts/demo.py verify` passes twice across complete host restarts, with an
  authenticated Bob contribution and an adopted-engine edit minted through a
  fresh socket-fed `LogCache`. Home, provider replica and client converge;
  Carol's authenticated membership contains the parent and excludes the child.
- `scripts/demo.py start --capture --carol` passes on a fresh seed. All three
  actual windows were inspected: compact header, readable checklist, connected
  status, and child entry/link absent for Carol. The Alice image is committed
  in `docs/images/local-demo.png`; `.demo/` is left seeded and stopped.
- Final full dev CTest passes 25/25 in 137.28 seconds, including the expanded
  federated consumer restart and checklist geometry assertions. Launcher syntax
  and documentation file links pass; `git diff --check` is clean.

The manual walkthrough has not been human-reviewed. Cross-provider ephemeral
previews, attachment GUI transfer, private creation UI and public deployment
remain explicitly distinguished from the delivered surfaces in the guide.
