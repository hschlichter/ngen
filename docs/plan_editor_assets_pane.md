# Editor Assets pane: every asset's way through the asset server, as it happens

**Status. Landed.**

## Current state
- `EditorPanes::drawAssets` (`src/editor/editortoolpanes.cpp`) over `EditorAssets` (`editorassets.*`), which polls the asset server's records:
  `status` and `packs` twice a second, `requests` and `cache` while their tab is shown. Three tabs:
  - Packing: the running, queued and last 200 finished pack tasks, as three tables.
  - Requests: requests by number (`client`, asset count, sent, held, failed).
  - Cache: every packed asset, with Repack.
- What happens to an asset between a request and its arrival (requested, already in progress, up to date, queued, packing, packed or
  failed, sent or held, its source changed) is only in the server's log, as untyped text lines (`Asset/Message`, `server/assetlog.h`).
  No record has it per asset, and an asset answered from the cache (most of them) shows nowhere in the pane.
- A client is a connection number (`client 3`): the server doesn't know which process it is.
- The pane is polled: a pack shorter than half a second can come and go between two reads.
- ngen-view's Assets window shows the client's side (each id it requested, how it arrived); this pane is the server's side.

## Scope
- In:
  - The server keeps each asset's state and its last transitions, readable as a record.
  - The server pushes each transition as it happens.
  - Clients say who they are.
  - The pane becomes a live list of the assets with a selected asset's timeline, plus a design pass on the pane and its Cache tab.
- Out:
  - The view's side of an asset (its Assets window keeps it).
  - Typing the server's log lines as events (see Deferred).
  - A pane that drives packing beyond Repack.

## Decisions

Locked with Henrik on 2026-12-23 ("Go" on the four leanings below); recorded in [ADR 107](adr/0107_asset_server_tells_each_assets_steps_on_a_topic.md).

1. **How the pane hears of a transition.**
   - (a) A topic, `asset.activity`, that the server publishes for each one (`RpcEndpoint::publish`; the editor already subscribes to
     the view's topics), with an `assets` record to fill the pane when it connects.
   - (b) Typed log events (`AssetQueued`, `AssetPacked`, …) that the pane rebuilds the state from, through the log subscription the
     Console already has.
   - (c) Polling a new `assets` record faster.

   I lean (a). A topic is how a process tells what changed, and the record holds the state, so the log stays flow and messages
   (`src/log/README.md`). Polling the whole record for every change is heavy at Sponza's 1,200 assets. Polling also misses short states.
2. **The pane's tabs.** Activity (the live list) and Cache. The Requests tab goes:
   - a request's number, client and outcome are in each asset's timeline;
   - the `requests` record stays for agents.

   I lean this way. The alternative is keeping Requests as a third tab.
3. **The list's order.**
   - Newest activity first: what is happening now is always at the top.
   - First seen first: rows stay put and new assets append, as in a log.

   I lean newest first, with the order held still while the mouse is over the list, so a row doesn't move from under a click. A row
   that changed in the last second is tinted, so a change lower down still shows.
4. **Clients by name.** `AssetClient` sends `asset.hello {process, pid}` once it connects; the server keeps the name per connection
   (`clients` record, the timelines, the pane: `ngen-view 3180965`, `ngen-editor 3176150`). I lean yes. A connection number tells a person
   nothing, and the alternative, matching connections to processes by port, needs every client's endpoint.

## Steps
1. **Server: each asset's state** (`src/asset/server/assetserver.*`).
   - An `AssetActivity` per id seen since the server started:
     - its state: `requested`, `waiting` (on another request's pack), `queued`, `packing`, `up to date`, `packed`, `failed`, `held`,
       `sent`, `changed`;
     - its packer, the clients holding it, its size and hash;
     - its last 32 transitions: each with time, state, connection, request, the client's name and detail (`ms`, `bytes`, the error, the
       files changed).
   - Updated where the log lines are written today: `subscribe`, the cache check, `taskState`, the pack's end, delivery, held answers,
     `AssetChanged`.
   - The `assets` record holds every id with its state and its transitions (`{assets: [...], seq}`, capped at 20,000 ids).
   - The topic `asset.activity {seq, id, state, connection, request, detail}` carries each transition.
2. **Clients name themselves** (`src/asset/assetclient.*`, the server).
   - `asset.hello {process, pid}` is sent once connected, and answers `{connection}`.
   - The `clients` record gains `process` and `pid`. ngen-view, the editor, `ngen-worldcheck` and the packers' test clients send it.
3. **Editor: the live list** (`editorassets.*`).
   - Subscribes to `asset.activity`, then reads `assets` once. Transitions with a `seq` at or below the record's are dropped.
   - Keeps the per-id state on the main thread.
   - Reconnects as today.
   - Polls `status` and `clients` twice a second, and `cache` while the Cache tab or a selected asset's details show; stops polling `packs`
     and `requests`.
4. **Pane: Activity tab** (`editortoolpanes.cpp`).
   - Header:
     - the server (pid, port, a dot while connected);
     - the clients as chips (name, assets received);
     - state chips with counts that filter (packing, queued, failed, packed, up to date, sent; as in the Console);
     - a filter, case ignored.
   - Table, one row per asset:
     - an icon by kind: shader, layer, a layer's sub-asset (its `#path`, the file dim before it), texture;
     - the id;
     - the state as a coloured chip (packing in the accent, queued dim, packed in the added colour, failed in red);
     - the client;
     - the packer;
     - the time (the pack's ms, or how long it has waited);
     - the size;
     - how long ago.
   - A selected asset's details sit under a splitter, as in the Console:
     - its timeline, newest first, as the list is (time, state, client, request, detail);
     - its inputs from the cache record;
     - Repack and Copy id.
5. **Pane: Cache tab**: the same table style (icon, id, packer, size, inputs, packed when) and the same details for the selected one.
6. **Docs.**
   - `src/asset/README.md`: the record, the topic, `asset.hello`.
   - `src/editor/README.md`: the pane.
   - `src/rpc/README.md`'s list of topics.
   - `REFERENCE.md` and `GLOSSARY.md` (*asset activity*, if the term is used).

## Visibility
- Records:
  - the server's `assets` (new), and `clients` (`process`, `pid`);
  - the editor's `assetserver` record gains the pane's filters, the rows shown and the selected asset.
- RPC:
  - `asset.hello` and the topic `asset.activity`;
  - `assets.view {states?, text?, select?}` in the editor sets the pane's filters and selection, as `console.view` does, with a console
    command `assets-view`.
- UI: the Assets pane (Activity and Cache).

## Verification
- On `assets/layered`, after the editor starts:
  - the Activity tab lists the 48 assets the view requested;
  - each shows `up to date` then `sent`, with client `ngen-view <pid>`;
  - the `assets` record has the same 48 ids and states.
- `assets.repack` of `assets/layered/base.usda`: its row goes `queued`, `packing`, `packed`, `sent`, and its timeline shows the four
  transitions with the pack's ms. The pane shows each within a frame of the topic's notification (the `assetserver` record's
  transitions received match the server's `seq`).
- A held answer (`ngen-asset-server --delay=<pattern>`) shows `held` until it is released.
- An edit to `base.usda`'s file on disk shows `changed`, then the view's new request.
- `rpc.subscriptions` on the server lists the editor's connection with `asset.activity`. The `clients` record names `ngen-view` and
  `ngen-editor`.
- On Sponza (1,200 assets), the pane's draw stays under 2 ms (`zones` record) and no transition is dropped (the pane's count of
  transitions equals the server's `seq`).

## Deferred / follow-ups
- Typed log events for the server's lines (`AssetPacked {ms, bytes, hash}` in place of `Asset/Message` text): when a log reader needs to
  filter by them, or the Console's view of the server is to read better.
- Grouping a layer's sub-assets under their file in the list: when a layer pack's hundreds of sub-assets crowd the list (Sponza).

## Outcome

Landed as planned, with these differences:

- The details list an asset's steps newest first. Newest last needed the list scrolled to its end, and ImGui's scroll range came out a row
  short for a table in a child window; newest first also reads as the list above does.
- The client chips come from the server's `clients` record, read with `status`: only connected clients that named themselves, with the assets
  each received and those waiting to stream. Derived from the assets' last clients, a closed view stayed listed.
- The chips filter by kind (in progress, failed, changed, packed, from the cache), each asset in one, rather than by every state.
- No icon by asset kind: a sub-asset's file is dim before its `#path` instead, which tells the kinds apart well enough.
- A step keeps the client's name from when it was taken, so a closed client's steps still name it.
- `assets/sponzacopy` has 170 assets, not the 1,200 the plan guessed. With 218 assets listed the editor's frame took 0.4 ms (`app.window`),
  and the editor's newest `seq` equalled the server's (1442): the record covered up to 492, the topic the 950 after.
- The server's `cache` record is kept on the editor's main thread, indexed by id, and never copied per frame. First it was in the snapshot the
  pane and the toolbar copied every frame: once an asset was selected (which reads the cache), the editor's frame went from 0.5 ms to 5.3 ms
  on Sponza and stayed there, and the hosted view waited for it (`HostWaitForTurn`). Now it is 0.4 ms with an asset selected or the Cache
  tab shown.
