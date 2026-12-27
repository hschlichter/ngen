# Editor Console pane: the log easier to read, and the command line a REPL

**Status. Landed.** Built on the branch `editor-tools`, merged into main with it (#26).

## Current state
- `EditorPanes::drawConsole` (`src/editor/editortoolpanes.cpp`) over `EditorConsole` (`editorconsole.*`): a toolbar of three checkboxes
  (editor, view, asset server, each with its pid), a severity combo, a text filter and Clear; then the lines, each `time  source pid
  Category/Type  text` drawn with `SameLine`, so the columns don't line up; then the command line.
- Most lines are noise: every RPC call to the editor logs `RpcConnected` and `RpcDisconnected` (an agent's `introspect get` is two lines).
- A command and its answer are two ordinary lines (`ConsoleCommand`, `ConsoleAnswered`), the answer as one line of JSON.
- Lines can't be selected or copied; an event's fields aren't kept (`EditorConsole::Line` has none), so what a record would show isn't
  reachable from here. The text filter is case-sensitive.
- ngen-introspect's Log pane and ngen-code's views use `uiwidgets::TextView` (monospace rows, a drag or Shift-click selects, Ctrl+C copies);
  the Console doesn't.

## Scope
- In: the toolbar, the lines' layout and colours, hiding the connection churn, selecting and copying lines, a selected line's details
  (its fields), the command line's prompt, completion and answers.
- Out: a log view widget shared with ngen-introspect's Log pane (see Deferred); the view's console commands (the view has no method that
  runs one: a known gap in the editor's README); saving the log to a file (`ngen-cli introspect log --output` does that).

## Decisions to make
1. **Connection churn**: hide `RpcConnected` and `RpcDisconnected` unless a *Connections* toggle is on. I lean yes: they are most of the
   lines, and the endpoint's `rpc` record has the connections.
2. **Lines as a `TextView`** (monospace rows, aligned columns, selection and copy, as introspect and ngen-code), or a table in the
   proportional font. I lean `TextView`: the columns line up by character, copying comes with it, and the three log views behave the same.
3. **A selected line's details**: keep each event's `fields` and show the selected line's under the list (its fields as name = value,
   its process, category, type, name, full time). I lean yes: the fields are where a log event's numbers are (`ms`, `opinions`, `layers`).
4. **Command completion**: Tab completes a command's name from the editor's console commands (`ConsoleCommands::names`), a list under the
   line shows the matches with their help. I lean yes: `help` is the only way to find a command now.

## Steps
1. `EditorConsole::Line` gains `fields` (JSON) from the event; `run` keeps the command's line and its answer together (`Line::answerTo`, the
   command's seq), so the pane draws them as a pair.
2. Toolbar (one line, wrapping when narrow): a toggle chip per process in its colour (editor neutral, view the hosted view's teal, asset
   server the asset colour) with its pid, struck through and dim while not connected (tooltip: lines received, or why not); toggle chips
   *Warnings N* and *Errors N* (counts of the lines kept) that show only those; *Connections* (decision 1); the filter, case ignored,
   matching text, type, name and category; at the right, Follow (on while scrolled to the bottom) and Clear as icon buttons.
3. Lines (`uiwidgets::TextView`, monospace): `HH:MM:SS.mmm`, a bar in the process's colour, a severity mark (none, a yellow triangle, a red
   dot), `Category/Type` dim and padded, then the text; a warning's text yellow, an error's red. A command is `> line` in the accent with
   its answer under it, indented, an error's in red and a JSON answer pretty-printed over as many rows as it takes (the first 20 rows, then
   "N more rows"). Selection and Ctrl+C copy the selected lines as the list shows them.
4. Details (decision 3): under the list, the selected line's time with the date, process, severity, `Category/Type`, name and fields; a
   *Copy as JSON* button. Hidden while nothing is selected.
5. Command line: a `>` prompt in the accent, the hint; Tab completes (decision 4), Up and Down go through the commands run as now, Escape
   clears. When the list is scrolled up, a "N new lines" button over its bottom edge jumps down.
6. Docs: `src/editor/README.md`'s Console bullet; `src/uiwidgets/README.md` if `TextView` gains anything.

## Visibility
- Records: `console` gains `shown` (the lines the filters let through), the filters (processes, severities, connections, text) and
  `follow`, so an agent sees what a person sees.
- RPC: `editor.console {line}` unchanged; none added.
- UI: the Console pane.

## Verification
- On `assets/layered`, after `select /World/ModelA`, `nosuch` and an agent's three `introspect get` calls: a screenshot shows no
  `RpcConnected` lines with Connections off and six with it on, the command and its answer as a pair (the JSON answer over several rows),
  `nosuch`'s answer in red, and the columns aligned.
- *Warnings* with the layered scene's composition messages shows only them, and its count matches `rg -c warning` over the run's log.
- Selecting two lines and Ctrl+C puts those two lines on the clipboard (`ImGui::GetClipboardText` logged in a script run).
- A selected `EditsApplied` line shows its `opinions`, `layers` and `ms` fields.
- The `console` record's `shown` and filters match the screenshot.

## Deferred / follow-ups
- One log view for the editor's Console and ngen-introspect's Log pane (`uiwidgets`): when a third tool needs a log view, or the two drift.
- Running the hosted view's console commands from here: when the view gets a method that runs a console line.

## Where the code differs

- **Severities are three including chips** (`N info`, `N warnings`, `N errors`, all on), not two that show only their own: each works like
  the process chips, and errors only is two clicks.
- **The type column is the type alone** (`SelectionChanged`), not `Category/Type`: with the category it was 26 characters wide and left the
  text little room in a 850 px pane. The category is in the details, and the filter matches it.
- **The process is named in its colour** in a column, not shown as a bar: a bar's colour alone doesn't say which process.
- **A command is marked as its answer is**, so a failed command shows a red dot on its own row.
- **The pane shows the lines in time order**, not as they arrive: the asset server sends its earlier lines when subscribed to, and they sat
  under the editor's later ones. `EditorConsole` keeps arrival order; the pane inserts by time, as ngen-introspect's Log pane merges.
- **`console.view {…}` and `console-view`** were added (the plan said no RPC): without them the filters, selection and copy were a person's
  only, against the runtime-access rule, and they couldn't be checked headless. The `console` record's `pane` has the selected events and
  the last copy for the same reason. A selection asked for over RPC scrolls to it and stops following.
- **`TextView`** gained a size for `begin` and `CopyMenu`, naming the right click's copies (the console's rows have no location).
- **Icons** `Follow` and `Clear` were added for the toolbar's two buttons.
- **The details are a framed panel under a splitter** (asked for after the first look): a darker panel with a border, and a line with a
  grip between it and the list; dragging the splitter sets its height (`detailsHeight` in the record and `console.view`), a double click
  gives it its first height (a header and three fields), and the list keeps four rows.
- **The details stay open while nothing is selected** (with a hint), and close with their cross or the toolbar's Details button
  (`details` in the record and `console.view`): opening them on the first click shrank the list under the mouse, and the held button then
  extended the selection to the row that moved under it, which blinked and selected several lines. For the same reason a click on a row
  stops Follow (new lines scrolled the list under a held button), and only scrolling back to the bottom, not being there, starts it again.
- Checked on `assets/layered`: commands and answers paired (a JSON answer over rows, `nosuch` red with a red mark), connection lines hidden
  (19 counted) and shown (`connections` on), errors only, a text filter, two rows copied as lines and as JSON, one `EditsDiscarded` line's
  fields in the details, "N new lines" while scrolled up, follow again, the asset server's earlier lines first. Not checked: Tab completion
  and its list (nothing types into a headless editor), and a mouse selection (the same `TextView` as ngen-code's).
