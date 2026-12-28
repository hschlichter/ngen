# ngen

Read and follow these shared instructions before starting:
- ~/.agents/instructions/response-style.md
- ~/.agents/instructions/working-style.md
- ~/.agents/instructions/tools.md
- ~/.agents/instructions/git.md

The rest of this file is specific to ngen. Where it differs from a shared instruction or skill, this file wins.

## Questions are not action items

When I ask a question about the codebase (e.g. "why is X done this way?", "shouldn't this be Y?"), 
do the following:

1. **Answer the question directly** — explain the reasoning, trade-offs, or history behind the current approach.
2. **If you see a better approach**, describe it briefly and explain the pros/cons.
3. **Do NOT start implementing changes** unless I explicitly say something like "go ahead", "fix it", "implement that", or "make the change".

Questions that start with "Why", "Shouldn't", "Is this correct", "What's the difference", "Does this make sense" 
are analysis requests — treat them as discussion, not action items.

## Tools

For searching this codebase, prefer the agent's built-in search tools (Claude Code's `Grep` and `Glob`) where it has them. The shell rule
(`rg` and `fd`, never `grep` or `find`) is in the shared `tools.md`.

## Markdown style

When writing prose-heavy markdown (design docs, READMEs, CONCEPTS, long-form
explanations), hard-wrap lines at ~160 columns rather than one long line per
paragraph. Keep code blocks, tables, and link-heavy lines unwrapped — those
break if wrapped.     

## Runtime access and visibility

ngen is a learning and platform-building exercise as much as an engine. Two requirements hold for every change, planned or not:

1. **Everything is reachable at runtime by an agent.** State is readable as records, and behaviour is drivable through RPC methods and console
   commands. A setting that only a launch flag or a constant in code reaches is a gap.
2. **Everything is visible to a human in the UI.** A window, view or overlay shows what a part of the engine does and holds, so it can be
   understood, learned and debugged, and says where in the engine's flow it sits.

When proposing or finishing a change, say what records, RPC methods, console commands and windows it adds or changes. A gap is named, not left silent.
A change says where in the engine's flow it sits in its library's README.
Each vertical slice step on the roadmap ends with a visibility pass over what it touched.

## Plan documents

Feature work starts with a plan in `docs/plan_<topic>.md` (snake_case). One plan per feature; cross-reference
shared work between plans instead of combining them. `docs/README.md` is the index — add new plans to it and
update status annotations there when a plan lands or is superseded. The `new-plan` skill
(`.claude/skills/new-plan/SKILL.md`) covers the file mechanics for creating, landing, and superseding plans.

Every plan has, in order:

1. **Status header** — first line after the title: `**Status. Draft | In progress | Landed | Superseded by <doc>.**`
   Update it when the state changes. When a plan is superseded, keep it and mark it — it is a record of the
   path not taken.
2. **Current state** — short; assume the reader knows the engine, link rather than re-explain.
3. **Scope** — explicit In and Out lists. Deferred items go in a "Deferred / follow-ups" section at the end,
   ideally with the condition that would trigger them.
4. **Steps** — concrete: name the files, sketch the real structs/signatures. Prefer a short sequential step
   list sized to one iteration; use phases only when each phase ships something observable on its own.
5. **Visibility** — what the change adds or changes for runtime access and for the UI ("Runtime access and visibility" above):
   records, RPC methods and console commands, and the window, view or overlay that shows it. "None" is stated with its reason, never
   left out.
6. **Verification** — observable, binary criteria: log events to check, byte-identical outputs, what a
   test scene should show, and the records and windows from Visibility. "Compiles" is not a criterion.

Decisions in plans: when there are meaningful alternatives, list them with trade-offs and a recommendation
("I lean X because …; pushback welcome"). Lock decisions explicitly with the why; put genuinely unresolved
items in an "Open questions" section instead of picking silently.

## Architecture decision records

`docs/adr/` holds the architecture decisions, one per file in Michael Nygard's format (Status, Context, Decision,
Consequences, plus Verification: sources, code references, where the code differs from the plan), numbered in the
order they were made: `NNNN_snake_case_title.md`. When a plan that makes an architecture decision lands, add its
record and a row in `docs/adr/README.md`. A decision that replaces an earlier one gets a new record ("Supersedes N");
the old record is kept, its status changed to "Superseded by N". Read the relevant records before proposing to change
a decision they cover.

The shared `adr` skill applies to writing records, with one exception: ngen keeps replaced records. Where the skill says
to delete a replaced record, set its status to "Superseded by N" instead, and keep its row in the log. The new record
says "Supersedes N" under its status, in place of the skill's "Replaces ADR N … last version at `<hash>`" line.

## C++ style

- C++23.
- Never compress code for compactness: one statement per line, full braces on every control-flow block, no
  single-line `if (cond) stmt;`, no column-aligned assignments or comments, no multiple statements per line.
  This applies to code sketches in chat and design docs too, not just files — if code looks long when written
  honestly, that's information; don't paper over complexity with formatting.
- Match the surrounding code's idiom, naming, and comment density.
- Mechanical formatting is `./_out/ngen-build -p <platform> -c <config> format`'s job (clang-format) — don't
  hand-format against it.

## Comments and documentation

- Code comments (C++, shaders, `build.cpp`) never reference `docs/` — no plan names, no "see plan_x.md", no "stage N".
  Say the fact in the comment, or point to the library's README.
- Documentation that outlives a plan lives in a `README.md` inside the library it describes (`src/rhi/README.md`,
  `src/renderer/README.md`). When a change alters a library's design or rules, update that README in the same change.
- The root `README.md` links the library READMEs. `docs/` is plans and design history: plans may reference code, code
  and library READMEs do not reference plans.
- README assets (screenshots) live in `screenshots/`, not `docs/`.
- `GLOSSARY.md` in the root defines the engine's terms and lists the words that mean different things in different libraries (*level*,
  *pack*, *slot*, *group*, *view*, …). Read it when a term is unclear before guessing from one library's use of it.
- When a change introduces or renames a term, add or update its entry in `GLOSSARY.md` in the same change.

## File naming
- No snake_case in filenames. Use lowercase concatenated names (e.g. `sceneloader.cpp`, `devicevulkan.h`).
- Platform-specific files put the platform as the last part of the name (e.g. `devicevulkan`, `swapchainvulkan`).
- These rules apply to source files. Docs under `docs/` use snake_case (e.g. `plan_usd_lights.md`).

## Folder structure
- All source code lives under `src/`.
- `src/rhi/` — backend-agnostic RHI interfaces. Principles and integrator contract in `src/rhi/README.md`; read it before touching the interface.
- `src/rhi/vulkan/` — Vulkan backend implementation. Additional backends go in sibling folders (e.g. `src/rhi/d3d12/`).
- `src/renderer/` — renderer front-end (frame graph, GPU scene tables, GPU culling, passes) and the extension point the rest joins its frame by
  (`RenderExtension`). No ImGui, no tool. Design and rules in `src/renderer/README.md`.
- `src/rendertools/` — the renderer's instrumentation as a render extension (debug snapshots, frame debugger, counters, texture inspector and
  dumps, screenshots). Rules in `src/rendertools/README.md`.
- `src/scene/` — the plain types the renderer and ngen-view share for what is drawn (`MeshDesc`, `MaterialDesc`, `Transform`, handles). No USD;
  `src/scene/README.md`.
- `src/editor/` — `ngen-editor`, the USD editor, in the app shell: the stage (`EditorStage`, with `usddiagnostics.cpp` the only files with OpenUSD, C++20), edits with
  undo and autosave (`EditorSession`), the views it hosts (driven through their methods and topics), its panes, and the 3D View pane (`ViewPane`) showing a hosted
  ngen-view. Edits are RPC methods; agents edit through them, not by writing the scene's files. `src/editor/README.md`.
- `src/sharedframes/` — frames of pixels in memory two processes share: a memfd with a header and three slots that go round as a triple buffer.
  The hosted ngen-view writes them (`Writer`), the editor's 3D View pane shows the newest (`Reader`). No Vulkan, SDL or RPC.
  `src/sharedframes/README.md`.
- `src/procstat/` — what a process costs, read from outside by pid: CPU time, resident memory, and the GPU driver's per-client busy time and
  memory (`/proc/<pid>/fdinfo`), with the machine's totals; `Watch` turns samples into rates and a minute of history. Standard library only;
  platform files by suffix (`procstatlinux.cpp`). The editor's Processes pane uses it. `src/procstat/README.md`.
- `src/world/` — the runtime scene: `World`, composed from scene packs by `WorldComposer` as USD composes a stage, with no OpenUSD. Composition,
  instancing, LOD loading and the `ngen-worldcheck` / `ngen-usdcheck` comparison in `src/world/README.md`.
- `src/rpc/` — how processes and agents talk: the RPC core (`core/`, no engine code, shared with the build server) and the engine layer (method
  registry, endpoint). Protocol and how to add a method in `src/rpc/README.md`.
- `src/uistyle/` — the look of every Dear ImGui window in the tools (colours, sizes, the embedded fonts); `ngen-view`
  and the app shell call `uistyle::apply()` at start-up. Depends on ImGui and FreeType (`external/freetype`, which rasterizes the fonts);
  `src/uistyle/README.md`.
- `src/appshell/` — the app shell every windowed tool runs in: the window and its backend (SDL's renderer, with textures a tool fills from the
  CPU), the frame loop, the RPC endpoint,
  `--script`, screenshots, the panes and their layout kept between runs, back and forward, and the methods every tool answers (`app.*`).
  No tool code; `src/appshell/README.md`.
- `src/uiwidgets/` — the widgets a tool draws with: a canvas (camera, input, minimap, lines a click opens, their labels) and a text view (row
  selection, copy). Dear ImGui only: no SDL, no RPC, no tool code; their state structs have no ImGui. `src/uiwidgets/README.md`.
- `src/introspect/` — `ngen-introspect`, the tool that shows every running process's records and log, and calls their methods: a window
  in the app shell and a command line. Records and the tool in `src/introspect/README.md`.
- `src/code/` — `ngen-code`, the code browser: the code as one graph from the build's targets (`ngen-build --dump-targets`) and libclang
  (`code` library), its layout, and the canvas window (`ui/`, the `codeui` library); a window and a command line. `src/code/README.md`.
- `src/process/` — starting a program as a child (`ChildProcess`): its own session, its output to a file, its end polled from a pidfd, let go
  rather than killed. Standard library only; platform files by suffix. Used by the editor and `ngen-test`; `src/process/README.md`.
- `src/testrunner/` — the engine's tests: an `expect.json` beside a test scene (steps as method calls, record values with comparisons, the log's
  allowed warnings), run against a view through a `TestLink`; `ngen-test` (`src/apps/test.cpp`) runs them in one headless view.
  `src/testrunner/README.md`.
- `src/jobs/` — the job system: workers running frame jobs (waited for, `parallelFor`) and background jobs (polled, never waited for on the
  main or render thread). Rules in `src/jobs/README.md`.
- `src/log/` — the log: structured events (`LOG_EVENT`) in an always-on ring per process, streamed over RPC. Conventions in
  `src/log/README.md`.
- `src/profile/` — where the time goes: zones on every thread and the GPU, kept in memory for the last seconds, Tracy as a second sink; its
  records and methods in `rpc/` (the `profilerpc` library). A foundation library like `log`; `src/profile/README.md`.
- `src/cvar/` — the engine's settings as cvars: typed values with a dotted name, a default and a description, declared by the part that uses
  them. Standard library only; `src/cvar/README.md`.
- `src/session/` — the `--script` file and the session commands (`SessionScript`: lines `<frame> <command> [args]`, taken when due), used by
  ngen-view and the app shell. No README; the header says it.
- `src/view/` — ngen-view's runtime (the `view` library: `viewscene.*`, the World composed from packs and flattened into the renderer's inputs;
  the camera, its flight and modes; picking; the frame, `ViewFrame`, whose steps the main loop calls in order, and the hooks the tools and the
  UI join it by, `viewhooks.h`) and its engine commands (the `viewcommands` library: RPC methods, console commands and records by domain in
  `*commands.cpp`, and the dumps in `viewdumps.*`). The tools and the UI register their own commands. Design in `src/view/README.md`.
- `src/tools/` — the tools (LOD and Streaming tools, the debug camera, the overlays, the gizmos): their data, state, viewport layers and their
  part of the frame (`ToolsHooks`; the gizmos' drawing as a render extension, `GizmoRender`), apart from the UI that draws them; nothing here
  includes `src/ui`. Rules in `src/tools/README.md`.
- `src/ui/` — ngen-view's Dear ImGui windows and overlays (`ViewUI`, the menu bar, the World, LOD, Streaming, Camera and debugging windows)
  and their commands (`uicommands.*`); it draws the tools' state and sets their requests. No README; `src/view/README.md` covers it.
- `src/asset/` — the asset system: `ngen-asset-server` (`server/`), `AssetClient`, and packing (`pack/`: the rule type and what every packer
  shares). Assets are the system, packing is the process that makes an asset engine-ready. Asset ids, the server, its cache, the stream, `pack.cpp`
  rules and the packer contract in `src/asset/README.md`. Packers are programs in `src/apps/packer<type>.cpp`; their rules are in the root
  `pack.cpp`. The asset scanner in the server (`server/assetscanner.*`) keeps the asset catalog, every file under the roots `pack.cpp` names,
  with each USD layer's facts read by `ngen-scanner-usd` (`scan/`, `src/apps/scannerusd.cpp`); it packs nothing. The asset system uses
  nothing from `src/build/`.
- `src/apps/` — every program's `main`, one file per program named after it without `ngen-` or dashes (`view.cpp` for `ngen-view`, `cli.cpp`
  for `ngen-cli`). Entry points stay thin: argument parsing, wiring and the loop; reusable logic goes into a library. Exceptions: `ngen-build`
  and its helpers keep their mains in `src/build/`, and the RHI examples stay in `src/rhi/examples/`.
- `src/build/` — the build system (framework, IR, runner, bootstrap). Standard library only and self-contained, so it can be lifted into another
  project; design and rules in `src/build/README.md`. The project's own description is the root `build.cpp`.
- Cross-cutting files (`types.h`) live directly in `src/`; code with an owner lives in its library (the camera in `src/view`, the projection
  and debug lines in `src/renderer`).

## Build

The engine uses its own self-hosted build system (`ngen-build`) — no ninja or make at any stage. Bootstrap
once on a fresh clone (and again whenever `src/build/bootstrap.cpp` or the IR format in `src/build/ir/schema.hpp` changes):

```sh
mkdir -p _out && c++ -std=c++23 -O0 -g -pthread -o _out/ngen-build src/build/bootstrap.cpp
```

Then build the cli and set a variant (once per clone; skip if `./ngen-cli` already exists):

```sh
./_out/ngen-build -p linux-vulkan -c debug ngen-cli && ./_out/linux-vulkan/debug/ngen-cli set linux-vulkan debug
```

**`./ngen-cli` is the entry point, for humans and agents alike**, so the tool flow is exercised on every build and run. The README's "ngen-cli"
section documents it:

- `./ngen-cli build [args]` — build the set variant; explicit `-p`/`-c` win, every other argument passes through (`examples`, `format`, `tidy`, …)
- `./ngen-cli view [args]` — run the set variant's `ngen-view`
- `./ngen-cli asset-server` — run the set variant's `ngen-asset-server` in the foreground; start it in the background before `view`
- `./ngen-cli set` — print the set variant. **Agents don't change it** (`ngen-cli set <platform> <config>`) unless asked: `_out/set` is shared with
  the human's session. For another variant, pass `-p`/`-c` to `build` and run that variant's binary directly.
- `./ngen-cli editor [scene]` — run the set variant's `ngen-editor`; the view it hosts shows its edits through the asset
  server, all in the same directory (`src/editor/README.md`)
- `./ngen-cli introspect list|get|describe|call …` — read the records of, and call, a running ngen-view or asset server (live investigation;
  see the `run-headless` skill and `src/introspect/README.md`)
- `./ngen-cli test [names] [--validation]` — run the tests (each `expect.json` beside a test scene) in a headless view, with the asset server
  running; exits nonzero when one fails (`src/testrunner/README.md`)
- After changing `src/apps/cli.cpp`: `./ngen-cli build ngen-cli`

The tools underneath are there when the work needs them: debugging the cli or the build system, or a variant other than the set one:

- `./_out/ngen-build` — the build system itself. `--platform`/`-p` and `--config`/`-c` are always required (it has no project-specific defaults).
  It rebuilds the root `build.cpp` project graph (`_out/ngen-build-graph`) and the runner on demand, then runs the requested targets.
  - `./_out/ngen-build -p linux-vulkan -c debug format` — clang-format the tree
  - `./_out/ngen-build --compile-commands -p linux-vulkan -c debug` — refresh `compile_commands.json` (opt-in; re-run when the project graph changes)
  - `./_out/ngen-build -h` — full flag list (clean, rebuild, tidy, list, graph dumps, fuzzy target matching, …)
- `_out/<platform>/<config>/<tool>` — a variant's binaries, for example `_out/linux-vulkan/debug/ngen-view`.

The engine binary lands at `_out/<platform>/<config>/ngen-view`; `./ngen-cli view` runs the set one.
Edit the root `build.cpp` for project platforms, configs, targets, and source graph changes. See
`src/build/README.md` for the framework internals (extension model, IR + emitter, runner / scheduler,
adding platforms/configurations).

## Verifying changes

Verification runs headless — build, start `./ngen-cli introspect log --until-exit=view --output=…`, run the view with a `--script` that records the values the
change is about (`120 record render /tmp/records.jsonl`), then read both: the records for the numbers, the log for the flow and for warnings and errors (none
on a clean run). ngen-view needs its variant's asset server running (`./ngen-cli asset-server &` for the set variant,
`./_out/<platform>/<config>/ngen-asset-server &` for another), started in the same directory as the view, the repository root, where every run happens, and
restarted when out of date (the `run-headless` skill says when); without one it exits at start-up. Scenes and textures are assets too: a scene argument is an
asset id, a path relative to that directory. The `run-headless` skill (`.claude/skills/run-headless/SKILL.md`) has the full procedure, test scenes, and
machine constraints; `src/log/README.md` documents the event conventions: the log is flow and messages, data is a record. Events added for a change stay in
the code — there is no "remove when done" step.

`ngen-view --headless` renders with no window, into images of its own; it also takes `--screenshot`, `--camera`, `--view` and `--script` (see
the `run-headless` skill), so a change can be looked at through a PNG, and its numbers read from records the script writes to a file
(`record render <file>`).

RHI changes have a second, faster loop: the examples under `src/rhi/examples/` (`ngen-example-triangle` and successors, built together
by the `examples` target) run offscreen with
`--check --validation` and exit nonzero on a pixel mismatch or a validation error. `src/rhi/README.md` "Examples" has the commands and flags.

