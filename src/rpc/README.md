# RPC

How ngen processes talk to each other and to agents: JSON-RPC 2.0 over TCP on loopback, one endpoint per long-running process, found through
discovery files.

![ngen-introspect (command line and window) and ngen-view's AssetClient talking JSON-RPC over loopback TCP to the ngen-view and ngen-asset-server endpoints, found through .ngen-discovery/, with what ngen-view's endpoint serves and the split between the core and the engine layer.](../../screenshots/rpc_overview.svg)

## Layout

| Part | Files | Depends on |
|---|---|---|
| Core | `core/rpcframe.*` (frames), `core/rpcprotocol.*` (JSON-RPC messages, error codes), `core/rpcsocket.*` (loopback TCP), `core/rpcserver.*` (an endpoint with an I/O thread that listens, connects out, or both), `core/rpcclient.*` (blocking client), `core/rpcdiscovery.*` (discovery files), `core/rpcresponder.*` (replies that can complete later), `core/rpcrecords.*` (named records: `introspect.list`, `introspect.get`) | the standard library and header-only nlohmann/json (`external/json`) |
| Engine layer | `rpcregistry.*` (methods, parameter schemas, `rpc.*` builtins, records as methods), `consolecommands.*` (console commands: a line's text to a method's parameters), `rpcendpoint.*` (server + discovery + main-thread dispatch, the log stream), `rpctopics.*` (topics), `rpclog.*` (the log events of a server's owner: a close's reason, a message not sent) | the core, `src/log` |
| Tools | `ngen-introspect`'s command line (`src/introspect/`), a client | the core |
| App shell | `src/appshell/`: the endpoint of each windowed tool (`ngen-code`, `ngen-introspect`'s window) and the names every tool answers, `app.*` and `introspect.record` (`src/appshell/README.md`) | the engine layer |

The core stays free of engine code, so a process that isn't the engine uses it alone: the asset server serves its methods and records on the core's `RpcServer` and `RpcRecords` with a dispatch of its own (and so has no `rpc.describe`), and `ngen-introspect` is a client on it. Only `.cpp` files include `nlohmann/json.hpp`; headers
use `json_fwd.hpp`, with one exception: `rpcclient.h`, whose users are command-line tools that handle JSON anyway.

## Protocol

![A frame's byte layout: two little-endian u32 lengths, the JSON text and the attachment bytes, with an asset.data chunk placed in its asset by offset and total](../../screenshots/rpc_frame.svg)

- **Frames.** `u32 jsonLength`, `u32 attachmentLength` (little-endian), the JSON text, then the attachment bytes. A frame's attachment belongs to its
  message whole: `asset.data` carries one chunk of an asset, placed in the asset by its `offset` and `total`. Frames over 256 MB close the
  connection.
- **Messages.** JSON-RPC 2.0: requests (`id`, `method`, `params`), notifications (no `id`) and responses (`result` or `error`). Either side of a
  connection may send requests; responses are matched by id.
- **Errors.** `-32700` parse error, `-32600` invalid request, `-32601` unknown method, `-32602` invalid params (the message names the field),
  `-32603` internal error, `-32000` engine failures ("prim '/x' not found") with a message.
- **Version.** `rpc.version` returns `{protocol, kind}`; the protocol is `rpc::protocolVersion`.

## Discovery

Every endpoint writes `.ngen-discovery/<kind>-<pid>.json` in its working directory once it is listening: kind, pid, port, a label (the view's
scene path, the asset server's variant), protocol and start time. It removes the file on exit. Readers (`listRpcEndpoints`, `ngen-introspect list`) look in
their own working directory, so tools find each other when they run in the same directory, wherever their binaries are. Readers delete files whose
process is gone, so a crashed process leaves nothing behind after the next listing. Ports are chosen by the OS.

## Threading

![The I/O thread reads frames and writes queued replies, answers log subscriptions itself, and queues every other request for RpcEndpoint::drain() on the main thread, whose handlers answer through an RpcResponder now or later](../../screenshots/rpc_threading.svg)

- **The I/O thread** (`RpcServer`) accepts connections, reads frames, and writes queued replies. Any thread may queue a message. A caller never
  blocks on a slow client.
- **What became of a message.** `send()` says whether it queued the message, and if not why (`RpcSendError`). The standard library declares
  `std::expected` `[[nodiscard]]`, so a caller handles the result or drops it with `std::ignore`, saying why. A send fails when the
  connection is `gone`; the message is `tooLarge`, over the 256 MB a connection may queue (`maxQueuedBytes`), and then an answer is replaced
  by an error saying its size, so the call fails and the connection stays, while a request or notification isn't queued; or the client
  stopped reading and its queue is full (`queueFull`), and the connection is closed. The sender knows what it sent, so it logs the failure
  (`RpcNotSent`, a warning naming the message: `rpclog.h`); a connection already gone is not logged, as its close was. `call()` has no
  result: its handler runs once, with the answer, or with an error when the connection closed first or the request couldn't be sent.
- **Why a connection closed.** The connection handler gets the reason with the close (`RpcClosed`): the other end closed it (`peer`), the
  server stopped (`stopped`), or the server closed it on its own, with what happened in words: `queueFull`, `writeFailed`, `badFrame` (a
  frame it couldn't read). `RpcDisconnected` carries it as `reason`, a warning when the server closed it on its own. The server counts the
  messages too large and the closes by reason (`counts()`); the asset server's `status` record has them (`rpc`).
- **Its profile.** The thread is a profiler track, "RPC I/O" unless named with
  `setThreadName` (ngen-view's `AssetClient`: "Asset I/O"); it polls in slices of `profile::idleSlice` (`RpcPoll`, group Wait) and each accept,
  receive and send is a detail zone (group Io).
- **Connecting out.** `connect(port)` opens a connection that the same I/O thread serves like an accepted one, so requests, notifications and
  responses work the same both ways. `startWithoutListening()` runs the thread with no listening socket, for a process that only connects out, such
  as ngen-view's `AssetClient`. `RpcClient` stays the blocking client for command-line tools.
- **Pacing a sender.** `queuedBytes(connection)` says how much is queued and not yet written, and a drain handler (`setDrainHandler`) runs on the I/O
  thread after a write leaves a connection's queue at or below a threshold. The asset server streams packed data this way within a fixed window.
- **Dispatch** (`RpcEndpoint`). Requests are queued by the I/O thread and run by `drain()` on the thread that owns the data. ngen-view calls it on
  the main thread, where session commands run. Each drain runs calls for at most 2 ms (and at least one call), so a flood can't starve the frame.
  Every call `RpcRegistry::invoke` runs is a detail profiler zone named after its method (group Io). `drain()` says how many calls it ran and
  how many were to methods not marked `reads` (`RpcDrained`), and `setOnQueued` gives a callback the I/O thread calls as it queues each: an
  idle ngen-view sleeps between frames, and wakes for a call, answers it at once, and renders only when it wasn't a read
  (`src/view/README.md`, "Pacing"). A woken thread drains with `drainWoken()`, which goes past the budget while the calls are reads, for at
  most 16 ms (`wokenBudgetNs`): their wake was taken with the first, so the caller wakes itself for any left queued (`RpcDrained::left`).
- **Responders.** A handler gets an `RpcResponder`. It either answers at once, or keeps a copy and completes it later: a screenshot after its
  fence, a capture when its result arrives, a dump when its data is in. The first answer wins. Replies go straight to the I/O thread.

## Adding a method

1. Pick a name `area.verb` (`view.camera.set`, `introspect.record`).
2. Register it with a `RpcMethodDesc`:
   - a one-line summary
   - typed parameters (`Bool`, `Int`, `Float`, `String`, `Vec3`, `Enum` with values, `Array`, `Object`, `Any` for a value the handler checks itself), each required or optional with a
     description (`requiredField`, `optionalField`)
   - a result description
   - `.reads = true` when it only reads (`cvar.get`, `view.status`, `introspect.get`, `view.camera.get`): it changes nothing shown, so an idle
     view answers it without rendering a frame. Unmarked, a call counts as a change and costs an idle view one frame; `rpc.describe` gives
     the flag.
3. Write the handler: parameters are checked before it runs, so it can read them with `get<>()`; one given as `null` is absent, left
   out of the params the handler gets. Answer through the responder; use
   `rpc::appError` with a message for engine failures.
4. If it should also be a console command, add it to the `ConsoleCommands` table beside the method (`console.add(name, method, parser)`), with a parser from
   the script's text to the parameters. Script lines and live calls then run the same code.
5. `rpc.describe` lists the new method automatically.

ngen-view's methods are registered by the layer that owns what they act on: the engine's by domain in `src/view/*commands.cpp` (the
`viewcommands` library, `src/view/README.md`, "Commands"), with `viewdumps.*` for dumps and captures that complete frames later, into a file,
a reply or both; the tools' in `src/tools/toolcommands.*`; the UI's in `src/ui/uicommands.*`.

## Records

Data a process gives for reading is a record, not a method: a name, a description and a producer in an `RpcRecords` table, served by
`introspect.list` and `introspect.get`. Clients show any record without knowing its type. The records and how to add one are in
[`src/introspect/README.md`](../introspect/README.md).

## Calling from the command line

`ngen-introspect` is the command-line client (`list`, `get`, `describe`, `call`); see [`src/introspect/README.md`](../introspect/README.md).

```sh
./ngen-cli introspect list                                   # live endpoints and their records
./ngen-cli introspect describe view                          # methods and schemas
./ngen-cli introspect get view status
./ngen-cli introspect call view introspect.gpuscene          # the joined GPU scene rows
./ngen-cli introspect call view:12345 view.camera.set '{"x": 5.3, "y": 11.3, "z": 1.2, "yaw": -169.8, "pitch": -0.2}'
```

## Log

`RpcEndpoint` answers `log.subscribe`, `log.unsubscribe` and `log.mark` itself, on the I/O thread, and streams the process's log to subscribers as
`log.events` notifications (protocol in [`src/log/README.md`](../log/README.md)). They are not registry methods, so `rpc.describe` doesn't
list them. At exit, `finishLog` sends the last events before `stop` closes the connections.

Engine category events: `RpcListening` (port, discovery file), `RpcConnected` and `RpcDisconnected` (connection id), and a warning
`RpcCallFailed` (method, message, error code) for each call that fails. Calls that work aren't logged: their result goes to the caller.
Failing to listen or to write the discovery file are errors (`RpcListenFailed`, `RpcDiscoveryFailed`).

## Topics

An endpoint's process tells what it changed by its own hand to the connections that asked: a topic is a notification's method name, and a
client subscribes to the topics it wants. `RpcEndpoint` answers these itself, on the I/O thread, as it answers the log's (`RpcTopics`,
`rpctopics.*`); they are not registry methods, so `rpc.describe` doesn't list them:

- `rpc.subscribe {topics: [string]}` answers `{topics}`, the connection's topics after it;
- `rpc.unsubscribe {topics?}` answers the same, every topic dropped when `topics` is absent; a closed connection drops its topics;
- `rpc.subscriptions` answers `{connections: [{connection, topics}], published: {topic: count}}`.

`RpcEndpoint::publish(topic, params)` sends the notification to every connection subscribed to the topic, from any thread, and says to how
many. The log has `RpcSubscribed` and `RpcUnsubscribed`, not each notification. ngen-view's topics (`view.selection.changed`,
`view.gizmo.released`) are how the editor hosting it hears what changed there (`src/view/README.md`, "Notices"). The asset server answers
the same three methods through `RpcTopics` on its own `RpcServer`; its topic `asset.activity` carries each step an asset takes there
(`src/asset/README.md`, "Each asset's steps").

## Known gaps

- Loopback only, no authentication: any local process can drive an endpoint.
- Records are polled: a topic tells what changed, not a record's new value.
- Bulk results (screenshots, captures) travel as base64 or as files, not yet as attachments.
- `--no-rpc` turns ngen-view's endpoint off. It's compiled out of `gamerelease` (`NGEN_INTROSPECTION`).
