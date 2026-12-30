# logos-libp2p-module

`logos-libp2p-module` is a Logos module that integrates libp2p networking capabilities (via [nim-libp2p](https://github.com/vacp2p/nim-libp2p) C [bindings](https://github.com/vacp2p/nim-libp2p/tree/master/cbind)) into the Logos ecosystem.

It provides:
- Peer connectivity
- Stream management
- Kademlia DHT operations
- Gossipsub operations
- Sync and async APIs compatible with Qt

For guided walkthroughs and complete usage demonstrations, see the
[tutorials](./tutorial/README.md).


See how other projects are using `logos-libp2p-module`:
  - [Demo Chat](https://github.com/logos-co/libp2p-module-demo-chat) is a standalone terminal application that demonstrates how to build a chat
  experience with GossipSub.
  - To add another project to this list, open a pull request with a link and a short description.

---

# Configuration

When the module is loaded by `logoscore`, it is constructed without arguments, so
options are supplied through the `LIBP2P_MODULE_CONFIG` environment variable — set
to either inline JSON or a path to a JSON file. The config is overlaid onto the
defaults at load time; every key is optional, and an omitted key keeps its default.
If the config is unset, unreadable, not valid JSON, or has a wrong-typed field or
an unknown `serviceDiscoveryMode`, the module logs a warning and falls back to
the full default options.

```bash
# inline
export LIBP2P_MODULE_CONFIG='{
  "addrs": ["/ip4/0.0.0.0/tcp/9000"],
  "bootstrapNodes": [
    { "peerId": "16Uiu2...", "addrs": ["/ip4/1.2.3.4/tcp/9000"] }
  ],
  "transport": "tcp",
  "privKey": "08021220..."
}'

# or a file
export LIBP2P_MODULE_CONFIG=/etc/logos/libp2p.json
```

See [`config.example.json`](./config.example.json) for a ready-to-edit sample and
the `config` section of [`metadata.json`](./metadata.json) for the full schema.
Code that constructs `Libp2pModuleImpl` directly (tutorials, tests) passes
`Libp2pModuleOptions` to the constructor and bypasses this path.

## GossipSub payloads

GossipSub payloads are bytes. `gossipsubPublish(topic, data)` takes `data` as a
byte array (`bstr`) and returns the number of peers that the message went to.
`gossipsubNextMessage` returns the payload in the SDK's
tagged form, `{"_bytes": "<base64url, unpadded>"}`, and the `gossipsubMessage`
event is `{"topic": "...", "data": {"_bytes": "..."}}`. Decode the tagged form
with `logos::bytesFromJson` to get the bytes that the sender published.

Version 2.0.0 changes this API. Before 2.0.0, `gossipsubPublish` took a text
string, and the poll and the event carried the payload as raw text in `data`.
That path dropped each payload that is not valid UTF-8, with no error and no
drop count. To migrate, publish bytes and decode the tagged form from both
`gossipsubNextMessage` and the event `data` field.

## GossipSub queue bounds

Delivered messages wait in a per-topic queue until `gossipsubNextMessage` pops
them. Both bounds apply together, because 1024 messages at the 1 MiB GossipSub
message limit is still 1 GiB per topic.

| Key | Default | Meaning |
| --- | --- | --- |
| `gossipsubQueueMaxMessages` | `1024` | Messages held per topic. `0` disables the queue. |
| `gossipsubQueueMaxBytes` | `4194304` | Bytes held per topic. `0` disables the queue. |

Past either bound the newest message is dropped and counted in
`libp2p_module_gossipsub_queue_dropped_total`, reported per topic by
`collectMetrics` alongside `libp2p_module_gossipsub_queue_depth`. The byte bound
holds on an empty queue too, so keep `gossipsubQueueMaxBytes` above
`gossipsubMaxMessageSize`: a larger message never fits and is always dropped.
Set `gossipsubQueueMaxBytes` to `0` if your application reads only the
`gossipsubMessage` event. `gossipsubMaxMessageSize` below raises the per-message
ceiling, so raise it and the queue bounds together.

## GossipSub ingress limits

The queue bounds hold what a peer already delivered. These keys bound what a
peer can deliver, and nim-libp2p applies them inside GossipSub.

| Key | Default | Meaning |
| --- | --- | --- |
| `gossipsubMaxMessageSize` | `0` | Largest message accepted or sent, in bytes. `0` keeps the core 1 MiB limit; the ceiling is `MAX_GOSSIPSUB_MESSAGE_SIZE`. |
| `gossipsubOverheadRateLimitBytes` | `0` | Per-peer budget of protocol-overhead bytes per interval. `0` disables the limit. |
| `gossipsubOverheadRateLimitIntervalMs` | `0` | Refill interval of that budget, up to `MAX_OVERHEAD_RATE_LIMIT_INTERVAL_MS`. |
| `gossipsubDisconnectPeerAboveRateLimit` | `false` | Disconnect a peer that spends its budget. |

A rate limit needs both `gossipsubOverheadRateLimitBytes` and
`gossipsubOverheadRateLimitIntervalMs`, and every key here needs
`mountGossipsub`. A broken combination fails node creation with the reason, so a
node never starts with a limit that does nothing. While
`gossipsubDisconnectPeerAboveRateLimit` is `false`, an empty budget only
increments `libp2p_gossipsub_peers_rate_limit_hits`; set the flag to enforce it.

---

# Running a node via logoscore

The module can be driven directly from `logoscore` without any other module. A
default node is created when the module is loaded; `createNode` then rebuilds it
from a call-time config (same schema as `LIBP2P_MODULE_CONFIG`, so `@config.json`
expands to the file's contents), and `getNodeInfo` reads back node details.

First build the module's `.lgx` bundle, install it into a modules directory, and
start the daemon against that directory:

```bash
nix build '.#lgx'                       # result/ holds the .lgx bundle
lgpm --modules-dir ./modules --allow-unsigned install --file result/*.lgx
lgpm --modules-dir ./modules list       # confirm "libp2p_module" is listed

logoscore -D -m ./modules &             # start the daemon against ./modules
```

The daemon binds its socket asynchronously, so the first `load-module` can race
it — retry once if it reports an RPC failure. Then drive the node:

```bash
logoscore load-module libp2p_module
logoscore call libp2p_module createNode @config.example.json   # or inline JSON
logoscore call libp2p_module start
logoscore call libp2p_module getNodeInfo Version        # module version
logoscore call libp2p_module getNodeInfo MyBoundPorts   # bound ports, e.g. [9000]
logoscore call libp2p_module getNodeInfo PeerId         # this node's peer id
logoscore call libp2p_module getNodeInfo Multiaddrs     # full bound multiaddrs
logoscore stop
```

`createNode` is optional: if you set `LIBP2P_MODULE_CONFIG` before loading, the
node is already configured and you can `start` straight away. Calling
`createNode` tears down the existing node and builds a fresh one from the supplied
config, so issue it before `start`. It accepts inline JSON or `@config.json`
(the file's contents); wrap inline JSON in single quotes so the shell doesn't
mangle it.

`start` returns once the node listens. The Kademlia DHT bootstrap continues in
the background, so a `start` success does not mean that discovery is ready. Call
`kadWaitBootstrap <timeoutMs>` to wait for the bootstrap. A timeout fails the call
and leaves the bootstrap running. Lookups still work against a partial routing
table. A `timeoutMs` of 0 or less uses the default 10 s call budget.

`discoLookup` returns a JSON array of base64 signed XPRs (Advertisements), the same
form `discoStartAdvertising` takes. Pass an element to `decodeXpr` to read `peerId`,
`seqNo`, `addrs` and `services`. This is a breaking change: the elements used to be
`{peerId, seqNo, addrs, services}` objects.
`discoRandomLookup` still returns those objects, because random-walk records are unsigned.

`discoLookup <serviceId> <serviceData> <timeoutMs>` limits the lookup to `timeoutMs`.
When the limit passes, the call returns the advertisements found so far, which can be an empty array.
A `timeoutMs` of 0 or less uses the default 10 s, and the shorter forms use it too.

| Key | Default | Meaning |
| --- | --- | --- |
| `serviceDiscoveryMode` | `"server"` | `"server"` or `"client"`. A `"client"` looks up services but serves no requests and registers no advertisements. Any other value fails `createNode`. |
| `serviceDiscoveryKRegister` | `0` | Registrars per bucket that get each advertisement. `0` keeps the core 3. |
| `serviceDiscoveryKLookup` | `0` | Peers a lookup queries per bucket. `0` keeps the core 5. |
| `serviceDiscoveryFLookup` | `0` | Advertisements after which a lookup stops. `0` keeps the core 30. |
| `serviceDiscoveryLookupBucketWaitMs` | `0` | Wait on one bucket before the lookup queries the next one. Slow queries keep running, and their replies still count. Values above 9223372036854 fail node creation. `0` keeps the core 1 s. |
| `serviceDiscoveryFReturn` | `0` | Advertisements a registrar returns per reply, and as many closer peers. Values above 15 fail node creation. `0` keeps the core 10. |
| `serviceDiscoveryBucketsCount` | `0` | Buckets in each service routing table. Values above 256 fail node creation. `0` keeps the core 16. |
| `serviceDiscoveryAdvertExpiryMs` | `0` | Lifetime of an accepted advertisement. Values above 9223372036854 fail node creation. `0` keeps the core 900 s. |
| `serviceDiscoveryRegistrationWindowMs` | `0` | Window in which a registrar takes a ticket retry. Only whole seconds are accepted. Values above 9223372036854 fail node creation. `0` keeps the core 1 s. |
| `serviceDiscoveryAdvertCacheCap` | `0` | Advertisements a registrar keeps. `0` keeps the core 1000. |

A non-default value in any of these keys needs `mountServiceDiscovery`, or node creation fails.

If the Nim worker stalls, `ok` returns `false` and `status` reports `libp2p not responding`. Call `rebuild` to destroy the node and create a fresh one from the current config, then `start` it again. Subscriptions and mounted protocols do not survive a rebuild. When an `emitEvent` handler is stuck in the stalled node, `rebuild` retires that event thread and starts a new one, and the backlog and `gossipsubNextMessage` queues start empty.

The module runs up to `max_workers` calls at the same time (`"concurrency": "multi"` in `metadata.json`). A slow call such as `discoLookup` or `dial` does not hold up `getNodeInfo`. When all workers wait in slow calls, the next call waits for a free worker. The module does not keep the order of calls that are in flight at the same time. To keep the order of two writes on one stream, wait for the reply to the first `streamWrite` before you send the second. Callers need logos-protocol 0.2 or later; rebuild an app made with an older SDK.

`logoscore` only relays a generic "call failed" to the CLI; the specific reason
(`createNode: invalid config: …`, `libp2p_new failed: …`) is written to the
daemon's stderr, so check the daemon output (or its redirected log) when a call
fails.

A scripted version of this flow runs in CI and locally via
`nix run .#standalone-e2e` (see [`tests/README.md`](./tests/README.md)).

---

# Custom-protocol bridge

Another module can run its own length-prefixed protocol on this node, instead of
starting a second libp2p node. Every argument and every result is one JSON
string, and every payload is base64, because that is the only shape the
universal codegen marshals.

| Call | Args | Result |
| --- | --- | --- |
| `protocolRequest` | `{peerId, proto, multiaddrs?, requestB64, timeoutMs?, maxSize?, expectResponse?}` | `{responseB64}` |
| `mountProtocol` | `proto` | (none) |
| `protocolAcceptStream` | `{proto, timeoutMs?}` | `{streamId, proto, peerId}` |
| `streamReadLpJson` | `{streamId, maxSize?, timeoutMs?}` | `{dataB64}` |
| `streamWriteLpJson` | `{streamId, dataB64}` | (none) |
| `streamCloseJson` / `streamReleaseJson` | `{streamId}` | (none) |
| `pingPeer` | `peerId`, `timeoutMs` | `{peerId, rttMs}` |

`protocolRequest` does connect, dial, write, read and release in one call, so it
covers a request and response exchange.

The typed stream reads take plain arguments:

| Call | Args | Result |
| --- | --- | --- |
| `streamReadExactly` | `streamId`, `len`, `timeoutMs` | base64 bytes |
| `streamReadLp` | `streamId`, `maxSize`, `timeoutMs` | base64 bytes |

Each stream read ends after `timeoutMs` and fails with "read timeout". A
`timeoutMs` of 0 or less uses the default 10 s limit. A read that times out
resets the stream, because a cut message cannot resync, so every later read on
it fails. Open a new stream to continue.

`connectPeer`, `dialWithAddrs` and `protocolRequest` fail with "dial timeout" after `timeoutMs`. A
`timeoutMs` of 0 or less uses the default 10 s limit.

The module boundary carries no push events, so an inbound stream waits in a
per-protocol queue and the consumer polls it with `protocolAcceptStream`.
`peerId` is the peer that opened the stream, which a service protocol needs to
answer the right peer. A stream leaves the queue when `protocolAcceptStream`
hands it out, when `streamReleaseJson` releases it, or when the node stops.
Mounting needs no event listener, so a consumer that only polls never sets one.

Each inbound stream also fires a `protocolStream` event with the same
`{streamId, proto, peerId}`. Drive a stream from the queue or from the event,
never from both: the two report the same stream, and the second reader finds a
handle another one already released.

If the delivery of a `gossipsubMessage` or `protocolStream` event throws,
including a throw from the `emitEvent` handler itself, the module fires an
`eventDeliveryFailed` event with `{event, name, error}`, plus `streamId` for a
stream, and counts it in `libp2p_module_event_delivery_failed_total`. A stream
whose event failed stays in its queue, so `protocolAcceptStream` still hands it
out. A `protocolStream` event the full event outbox drops leaves the stream in
its queue too.

Every gossipsub message enters the `gossipsubNextMessage` queue in arrival
order, whether or not the outbox accepts its `gossipsubMessage` event.
`gossipsubUnsubscribe` discards the events of that topic still waiting for
delivery.

The destructor waits up to 2 s for a running `emitEvent` handler. After that
it returns, and that one handler call can finish after the module is gone, so
the handler must not use the module once its destructor returned.

The queue holds 1024 streams per protocol. Past that the newest inbound stream
is dropped and counted, so a consumer that stops polling loses streams instead
of pinning them. A module thread releases the dropped streams, independent of
host calls.

| Metric | Type | Labels |
| --- | --- | --- |
| `libp2p_module_protocol_stream_queue_depth` | gauge | `proto` |
| `libp2p_module_protocol_stream_dropped_total` | counter | `proto` |

`pingPeer` dials `/ipfs/ping/1.0.0` on a peer this node is already connected to.
Use it for a health check; it opens no connection of its own. `rttMs` is
measured around the write and the read, so it carries the two FFI hops on top of
the wire time. Compare it against itself over time, not against `ping(8)`.

---

# Building
Currently the recommended and supported building way is using Nix

## Build everything (default)
```bash
nix build
```
Or explicitly
```bash
nix build '.#default'
```

The result will include:

- `/lib/libp2p_module_plugin.so` (or `.dylib` on macOS) — The Logos libp2p module plugin
- `/include/libp2p_module_api.h` — Generated module API header
- `/include/libp2p_module_api.cpp` — Generated module API implementation

## Build Individual Components

Build only the library (plugin)
```bash
nix build '.#lib'
```

Build only the generated headers
```bash
nix build '.#include'
```

# Development Shell

Enter development environment
```bash
nix develop
```

This provides:
- CMake
- Ninja
- Qt6
- Logos SDK dependencies
- Proper environment variables

If flakes are not enabled globally:

```bash
nix build --extra-experimental-features 'nix-command flakes'
```

To enable globally, add flake as a `experimental-feature` to `~/.config/nix/nix.conf`:
```bash
echo 'experimental-features = nix-command flakes' >> ~/.config/nix/nix.conf
```
