# 107. The asset server keeps each asset's steps in a record and tells them on a topic; clients name themselves

Date: 2026-12-23

## Status

Accepted

## Context

What the asset server did with an asset (asked for, waiting on another request's pack, checking the cache, packing, up to date, packed or
failed, streamed, sent, held, its sources changed) was only in its log, as untyped `Asset/Message` lines. Its records held other cuts: the
`packs` record kept the running and queued pack tasks and the last 200 that ran a packer or failed, and `requests` kept requests by number.
An asset the cache answered, which is most of them, showed in no record. ngen-editor's Assets pane polled `packs` twice a second, so a pack
shorter than half a second could come and go between two reads. A client was a connection number. The engine already had topics for a
process to push what changed ([ADR 105](0105_view_knows_no_editor_editor_subscribes_to_its_hosted_view.md)), on `RpcEndpoint`; the asset server
runs its own `RpcServer`.

## Decision

Decided with Henrik on 2026-12-23 ([plan_editor_assets_pane.md](../plan_editor_assets_pane.md)).

- **The server keeps each asset's steps.** Every asset id asked for since it started (up to 20,000) has its state (its last step), its last
  pack's outcome, packer and size, and its last 32 steps, each numbered in one server-wide `seq` with its time, client, request and detail.
  The `assets` record gives them.
- **It publishes each step on `asset.activity`**, under the lock that numbers it, so subscribers receive steps in `seq` order. A client
  subscribes, then reads the record, and drops the steps the record already had. The server answers `rpc.subscribe` through `RpcTopics` on
  its `RpcServer`, as an endpoint does.
- **Clients name themselves** with `asset.hello {process, pid}`, first on the connection; `AssetClient::connect` takes the program's name. The
  name is kept in each step, so a closed client's steps still say who it was.
- **The editor's Assets pane is built on them**: a live list of the assets and a selected asset's steps, in place of the polled Packing and
  Requests tabs.
- Rejected:
  - typed log events (`AssetPacked {ms, bytes, hash}`) rebuilt into state by the pane: the log is flow and messages, data is a record
    (`src/log/README.md`), and a client that connects late would have to replay the log to know an asset's state;
  - polling a fuller record faster: at Sponza's hundreds of assets every read sends all of them, and short states still fall between reads;
  - matching connections to processes by port: it needs every client's endpoint, and packers' test clients have none.

## Consequences

- Easier:
  - a person or an agent sees every asset's way through the server as it happens, cache hits included, and by which client;
  - `packs` and `requests` stay for agents, but no pane polls them.
- Harder:
  - every step costs a notification per subscriber: on Sponza's load, 950 steps for 170 assets;
  - the server holds up to 20,000 assets' steps in memory while it runs;
  - an asset server built before the change answers neither `asset.hello` nor `asset.activity`: the pane stays empty until it is restarted.

## Verification

- Sources: [plan_editor_assets_pane.md](../plan_editor_assets_pane.md); ADR 105.
- Code:
  - `AssetServer::activityStep`, `stepJson`, `assetsRecord`, the `asset.hello` branch of `onMessage` (`src/asset/server/assetserver.cpp`);
    the steps are taken in `subscribe`, its pack job, `pack`, `deliver`, `pump` and `onFilesChanged`;
  - `AssetClient::connect` (`src/asset/assetclient.cpp`);
  - `EditorAssets::update`, `apply`, `kindOf` (`src/editor/editorassets.cpp`); `EditorPanes::drawAssets` (`src/editor/editortoolpanes.cpp`).
- Checked on `assets/layered` and `assets/sponzacopy` in the editor:
  - the editor's newest `seq` equaled the server's (1442), the record covering up to 492 and the topic the 950 after;
  - a delayed repack showed `queued`, `checking`, `packing`, `packed`, `delayed`, `streaming`, `sent`;
  - a missing file showed `failed: no such file`;
  - a changed file showed `changed`, then the view's new request.
- Differs from plan: the details list the steps newest first, as the list does (the plan had newest last), and the client chips come from the
  server's `clients` record (connected clients only) rather than from the assets' last clients.
