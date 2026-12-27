# 111. The editor starts an asset server at its start when its directory has none, and never stops it

Date: 2026-12-26

## Status

Accepted

Supersedes the part of [ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md) that rejected the editor starting an
asset server.

## Context

The editor hosts an ngen-view in its 3D View pane ([ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)), and a view
exits at its start when no asset server runs in its working directory. ADR 99 rejected the editor starting one: the asset server was to be
started as for any view, by hand or by `./ngen-cli asset-server`. An editor opened in a directory without one then showed a 3D View whose
view had exited, with nothing in the editor saying how to get one, and the Assets pane had no server to show.

## Decision

Made on 2026-12-26 (commit `483a836`).

- **At its start, when `.ngen-discovery/` lists no asset server, the editor starts one** (`EditorAssets::startServerIfNone`): the
  `ngen-asset-server` beside the editor's own binary, in the editor's working directory, its output in `.ngen-editor/asset-server.log`. The
  directory is what names the assets, so the server is the directory's, not the editor's.
- **It outlives the editor**: it runs in a session of its own (`ChildProcess`) and the editor never stops it, as one started by hand runs
  on; the next editor or view in the directory uses it.
- **The hosted view waits for it**: the view starts once the editor is connected to the server it started. The wait ends when the server
  ends or after 60 s, and the Processes pane says why.
- **Only at the editor's start**: a server that stops while the editor runs is not started again; the editor connects when one is started
  by hand, and *Reconnect* brings the view back.
- Rejected:
  - starting it by hand only (ADR 99): an editor opened in a fresh directory showed a view that had exited;
  - stopping it when the editor ends: the server is the directory's, and other tools may use it;
  - starting it again whenever it stops: a server that keeps failing would be restarted in a loop, and one stopped by hand on purpose would
    come back.

## Consequences

- Easier: `./ngen-cli editor <scene>` works in any directory with scenes; the Assets pane and the 3D View have a server from the start.
- Harder: a server the editor started keeps running after it ends, and must be stopped by pid when the next run needs a rebuilt one; the
  hosted view starts a few seconds later on a first run, while the server starts.

## Verification

- Sources: commit `483a836`; [ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md).
- Code: `EditorAssets::startServerIfNone`, `serverStarting` (`src/editor/editorassets.*`); the `assetserver` record's `startedPid` and
  `startError`; the events `AssetServerStarted`, `AssetServerEnded`, `AssetServerStartTimeout` and `AssetServerStartFailed`;
  `src/apps/editor.cpp`; the Processes pane's reason (`src/editor/editorprocesses.cpp`).
- Documented in `src/editor/README.md`, "The asset server".
