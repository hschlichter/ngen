# 88. Variant selections and payload load rules are session opinions the composer applies

Date: 2026-12-08

## Status

Accepted

## Context

The view composed the World as the files author it. Nothing at run time changed what a variant set selects or which payloads load, so seeing
a Caldera district at full detail meant editing its USD. usdview does both on a stage: a session layer's variant selection, and
`UsdStage::Load`/`Unload` with `UsdStageLoadRules`. The engine composes with no OpenUSD (`WorldComposer`), so it needs its own way to hold
these opinions and compose with them, and a way for the main thread to read the World they change. The World lives on the scene thread and
can hold millions of prims (Caldera has 17.5 million at full detail). The engine already owns the loading of streaming LOD levels
(residency), where USD would ask the stage.

## Decision

Locked with Henrik on 2026-11-22, as the plan recommended:

- **The main thread reads the World through queries the scene thread answers.** A query asks for one prim, with its details or not, and a
  page of its children (`PrimQuery`); the scene thread answers after its next update and the main thread runs the callback. Nothing waits,
  and the World is never copied into a snapshot.
- **A variant selection is a table in the composer**, consulted where it picks a selection: the strongest selection for that prim and set,
  as a session layer's `variants` opinion is. As USD does, one on a path below an instance is ignored (and reported); one on the instance
  prim gives that instance a prototype of its own.
- **Payload load rules follow `UsdStageLoadRules`**: per path `All` (the path and its descendants), `Only` (the path alone) or `None`, the
  most specific rule deciding, and an open policy for payloads no rule covers (load all, or load none as `--unloaded`). An instance's
  interior loads as the rules give the instance's descendants.
- **Load rules govern payloads outside streaming LOD levels only.** A level's payloads stay residency's; a rule at or under one is reported
  and ignored.
- **They are session opinions**: held by the view, sent to the scene thread as requests, never saved. They hold while the same scene opens
  again; opening another scene drops them. The open policy holds across opens.

Rejected: a copy of the World in each snapshot (a compose of Caldera would copy millions of prims); the World's contents as shared immutable
objects (direct reads, but a refactor of how the composer stores and releases contents; the path to revisit if more windows read the
World); a generated session layer pack for variant selections (USD's own composition, but a changed pack drops every kept content on every
switch); an unload rule that also blocks residency below it (needs a defined interaction with residency, the Streaming window and readiness);
a loaded flag per payload prim (no "everything under this prim", and no OpenUSD equivalent to check against).

## Consequences

- Easier: any USD scene's variants and payloads can be switched at run time, from the Hierarchy window, RPC (`view.variant.*`,
  `view.payload.*`) and console commands, and the result is checked against OpenUSD: `ngen-usdcheck` and `ngen-worldcheck` take the same
  `--variant`, `--load`, `--load-only`, `--unload` and `--unloaded` flags and compare fingerprints.
- Easier: a window or method that needs the World asks for what it shows, a prim and a page of children, so browsing millions of prims costs
  what is on screen.
- Harder: a query answers a frame or two later, so a reader shows the last answer until the next arrives.
- Harder: changing a variant selection drops every kept prototype and level content, as a changed pack does, so the next compose composes
  them again (on Caldera, seconds). A load rule doesn't: a level is kept by whether it loads.
- Accepted: the engine's load rules differ from USD's under streaming LOD levels, where residency decides; the difference is documented in
  `src/world/README.md` ("Loading").
- Open: saving session opinions for the next run; load rules inside LOD levels; a prim's index and attributes the engine doesn't pack, in the
  inspector.

## Verification

- Sources: [plan_hierarchy_window.md](../plan_hierarchy_window.md) (decisions 1–4, "Verified", "Where the code differs");
  [`GLOSSARY.md`](../../GLOSSARY.md) (session opinion, load rule, open policy, payload state).
- Code: `src/world/loadrules.h` (`LoadRules::loads`, `descendantsLoad`; header-only so `ngen-usdcheck` uses it too);
  `src/world/worldcomposer.h` (`setVariantSelection`, `resetVariantSelection`, `resetVariantSelections`, `setLoadRule`, `resetLoadRule`,
  `resetLoadRules`, `setLoadPolicy`, `loadRules`); `src/world/worldcomposer.cpp` (`selectionFor`, `payloadsLoad`, `sessionApplies`,
  `addSessionMessages`, `dropKept`); `src/world/world.h` (`VariantSetState`, `PayloadPlacement::pending`, `failed`);
  `src/view/primquery.h` (`PrimQuery`, `PrimInfo`, `queryPrim`, `payloadState`); `src/view/viewscene.h` (`queryPrim`, `setVariantSelection`,
  `setLoadRule`, `setLoadPolicy`); `src/view/hierarchycommands.cpp`; `src/ui/hierarchywindow.*`; `src/apps/usdcheck.cpp`,
  `src/apps/worldcheck.cpp` (the parity flags).
- Checked: parity identical on the layered scene's cases apart from the known inherit difference (`/World/Inherited`), on Caldera's default
  open (81,680 prims) and with `map_capital` at `districtLod=full` (3,920,371 prims).
- Where the code differs from the plan: a variant selection drops every kept content (the plan expected new keys and nothing else dropped,
  but a selection below a kept content's root doesn't change its key); `WorldComposer` has more resets; the composer reports a payload's
  pack as pending or failed, which the window's payload states read.
