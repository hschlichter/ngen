# 97. Every tool in the app shell answers the same names: `app.*` for its window, `introspect.record` for a record at a frame

Date: 2026-12-21

## Status

Accepted

## Context

With the app shell ([ADR 96](0096_tools_in_an_app_shell_with_shared_widgets.md)), the panes, the layout, back and forward, screenshots and
records taken at a frame are the shell's, in every tool. `ngen-code` had them under its own prefix: `code.pane`, `code.layout.reset`,
`code.screenshot`, `code.record`, `code.history.back` and `code.history.forward`, with the panes, the layout and the history as fields of
`code.canvas`. Every process already answers `rpc.describe`, `rpc.ping`, `rpc.version`, `introspect.list` and `introspect.get`, and
ngen-view takes a record at a frame with `introspect.record`. An agent that drives one tool's window should drive the next one's the same
way.

## Decision

Decided with Henrik on 2026-12-21, as recommended ([plan_tool_ui.md](../plan_tool_ui.md), decision 3).

- **The window's methods and record are `app.*`** in every tool on the shell: `app.pane {name, open?}`, `app.layout.reset`,
  `app.screenshot {path}`, `app.history.back`, `app.history.forward`, and the record `app.window` (the window, the panes, the layout file and
  whether it was restored, the history, the script's clock).
- **A record at a frame keeps ngen-view's name and line**: `introspect.record {name, path?}` appends
  `{record, requested_frame, frame, ts_ns, value}`, as ngen-view writes it; without a path the shell logs the record.
- **`ngen-code`'s names are renamed, with no aliases.** `code.canvas` loses the panes, the layout and the history. The console words stay:
  `pane`, `layout-reset`, `screenshot`, `record`, `go-back`, `go-forward`, so scripts run unchanged.
- **The window's log events are the shell's**, in category `Engine`: `LayoutRestored`, `LayoutSaved`, `Record`, `RecordWritten`,
  `ScreenshotWritten`, in place of `ngen-code`'s `CodeLayoutRestored`, `CodeLayoutSaved` and `CodeRecord`.

Rejected:

- The shell registering the window's methods under each tool's prefix (`code.pane`, `introspect.pane`): each tool's names would differ for
  the same thing.
- Keeping the old `code.*` names as aliases: two names for one method, in a tool with no outside callers yet.

## Consequences

- Easier: one set of names drives any tool's window; `ngen-introspect` answers them from its first version.
- Easier: a script's records read the same from every process.
- Harder: RPC callers of the old `code.*` names break. Console scripts do not.
- Harder: `app.*` is one namespace for every tool, so a tool's own window method must not take an `app.` name.

## Verification

- `src/appshell/shellcommands.cpp`: `app.window`, `app.pane`, `app.layout.reset`, `app.screenshot`, `app.history.back`,
  `app.history.forward`, `introspect.record`, and the console words. `src/view/viewcommands.cpp`: ngen-view's `introspect.record`, the same
  line.
- `src/code/codecommands.cpp`: none of the six old methods; `code.canvas` without `panes`, `layout`, `history` or the open flags.
- Checked headless: `ngen-code`'s scripts ran with the same console words before and after; `ngen-introspect call introspect app.pane
  '{"name":"log","open":false}'` closed its Log pane, and an unknown name failed listing `Processes, Record, Log`.
- Differs from plan: `introspect.record`'s path is optional (none logs the record), as `code.record`'s was; ngen-view's still needs one.
