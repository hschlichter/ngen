# Hierarchy window: inspect the World, switch variants, load and unload payloads

**Status. Landed.** Decisions 1–4 locked 2026-11-22, each as recommended; landed 2026-12-08 ([ADR 88](adr/0088_session_opinions_on_composition.md)). See "Where the code differs".

**Generic by rule.** The window and its controls work on any USD scene the engine composes. They name no dataset, read no dataset's
conventions, and treat every prim, variant set and payload the same way. Caldera started this plan and is one of its test scenes, not its
target.

## Current state

- **Caldera is used without UsdLod again.** The textured Caldera (generated materials, branch `textures` of the fork) is cut from `main`, the
  variant release. Districts and terrain tiles choose `districtLod = proxy | full`, and assets choose `modelLod`. The `usdlod` branch
  ([plan_caldera_usdlod.md](plan_caldera_usdlod.md)) has no textures. A second UsdLod conversion, or cluster LOD
  ([plan_cluster_lod.md](plan_cluster_lod.md)) making it unnecessary, is an open question (below).
- **Without UsdLod, nothing in the view changes what is loaded.** The World composes the variant that `caldera.usda` selects (`proxy`) and loads
  every payload outside LOD levels (`src/world/README.md`, "Loading"). The only way to see a district at full detail is to edit the USD.
- **The World is not browsable.** The `variants` and `payloads` records (`src/view/scenecommands.cpp:608`, `:611`) list what the placement walk
  reached, not the hierarchy. No record or window shows a prim's children, its type, its composition state or the prims that don't draw
  (scopes, materials, `over`-only prims). The editor's scene tree (`src/editor/README.md`) read the USD stage and is unbuilt.
- **What exists to build on.** The World holds every composed prim, `over`-only and inactive ones included (`src/world/world.h`). Each prim keeps
  its variant selections (`Prim::variantSelections`, `world.h:66`) but not the variants a set offers. `WorldComposer::setLodLevel` is the
  pattern for an opinion the view holds per path (`src/world/worldcomposer.h:45`). The scene thread owns the World. The main thread sees only
  the `SceneSnapshot` (`src/view/viewscene.h:253`). "Session opinion" is the established term for a value the view holds for one run
  (`GLOSSARY.md`, [ADR 87](adr/0087_industry_terms_for_engine_concepts.md)).

## Scope

In:
- A Hierarchy window: the World's prims as a tree, instances expanded, with an inspector for the selected prim. It is for inspection. It
  writes nothing to USD.
- Variant selections as session opinions: set a prim's selection for one set, or reset it. They compose as a session layer's `variants` opinion
  does.
- Payload load rules as session opinions, after `UsdStageLoadRules`: load a path with or without its descendants, unload a path, reset. The
  scene can also open with no payloads loaded, as `usdview --unloaded` does.
- The RPC methods, console commands and records for all of the above, and parity with OpenUSD through `ngen-usdcheck`.

Out:
- Editing USD (adding prims, changing attributes, saving). That belongs to the editor process ([ADR 58](adr/0058_editor_process_owns_usd.md)).
- Any Caldera-specific behaviour. The view offers generic USD controls, as usdview does. It never reads `districtLod` as a LOD convention
  ([ADR 50](adr/0050_usdlod_only_lod_convention.md), [ADR 65](adr/0065_test_world_over_caldera.md)).
- Reading more of a material (`UsdTransform2d`, `scale` and `bias` on `UsdUVTexture`, the PBR inputs). That is
  [plan_preview_surface.md](plan_preview_surface.md); the inspector links to what it shows.
- Automatic loading by distance without UsdLod. Streaming stays UsdLod's.

## Decisions

### 1. How the main thread reads the World

The World lives on the scene thread and can hold millions of prims (Caldera has 17.5 million at full detail).

- **A. Queries answered by the scene thread** (chosen). The window and the RPC methods send `queryPrims` requests: one prim's details, or a
  page of its children. The scene thread answers after its next update, and the main thread takes the answer with the snapshot. This follows
  the existing request model ("nothing waits"). An expand shows its children one or two frames later.
- **B. A copy of the World in each snapshot.** Reads become direct, but a compose of Caldera would copy millions of prims.
- **C. Contents as shared immutable objects.** `WorldContent` becomes `shared_ptr<const WorldContent>`, and a snapshot shares them. Reads are
  direct and cheap. It changes how the composer stores and releases contents, which is a larger refactor than this window needs.

**Locked: A** (2026-11-22), because it adds one request type and changes no storage. C is the path to revisit if more windows read the World (a
properties view, the editor split).

### 2. How a variant selection override composes

- **A. A table in the composer** (chosen). `setVariantSelection(path, set, variant)` is the strongest selection for that prim, consulted
  where the composer picks the selection today (`variantSelection(index.root, set)`). Contents are kept by their prim index, so a changed
  selection gives new keys and nothing else is dropped. It works like `setLodLevel`.
- **B. A generated session layer pack.** The view builds a layer pack with `over` specs that author `variants`, and the composer takes it as
  the strongest layer. Composition stays exactly USD's, but `addPack` of a changed pack drops every kept content (`src/world/README.md`,
  "Composed content is kept"), so every switch would compose Caldera again.

**Locked: A** (2026-11-22). USD ignores a session opinion on a path below an instance, so the composer does too and reports it as a message. A selection on the
instance prim itself works and gives the instance a prototype of its own, as in USD.

### 3. Payload load rules and LOD levels

- **A. Rules govern payloads outside LOD levels only** (chosen). The payloads in a streaming root's levels stay residency's. A rule on a
  path at or under a streaming root's level is reported and ignored.
- **B. An unload rule also blocks residency below it**, as in USD, where an unloaded level stays unloaded. It needs a defined interaction
  with residency, the Streaming window and the readiness check.

**Locked: A** (2026-11-22), because the two mechanisms never meet. The engine already owns level loading where USD would ask the stage
(`src/world/README.md`, "Loading"), so A extends a difference that is documented instead of adding a second one.

### 4. The rule model

- **A. `UsdStageLoadRules`' model** (chosen): rules per path, `All` (the path and its descendants), `Only` (the path, not its
  descendants) and `None`, and the most specific rule wins. The open policy is load-all or load-none. `ngen-usdcheck` can apply the same rules
  through `UsdStage::SetLoadRules`, so parity is testable.
- **B. A loaded flag per payload prim, exact path only.** It is simpler, but has no "everything under this district" and no OpenUSD
  equivalent to check against.

**Locked: A** (2026-11-22), because OpenUSD can check it.

## Steps

1. **The variants a set offers.** The packer already packs variant specs at their variant paths (`/asset{set=name}`). The composer collects the
   variant names per set from the specs it composes, and `Prim` gets them:

   ```cpp
   struct VariantSetState {
       std::string set;
       std::string selected;                // empty when nothing selects one
       std::vector<std::string> variants;   // authored, in authored order
       bool overridden = false;             // a session opinion selects it
   };
   // Prim::variantSelections becomes:
   std::vector<VariantSetState> variantSets;
   ```

   The `variants` record and `ngen-worldcheck` follow. The fingerprint itself doesn't change.

2. **Session opinions in `WorldComposer`** (`src/world/worldcomposer.h`):

   ```cpp
   enum class LoadRule : uint8_t {
       All,
       Only,
       None,
   };
   enum class LoadPolicy : uint8_t {
       LoadAll,
       LoadNone,
   };

   // The strongest selection for a set on a prim, by its composed path. A path below an instance is a message, as USD ignores it.
   auto setVariantSelection(const std::string& path, const std::string& set, const std::string& variant) -> void;
   auto resetVariantSelection(const std::string& path, const std::string& set) -> void;
   // Which payloads outside LOD levels load: the most specific rule at or above a payload's prim, else the open policy.
   auto setLoadRule(const std::string& path, LoadRule rule) -> void;
   auto resetLoadRules() -> void;
   auto setLoadPolicy(LoadPolicy policy) -> void;
   ```

   Each takes effect at the next compose, which returns the packs it now needs. `PayloadPlacement::loaded` follows the rules.
   `src/world/README.md` "Loading" is rewritten around them.

3. **Parity flags.** `ngen-usdcheck` and `ngen-worldcheck` take `--variant <path>:<set>=<variant>`, `--load <path>`, `--load-only <path>`,
   `--unload <path>` and `--unloaded`. `ngen-usdcheck` applies them through a session layer and `UsdStageLoadRules`. It then loads the LOD levels
   as it does today, because the engine keeps level payloads out of the rules (decision 3). The two fingerprints are compared as today.

4. **`ViewScene` requests** (`src/view/viewscene.h`): `setVariantSelection`, `resetVariantSelection`, `setLoadRule`, `resetLoadRules`,
   `setLoadPolicy`, and `queryPrims`:

   ```cpp
   struct PrimQuery {
       uint64_t id = 0;
       std::string path;      // full path, instances expanded
       bool details = false;  // the prim's inspector fields
       uint32_t childOffset = 0;
       uint32_t childCount = 0;
   };
   struct PrimInfo {
       std::string path;
       std::string typeName;
       bool defined = false;
       bool active = true;
       bool instance = false;          // an instance; its children come from its prototype
       bool instanceProxy = false;     // under an instance
       std::optional<Purpose> purpose; // authored
       bool invisible = false;
       std::vector<VariantSetState> variantSets;
       std::vector<PayloadPlacement> payloads;
       bool lodRoot = false;
       std::string meshAsset;
       std::string materialAsset;
       std::string boundMaterial;      // materialInstanceKey of the binding in force
       int64_t pointCount = -1;
       uint32_t childCount = 0;
       std::vector<std::string> messages; // what the compose and the packer reported for this prim (unsupported arcs, missing targets)
   };
   struct PrimQueryAnswer {
       uint64_t id = 0;
       bool found = false;
       PrimInfo prim;
       std::vector<PrimInfo> children; // names and counts only unless details
   };
   ```

   The answers ride on the snapshot. A LOD root's levels show as children, each marked loaded or not. A `--unloaded` view flag sets the open
   policy, and `view.payload.policy` reaches it at runtime too.

5. **Commands** (new `src/view/hierarchycommands.cpp`, registered with the others in `viewcommands`):
   - Methods: `view.prims.get {path}`, `view.prims.children {path, offset, count}`, `view.variant.set {path, set, variant}`,
     `view.variant.reset {path, set}`, `view.payload.load {path, only}`, `view.payload.unload {path}`, `view.payload.reset`,
     `view.payload.policy {load: all|none}`. The ones that change what is drawn answer once the scene is ready again, as `view.lod.set` does.
   - Console commands: `prim`, `prims`, `variant`, `variant-reset`, `load`, `unload`, `load-reset`, `load-policy`.
   - Record: `sessionopinions`, the variant selections and load rules the view holds and the open policy.
   - Log events: `VariantSelectionSet`, `VariantSelectionReset`, `LoadRuleSet`, `LoadRulesReset`.

6. **The Hierarchy window** (`src/ui/hierarchywindow.*`, opened from the menu bar and by `view.window hierarchy`):
   - A tree over the rows that are expanded, drawn with `ImGuiListClipper`, children fetched a page at a time. Instance proxies are greyed, and
     a LOD root's unloaded levels are marked.
   - A path box that expands to a pasted path, and a name filter over the loaded rows.
   - Selection is shared with the viewport. A row click calls `view.select`, and a pick in the viewport expands the tree to the picked prim.
   - The inspector shows the `PrimInfo` fields. Variant sets have a combo per set, payloads have Load, Load only and Unload buttons, and an
     overridden value has a reset button. The mesh and material assets link to the Assets window (`goto-asset`), and a LOD root links to the LOD
     window.
   - A header line says where the window sits in the flow: it reads the World the scene thread composed, and its controls are requests to it.

7. **Documentation.** Update `src/world/README.md` ("Loading", the session opinions), `src/view/README.md` (requests and the commands table) and
   `src/ui` window list. Add `GLOSSARY.md` entries for *Load rule*, *Open policy* and *Hierarchy window*. Update the Caldera line in the
   `run-headless` skill and in `docs/roadmap.md` to say which branch is checked out. On landing, add an ADR for variant selections and load rules
   as session opinions.

## Visibility

- Records: `sessionopinions` (new); `variants` gains each set's variants and whether a session opinion selects it; `payloads` follows the load
  rules.
- RPC methods and console commands: as listed in step 5.
- Window: the Hierarchy window (new). The Streaming and LOD windows are unchanged.
- Gap, named: the window shows composed results, not how they were composed. A prim's index (its nodes, and which opinion won) is Deferred.

## Verification

1. **Parity.** `ngen-usdcheck` and `ngen-worldcheck` give identical fingerprints (`cmp`) for:
   - `assets/layered/root.usda` with `--unloaded`, with `--unload /World/Building`, and with `--variant` on one of its `variants.usda`
     placements;
   - `assets/caldera/caldera.usda` with `--variant /world/mp_wz_island/mp_wz_island_paths/mp_wz_island_geo/map_capital:districtLod=full`.
2. **Headless on Caldera.** A script on `caldera.usda` records `scene`, `variants`, `payloads` and `sessionopinions`, runs
   `variant <map_capital path> districtLod full`, waits until ready, and records them again. Expected results:
   - `variants` shows `full` for `map_capital`, marked as overridden;
   - the `scene` prim count rises;
   - `sessionopinions` holds the selection;
   - the log has `VariantSelectionSet` and no warnings or errors.

   After `variant-reset` and a wait, the records equal the first ones, and a screenshot is byte-identical to one taken before the switch.
3. **Load rules.** On `assets/layered/root.usda`, `unload /World/Building` (one cube, by payload) drops one draw from the `render` record (10
   to 9), and `load-reset` restores it. `--unloaded` starts with that payload unloaded, and the tree's LOD payload levels unchanged
   (decision 3).
4. **No regressions.** three_cubes and Sponza screenshots at the default camera stay byte-identical.
5. **The window, on four scenes** (handed to you). Each scene exercises different USD, and none needs anything of its own:
   - `assets/layered/root.usda`: sublayers, an instance and its prototype, both kinds of LOD root, variant sets, a payload;
   - Sponza: a large flat hierarchy with `GeomSubset`s and node graphs;
   - the streaming test world: UsdLod roots, `PointInstancer`s and a `shape` variant per placed asset;
   - Caldera: the tree reaches a district, the variant combo switches it to `full`, and a pick in the viewport reveals the prim in the tree.

   Across all four, the RPC methods and console commands give the same answers the window shows.

Memory note: GPU buffers on this machine are system RAM (31 GB), so the Caldera checks switch one district to full detail at a time.

## Verified (2026-11-22)

- Parity, `cmp` of the two fingerprints with `--transforms`: `assets/layered/root.usda` in eight cases (none, `--unloaded`,
  `--unload /World/Building`, `--unloaded --load-only /World/Building`, three `--variant` cases including a nested set and an instance, a
  variant with `--unload /World`) identical apart from `/World/Inherited`, the inherit the engine doesn't compose; `caldera.usda` (branch
  `textures`) identical at 81,680 prims, and with `map_capital` at `districtLod=full` identical at 3,920,371 prims.
- Headless on the layered scene: `variant`, `unload` and their resets change and restore the `variants`, `payloads`, `scene` and
  `sessionopinions` records; the composer reports ignored opinions (a path not composed, an unauthored variant, below an instance, inside a LOD
  level). The window, screenshotted with `--show-ui`, reveals the selection and inspects `/World/Variants/Default` (`hierarchy-inspect`).
- three_cubes and Sponza screenshots (`--frames=80`) byte-identical to a build without the change.
- Not yet: the window in a live session, by hand.

## Where the code differs

- **Multi-selection, framing and a resizable inspector** (asked for after the first version): the tree selects several (Ctrl and Shift click,
  box select, `view.hierarchy.select`), the inspector's payload controls apply to every selected prim with a payload, and `view.payload.*` take
  `paths`. A prim clicked in the tree becomes the view's selection whether or not it draws (as R gives), and `view.select` accepts any prim with
  something drawn under it; F (in the viewport, or with the window focused) and Frame Selected frame the multi-selection together
  (`ViewFrame::selectionGroup`, `framePaths`). A splitter between the tree and the inspector resizes them.
- **Payload states and multi-selection variants** (asked for next): a prim with a payload is named in its state's colour, loaded, loading,
  unloading, unloaded or failed (`payloadState`, from `PayloadPlacement::pending` and `failed`, which the composer now sets, against the rules in
  force), with a legend in the header, per-state counts for a multi-selection and `payloadState` in `view.prims.*`. Every row carries its
  variant sets (not only the inspected prim's details), so a multi-selection shows each set its prims have, "(mixed)" where they differ, and a
  choice applies to every one offering the variant; `view.variant.set/reset` take `paths`. The rule-driven loading and unloading last only
  until the next compose; "loaded" means composed, not that its meshes have arrived.
- **In the tools' style** (after the Godot-style UI landed): a toolbar panel, the tree panel and the inspector panel on the window's dark
  background (`uistyle::beginWindow`, `beginPanel`); the gap between the tree and the inspector is the splitter. The inspector gives what a
  prim is in a line under its path, and its variant sets, payload (state, load rule, assets), assets and LOD role as a property grid (names
  on the left); the load rule is one combo (no rule, load, load only, unload) in place of four buttons, "(mixed)" for a multi-selection. The
  open policy uses `uistyle::radioButton`, and Ctrl+W closes the window. The root prims open when first listed, and the inspector starts at
  a third of the window's height.
- **The inspector shows more** (asked for after the restyle): the World's data the query had left out (local and world transforms, the
  visibility and purpose in force, the binding's source and a material's inputs, a light's inputs, a LOD root's levels and heuristics, a
  PointInstancer's prototypes, an instance's prototype, a payload's extents hint), in collapsible sections, and what the view draws under the
  prim (bounds, drawn prims and instances, assets, with a button to the Assets window), also in `view.prims.get` as `drawn`. The header
  gives the scene's prims, prototypes, up axis, units and layer stack. Still out: the prim index, attributes the engine doesn't pack and
  metadata (deferred, below); how many instances share a prototype (a scan of every content).
- **Keyboard** (asked for after the inspector grew): while the window has the focus, ImGui's keyboard navigation runs (turned on for that
  window alone, so the viewport's keys and the other windows are unchanged). Up and Down move the tree's cursor (Shift extends, as
  multi-select does), and the row under it is inspected and is the view's selection; Right opens a row, then steps into its first child;
  Left closes it, then steps to its parent; the arrows move through the inspector's combos, buttons, sections and values; Tab switches
  between the tree and the inspector. Every value in the inspector is an item: a click or Space selects it, Ctrl+C copies the one under the
  keyboard cursor (else the one selected; the focused inspector's Ctrl+C wins over the Camera window's), and its context menu copies it. The `hierarchywindow` record gives the pane with the keyboard (`keyboardPane`).
- **More resets.** `WorldComposer` also has `resetLoadRule(path)` and `resetVariantSelections()`; `view.payload.reset` takes an optional path.
- **The window is reachable too.** `view.hierarchy.inspect` (`hierarchy-inspect`) opens the window at a prim, drawn or not, and the
  `hierarchywindow` record gives its state, so an agent can drive and read it.
- **`prim` and `prims` log their answer** (`PrimQueried`), as `pick` logs what it picked: a console command's answer otherwise goes nowhere.
- **Session opinions survive reopening the same scene**; opening another scene drops them. The open policy holds across opens.
- **A load rule below an instance is ignored and reported**, as one inside a LOD level is: an instance's interior loads as the rules give the
  instance's descendants (`LoadRules::descendantsLoad`).

## Open questions

- **A second UsdLod conversion of the textured Caldera, or none.** If cluster LOD lands, per-mesh LOD inside a level may make `modelLod`
  conversion unnecessary. District streaming would still need UsdLod roots. This waits for the cluster LOD prototype's results.
- **Which branch is `assets/caldera`?** If it moves to `textures`, the `usdlod` checks in the run-headless skill and the roadmap no longer apply
  until they are rebased.

## Deferred / follow-ups

- **A prim's index in the inspector** (its nodes in strength order, each node's layer stack and path, and the opinion that won per attribute).
  Trigger: the first composition bug investigated with the window, or the editor split.
- **Attribute values** in the inspector (every composed attribute, not only the engine's). Trigger: a need to read data the engine doesn't
  pack.
- **Saving session opinions** (to a file the next run reads). Trigger: the same switches repeated across runs.
- **Load rules inside LOD levels** (decision 3, B). Trigger: a scene where unloading under a streaming root is needed.
