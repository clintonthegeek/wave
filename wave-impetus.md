Yes. And I think the trick is to **reconstruct Wave from the UX downward, rather than from the protocol upward**.

Google had to solve federation, OT, hosted shared state, extensions, authentication, discovery, scalability, and a new user interface more or less simultaneously. You don't. The essential Wave experience can appear surprisingly early if you choose the right internal model.

The central idea I would preserve from Wave is this:

> **A conversation is not a sequence of messages delivered to mailboxes. It is a shared, persistent object that participants are looking at and modifying.**

That distinction explains nearly everything interesting about Wave. The original federation specification explicitly described waves as hosted conversations; a wavelet had participants and documents, a designated provider held the authoritative copy, and operations propagated changes to the other providers. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/federation/wavespec.html?utm_source=chatgpt.com)

And this is why I would *not* begin by implementing the Wave Federation Protocol.

## First, take Wave apart

Google itself described Wave as three things: product, platform, and protocol. [blog.google/intl/en-au](https://australia.googleblog.com/2009/05/went-walkabout-brought-back-google-wave.html?utm_source=chatgpt.com) At the engineering level I'd slice it more finely:

| Layer | What Google Wave did | What you actually need initially |
|---|---|---|
| UX | Inbox + open wave + participants + inline threads + editable content | Build immediately |
| Conversation model | Waves, blips, threads, private replies | Build a simplified version immediately |
| Document model | Structured XML-like documents + annotations | Start with simple rich-text blocks |
| History | Every meaningful change represented as operations | **Build immediately** |
| Concurrency | Operational Transformation | Fake/simplify initially |
| Client/server sync | Low-latency bidirectional sync | WebSocket or local IPC |
| Identity | Wave addresses/providers | JIDs are perfectly reasonable |
| Persistence | Hosted wavelets + operation history | SQLite/Postgres |
| Federation | Wave-server ↔ Wave-server over XMPP | Defer |
| Extensions | Robots, gadgets, embedded data | Defer |

The original conversation model is worth studying because it was quite clean conceptually. A **wave** contained one or more **wavelets**; a wavelet contained participants and documents; conversational messages were **blip documents**; and a separate conversation manifest described how those blips formed threads. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/conversation/convspec.html?utm_source=chatgpt.com)

The original document format deliberately wasn't HTML. Wave used an XML-like sequence plus stand-off annotations because ordinary structured HTML behaved badly under concurrent transformation. [Apache Cwiki](https://cwiki.apache.org/confluence/display/WAVE/FAQ?utm_source=chatgpt.com)

That is an important lesson even if you never reuse a byte of Google's protocol.

---

# What actually made Wave feel like Wave?

Strip away the technical fireworks and I think the indispensable UX is about seven things.

A wave is a named/persistent object with a participant set. Its content contains multiple contributions rather than immutable chat bubbles. You can reply **inside** the thing being discussed, instead of merely at the bottom. Old content can be edited collaboratively. New activity updates the same object rather than generating a new mail message. Synchronous users see activity immediately; asynchronous users encounter exactly the same structure later. History lets you understand what changed. And adding a participant means giving that person access to the existing object, rather than forwarding them a transcript.

Google's own introduction emphasized precisely this fusion: conversation plus document, inline replies, direct editing, concurrent rich text, live typing and playback. [blog.google/intl/en-au](https://australia.googleblog.com/2009/05/went-walkabout-brought-back-google-wave.html?utm_source=chatgpt.com)

You can get **six of those seven** before solving genuine concurrent text editing.

That is the opportunity.

---

# The internal model I would establish on day one

I would not initially reproduce Wave's full wave/wavelet/document machinery. I'd make a tiny model that has somewhere obvious to grow.

```text
Wave
    id
    host
    title
    participants[]
    blips{}
    root_thread

Blip
    id
    author
    contributors[]
    body
    parent_blip
    anchor
    created_at

Event
    event_id
    wave_id
    actor
    kind
    target
    payload
    sequence
    timestamp
```

Where an event might be:

```text
CreateWave
AddParticipant
RemoveParticipant
CreateBlip
ReplaceBlipBody
DeleteBlip
CreateReply
MoveReply
AttachFile
RenameWave
```

And the absolutely critical rule is:

**The event log is canonical enough that you can reconstruct the visible state.**

Not necessarily forever. You can add snapshots. But do this from the beginning.

That one choice gives you three Wave features essentially for free:

**playback**, **unread changes**, and eventually **replication**.

A conventional chat database tends to say:

```text
message #437
message #438
message #439
```

Your system should instead be thinking:

```text
wave version 427
wave version 428
wave version 429
```

That matters because if Alice changes three paragraphs and Bob adds a participant, those are all **new activity**, despite no new "message" necessarily existing.

The user's unread marker therefore shouldn't fundamentally mean:

> last message seen

but:

```text
last_seen_wave_event = 428
```

That is extremely Wave-like.

---

# How I would build it

Here is the iterative sequence I'd use. Every stage produces a coherent program rather than infrastructure waiting for an eventual UI.

1. **Build the fake Wave first.** Make the three-pane application: navigation/search at left, waves/inbox in the middle, open wave at right. A wave has participants, contributions and replies. Users can click any existing blip and edit it. They can insert replies between pieces of conversation. Everything is local SQLite. Don't even have networking yet. Make replies attach to a *paragraph/block ID*, not an arbitrary character offset. Already you now have something that feels uncannily like Wave. Make the event log real from the beginning, and put a crude Playback slider in the UI. Moving it simply replays events to sequence N.

2. **Turn it into actual chat without changing the UI.** Put that same model behind a little server. Give the client a WebSocket connection. Server assigns monotonically increasing revisions. Two logged-in users can share a wave, add blips, edit old blips and create inline replies. Send optimistic local changes immediately. At this stage, an edit can simply be `ReplaceBlipBody(expectedRevision, body)`. If two people simultaneously edit the same blip, reject/reload or display a conflict. That is crude, but perfectly acceptable because **the rest of Wave already works**. The open Wave client/server draft itself chose WebSockets because Wave needed a lightweight bidirectional channel. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/tags/wave-0.4-rc1/whitepapers/client-server-protocol/client-server-protocol.html?utm_source=chatgpt.com)

3. **Add the illusion of Wave-style live typing before solving collaborative editing.** Don't persist every keystroke yet. Broadcast an ephemeral `draft-preview` every 50–150 ms containing the editor's current text or patch. Other clients paint the provisional text and cursor with the editor's name beside it. When the editor commits or pauses, produce the ordinary durable edit event. You now have visible live typing—the famous demo effect—without having written an OT implementation. The original product famously exposed character-by-character activity, but that was a UX property built on a deeper concurrency mechanism; you don't have to build both simultaneously. [blog.google](https://googleblog.blogspot.com/2010/08/update-on-google-wave.html?utm_source=chatgpt.com)

4. **Replace coarse editing with a real collaborative document engine.** This is where I'd diverge from 2009. Wave used OT: the wavelet host ordered operations and transformed concurrent operations such that the replicated documents converged. The protocol actually required implementations to agree on the same transformation/composition rules. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/federation/wavespec.html?utm_source=chatgpt.com) In 2026 I would seriously consider using a CRDT library rather than reimplementing Wave OT. Yjs, for example, separates the shared document from the transport/provider and already supports collaborative-editor bindings, awareness and multiple synchronization providers. [Yjs Documentation](https://docs.yjs.dev/getting-started/a-collaborative-editor?utm_source=chatgpt.com) Your `Blip.body` quietly changes internally from "rich-text value" to "shared document." Nothing above this layer has to change. `ReplaceBlipBody` becomes a compatibility operation while new clients exchange CRDT deltas.

5. **Make the client properly offline/local-first.** Cache complete wave snapshots plus unapplied operations locally. Opening a wave never requires the network. Local edits enter an outgoing operation queue. Reconnection merges the shared documents and uploads missing operations. At this point Wave becomes considerably nicer than original Wave for intermittent connectivity. Your server remains responsible for membership and authorization even if CRDTs resolve document concurrency.

6. **Introduce real Wave-style sub-conversations.** This is where the original **wavelet** idea becomes useful instead of architectural baggage. A private reply is not merely a hidden blip. It is effectively another shared object with another participant set, anchored into the parent conversation. The original spec used wavelets precisely this way: different wavelets within the same wave could have different participants, including private replies and user-specific state. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/federation/wavespec.html?utm_source=chatgpt.com) I'd probably name the concept something friendlier internally—`subwave`, `branch`, `scope`—but preserve the security property. The server must never send unauthorized content merely because the client promises not to show it.

7. **Only now solve federation.** Give every wave an ID something like `uuid@example.net`, where `example.net` is its home provider. The creating provider is authoritative for membership and durable history. If `alice@example.net` invites `bob@example.org`, Bob's provider learns that it needs a replica. Bob edits locally; his provider submits operations to the wave's home provider; the home provider validates them, incorporates them and distributes resulting updates. This is essentially the most useful piece of the Wave federation architecture without inheriting its entire protocol. The original model likewise designated one provider as the host of a wavelet and maintained replicas at providers whose users participated. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/federation/wavespec.html?utm_source=chatgpt.com)

8. **Then add the extravagant Wave things.** Attachments become typed document nodes. Search indexes reconstructed wave state plus event history. Robots become participants that are authorized to submit operations. Gadgets become typed embedded documents/widgets rather than blobs of HTML. Playback can become semantic—"next edit", "next contribution", "next participant change"—instead of merely incrementing event sequence numbers.

That order is almost the reverse of how one is tempted to approach a "distributed protocol project."

And that is why I think it would actually get finished.

---

# Where XMPP fits

I actually like XMPP for this, but I'd be disciplined about what it is allowed to do.

Google Wave's own use of XMPP is instructive: **Wave federation ran over XMPP server-to-server**, but XMPP wasn't secretly responsible for understanding Wave documents. Wave defined its own operations and replication semantics above it. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/federation/wavespec.html?utm_source=chatgpt.com)

In your system, XMPP could initially provide:

```text
JID identity
    alice@example.org

roster/contact discovery

presence

invitations

online notification

server-to-server domain routing
```

You could even make the first distributed release use ordinary XMPP messages merely as **invalidation notices**:

```xml
<wave-changed xmlns='urn:mywave:0'
              id='93be...@example.org'
              version='1492'/>
```

The receiver then asks the actual Wave service:

```text
give me events after 1487
```

That means you do **not** need to squeeze your entire persistence/concurrency protocol into XMPP on the first attempt.

Later you can move more onto XMPP.

XEP-0060 PubSub is particularly interesting because it gives you named nodes, publishers, subscribers and event broadcasts. That's structurally much closer to "subscribe to changes in this hosted object" than normal chat is. [XMPP](https://xmpp.org/extensions/xep-0060.html?utm_source=chatgpt.com)

XMPP MAM already supplies server-side archived histories and synchronized retrieval semantics for conventional messages, MUCs and potentially PubSub archives. [XMPP](https://xmpp.org/extensions/xep-0313.html?utm_source=chatgpt.com) Stream Management provides stanza acknowledgements and resumption after interrupted connections. [XMPP](https://xmpp.org/extensions/attic/xep-0198-1.6.1.html?utm_source=chatgpt.com)

So a mature version might plausibly look like:

```text
XMPP
 ├── identity / JIDs
 ├── authentication
 ├── presence
 ├── discovery
 ├── provider-to-provider routing
 └── Wave notification / delta transport

Your Wave layer
 ├── wave identities
 ├── participant ACLs
 ├── operation batches
 ├── CRDT documents
 ├── conversation/thread semantics
 ├── snapshots
 └── replication rules
```

I think that's quite elegant.

---

# I would not make each wave an XMPP MUC

At least not semantically.

MUC is built around participants entering a room and exchanging messages. It has excellent mature machinery for membership, moderation and room controls. [XMPP](https://xmpp.org/extensions/attic/xep-0045-1.34.6.html?utm_source=chatgpt.com)

But the conceptual object you are making is different.

A Wave is closer to:

> a mutable shared document graph with conversation semantics

than:

> a room containing a message transcript.

Trying to disguise the former as the latter will eventually infect everything. "Edit someone's sentence," "insert a branch halfway through an existing document," "rewind state to 10:37 AM," and "grant Alice access to this branch but not that branch" all become awkward exceptions to the chat-room abstraction.

You could use a MUC behind the scenes during your first prototype because it gets multiple people talking immediately. But I wouldn't let MUC IDs, stanza history, or message ordering become your canonical data model.

PubSub is arguably the better low-level XMPP primitive once you progress past the prototype.

---

# And Matrix?

Matrix is the obvious alternative to consider in 2026.

A Matrix room is already a replicated event graph with membership, homeservers and federation, and Matrix explicitly permits arbitrary custom application event types. [Matrix Specification](https://spec.matrix.org/unstable/?utm_source=chatgpt.com)

That means this:

```text
com.example.wave.create_blip
com.example.wave.crdt_delta
com.example.wave.add_participant
com.example.wave.snapshot
```

is entirely plausible.

So Matrix could save an enormous amount of federation engineering.

But there is a conceptual warning: **Matrix's room-state resolution is not your collaborative-document conflict resolver.** Matrix can move your events between homeservers and establish room membership/history, but your Wave document still needs OT or CRDT semantics. Matrix's state machinery resolves competing Matrix state events according to Matrix rules; it doesn't magically merge two people concurrently editing characters 71–83 of the same blip. [matrix.org](https://matrix.org/docs/older/stateres-v2/?utm_source=chatgpt.com)

So the architecture would be:

```text
Wave UX
   ↓
Wave conversation model
   ↓
CRDT shared documents
   ↓
Wave custom Matrix events
   ↓
Matrix client/server + federation
```

rather than:

```text
Wave = Matrix
```

My inclination would depend on the project philosophy.

If you want **the shortest path to federated deployment**, I'd investigate Matrix very seriously.

If you want **a clean, comprehensible protocol that resembles Internet architecture rather than an enormous pre-existing distributed application platform**, XMPP plus your own small Wave layer appeals to me considerably more.

For the kind of desktop software architecture you tend to be interested in, I'd probably choose the latter.

---

# The most important trick: cheat intelligently at the boundaries

There are several Wave features where you can give users 90% of the experience using 10% of the machinery.

**Inline replies:** initially attach them to paragraph IDs, not arbitrary character positions.

```text
blip A
  paragraph p1
  paragraph p2
      ↳ thread T7
  paragraph p3
```

Once CRDT text exists, upgrade `p2` to a persistent relative text anchor.

**Live typing:** ephemeral draft snapshots first; actual collaborative operations later.

**Collaborative editing:** whole-document optimistic replacement first; CRDT later.

**Playback:** append-only application events immediately; perfect keystroke-level playback later.

**Federation:** remote identity/invitation first; authoritative central wave host next; true replicated provider architecture later.

**Private replies:** separate ACL-protected branches eventually; ordinary direct-message links initially if necessary.

This gives you an extraordinarily pleasant development property:

> Almost every hard subsystem replaces an intentionally stupid subsystem behind the same interface.

The prototype doesn't get thrown away.

---

# A concrete component architecture

If I were sketching the implementation now, I'd make these boundaries quite hard:

```text
┌────────────────────────────────────────────┐
│                 GUI CLIENT                 │
│                                            │
│ Inbox   Search   Participants   Wave View  │
│                  │                         │
│            ConversationModel               │
│                  │                         │
│              Document API                  │
│                  │                         │
│            Local Wave Store                │
└──────────────────┬─────────────────────────┘
                   │
               Sync API
                   │
┌──────────────────▼─────────────────────────┐
│                WAVE SERVICE                │
│                                            │
│ Auth / ACL                                 │
│ Wave Registry                              │
│ Operation Validator                        │
│ CRDT/OT Synchronizer                       │
│ Append-only Event Log                      │
│ Snapshot Store                             │
│ Attachment Store                           │
│ Search Index                               │
└──────────────────┬─────────────────────────┘
                   │
          Federation Adapter
                   │
        ┌──────────┴──────────┐
        │                     │
      XMPP                  Matrix
   adapter later          adapter maybe
```

That **Federation Adapter** boundary is worth its weight in gold.

It keeps you from committing the application model to XMPP, Matrix, HTTP or anything else.

Likewise:

```cpp
class WaveTransport {
public:
    virtual void submitOperations(...) = 0;
    virtual void requestOperations(...) = 0;
    virtual void subscribe(...) = 0;
};
```

could eventually have:

```text
LocalTransport
WebSocketTransport
XmppTransport
MatrixTransport
```

Your conversation code shouldn't know which one is underneath it.

---

# One place where I'd follow Wave very closely

The separation between **conversation structure** and **document contents** was right.

Don't encode this:

```html
<div class="reply">
    ...
    <div class="reply">
       ...
    </div>
</div>
```

and declare that to be your canonical shared object.

Instead:

```text
Document b7:
    "I think we should use XMPP..."

Document b8:
    "Why not Matrix?"

Conversation manifest:
    root:
      b7
        reply-thread anchored at b7:p3:
          b8
```

That was essentially Wave's approach: blip content lived in documents while a conversation manifest defined their conversational relationships. [Apache Subversion](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/conversation/convspec.html?utm_source=chatgpt.com)

It makes deletion, rearrangement, access control, playback and synchronization much saner.

It also means the same shared document substrate could eventually support something that isn't conversation at all—which was one of the interesting latent ideas in Wave.

---

# And one place I would emphatically *not* follow Wave

I would not implement Google's OT stack first.

The Apache code walkthrough shows just how far downward the Wave abstraction extended: generic operations, document operations and transforms, indexed documents, schemas, wave data types, wavelet operations, undo, and then eventually the conversation layer on top. [Apache Cwiki](https://cwiki.apache.org/confluence/display/WAVE/Wave%20Model%20Code%20Walk?utm_source=chatgpt.com)

It's elegant computer science.

It is also a wonderful way to spend a year building infrastructure before anyone can have a satisfying conversation.

The archived Apache Wave repository still exists and is absolutely worth mining as executable documentation, but Apache retired the project and archived the repository in 2019. [GitHub](https://github.com/apache/incubator-retired-wave?utm_source=chatgpt.com)

I would study it, not fork it.

[Apache Wave archived source tree](https://github.com/apache/incubator-retired-wave?utm_source=chatgpt.com)

[Google Wave conversation-model specification](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/conversation/convspec.html?utm_source=chatgpt.com)

[Google Wave federation specification](https://svn.apache.org/repos/asf/incubator/wave/whitepapers/federation/wavespec.html?utm_source=chatgpt.com)

[XMPP Publish-Subscribe specification](https://xmpp.org/extensions/xep-0060.html?utm_source=chatgpt.com)

---

The architecture I'd want to pursue, in one sentence, is:

**a local-first shared conversation/document model with an append-only mutation history, progressively upgraded from coarse edits to CRDT documents, while XMPP supplies identities, routing and eventually federation.**

That gets you a weirdly Wave-like desktop program at **stage 1**, actual multi-user Wave-like chat at **stage 2**, and the genuinely difficult distributed-systems properties can be substituted underneath it one at a time.

And I suspect there's a further interesting exercise here: we could design the actual **"Wave 0.1" protocol and SQLite schema**—perhaps only 6–8 operation types—and then show exactly how that primitive version evolves, without breaking its data model, into CRDT + XMPP federation. That would get concrete enough to begin implementing.
