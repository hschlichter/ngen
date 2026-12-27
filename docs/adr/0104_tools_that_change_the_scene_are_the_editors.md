# 104. The tools that change the scene are the editor's; ngen-view keeps the windows that show what the runtime does

Date: 2026-12-22

## Status

Accepted

Supersedes the view-side *Author* flow of [ADR 101](0101_editor_authors_attributes_where_their_strongest_opinion_is.md): the view no longer
keeps per-root LOD overrides or sends them to the editor. ADR 101's rule, an attribute is authored where its strongest opinion is, stays.

Camera bookmarks (`view.camera.bookmark*`, named below) are gone since [ADR 113](0113_viewpoints_are_camera_prims_the_editor_authors.md): the
editor's Camera pane adds and removes the scene's `Camera` prims instead.

## Context

The editor hosts an ngen-view in its 3D View pane ([ADR 99](0099_editors_3d_view_is_a_hosted_view_sharing_frames_as_pixels.md)). The view drew
its own menu bar, status bar and windows in the image, in the editor's style, with shortcuts of its own, and its windows held the tools:
thresholds and radii tuned as the view's overrides and sent to the editor with *Author*, a variant combo redirected to the editor, the gizmo
tool in its Edit menu. Henrik found it unintuitive (2026-12-22): where the editor stops and the view starts couldn't be seen, and a lot of
code existed only to carry tuning from the view to the editor. [plan_editor_tools.md](../plan_editor_tools.md) is the plan.

## Decision

Decided by Henrik on 2026-12-22, as recommended, on a branch to see how it feels; merged into main with the branch.

- **The rule: inside the 3D View's image is the running engine, for debugging; outside it is the editor**, which edits the scene and manages
  the project. Every tool that changes the scene is an editor pane: LOD and Streaming (the scene's heuristics, edited as attributes),
  Properties (variants), the gizmo tool (the toolbar). The view keeps the windows that show what the runtime does, its LOD and Streaming windows
  read-only, and its debug settings.
- **No tuning preview**: a threshold is authored on Enter and shows when its layer is repacked. The view's per-root overrides go entirely.
- **Gizmos only with an editor**: a view not attached to one draws none; the editor sets the tool (`view.gizmo.tool`).
- **The World window** (once Hierarchy) debugs the composed World, not the USD stage the Scene pane edits; it keeps the view's load rules.
- **Camera in both**: the view keeps its window; the editor's Camera pane drives the hosted view's camera and bookmarks over its methods.
- **Assets is first class in the editor**, on the asset server itself (a `packs` record listing the tasks); the view keeps its Assets
  window on its own client.
- **The boundary is visible**: the hosted view draws in a darker style, no menu bar, no status bar, and takes no window shortcut; its windows
  open from the 3D View pane's own line (at first the editor's Debug menu), its status is in the editor's status line, and its image is
  framed in its colour.
- Rejected:
  - the editor showing the view's live LOD and streaming numbers, read from its records: a second copy of the windows over JSON;
  - a tuning preview through the view's overrides: keeps the override path the change removes;
  - the menu bar in the app shell for every tool: deferred until this has settled;
  - a darker theme alone: the menus, status bar and shortcuts would still cross the boundary.

## Consequences

- Easier: one place to edit the scene; the view's tools library loses the override, author and redirect paths; an agent drives the hosted
  view through the editor (`editor.tool`, the `hostedview` record) or the view's own methods.
- Harder: tuning waits for the repack, about 350 ms on the stream world, where an override showed at once; the LOD and Streaming panes list
  what the editor has loaded, not what the view streams; the Camera pane and the 3D View's buttons depend on the hosted view answering.

## Verification

- Editor: `EditorStage::heuristics`, `EditorPanes::drawHeuristics`, `drawCamera`, `drawAssets`, `drawMenuBar`, `drawViewStatus`
  (`src/editor/editorpanes.cpp`, `editortoolpanes.cpp`); `ViewControls`, `EditorAssets`; `registerEditorToolCommands`.
- Asset server: `AssetServer::packsRecord`, `taskState`.
- View: see `src/view/README.md` and `src/tools/README.md` for `view.gizmo.tool`, `view.ui.windows`, `view.ui.window`, `view.status`,
  `view.camera.bookmark*`, the World window and the hosted style.
- App shell: Below panes with the same `under` are tabs in one node (`PaneSet::dockOpenedPanes`).
- Checked on `assets/layered` and the stream world (the plan's Results): the tool set and drawn, a debug window opened, Ctrl+S taken by no
  view window, the heuristics listed (2 and 6,700), a threshold edited showing in the view 411 ms later and undone, a repack in the `packs`
  record.
- Differs from the plan: the heuristics are read on the stage's thread after an open or a load, as a full read on the stream world takes
  250 to 360 ms; the pane's title is not changed, its line and the image's border carry the view's colour.
