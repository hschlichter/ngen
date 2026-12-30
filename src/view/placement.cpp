#include "placement.h"

#include "log.h"
#include "primpath.h"
#include "profile.h"
#include "viewscene.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <format>

namespace {

auto msSince(std::chrono::steady_clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

auto kindChar(Placement::Kind kind) -> char {
    switch (kind) {
        case Placement::Kind::Stage:
            return 'S';
        case Placement::Kind::Prototype:
            return 'P';
        case Placement::Kind::Level:
            return 'L';
        case Placement::Kind::Instancer:
            return 'I';
    }
    return 'S';
}

// The kind of the content a placement places: an Instancer's points come from the content holding the PointInstancer.
auto placedContentKind(const Placement& node) -> Placement::Kind {
    return node.kind == Placement::Kind::Instancer ? node.contentKind : node.kind;
}

} // namespace

namespace {

auto emptyBounds() -> AABB {
    return AABB{.min = glm::vec3(1e30f), .max = glm::vec3(-1e30f)};
}

auto grow(AABB& out, const AABB& bounds) -> void {
    if (!bounds.valid()) {
        return;
    }
    out.min = glm::min(out.min, bounds.min);
    out.max = glm::max(out.max, bounds.max);
}

} // namespace

auto PlacementBounds::under(const std::shared_ptr<const Placement>& tree, const RenderWorld& drawn, const ChunkedList<std::string>& primPaths, const std::string& path) -> AABB {
    PROFILE_ZONE("PlacementBounds", Scene);
    auto out = emptyBounds();
    if (tree) {
        part(tree, drawn, primPaths, path, out);
    }
    letGo();
    return out;
}

auto PlacementBounds::whole(const std::shared_ptr<const Placement>& node, const RenderWorld& drawn) -> AABB {
    auto it = kept.find(node.get());
    if (it != kept.end() && !it->second.node.expired()) {
        return it->second.bounds;
    }
    auto out = emptyBounds();
    // Not drawn: nor is anything in it, and it owns no slots.
    if (node->drawn) {
        for (auto slot : node->slots) {
            const auto& instance = drawn.meshInstances[slot];
            if (instance.alive) {
                grow(out, instance.worldBounds);
            }
        }
        for (const auto& child : node->children) {
            grow(out, whole(child, drawn));
        }
        for (const auto& root : node->roots) {
            for (const auto& level : root.levels) {
                if (level) {
                    grow(out, whole(level, drawn));
                }
            }
        }
    }
    kept.insert_or_assign(node.get(), Kept{.node = node, .bounds = out});
    return out;
}

auto PlacementBounds::part(const std::shared_ptr<const Placement>& node, const RenderWorld& drawn, const ChunkedList<std::string>& primPaths, const std::string& path, AABB& out) -> void {
    if (!node->drawn) {
        return;
    }
    if (primpath::isAtOrUnder(node->path, path)) {
        grow(out, whole(node, drawn));
        return;
    }
    if (!primpath::isAtOrUnder(path, node->path)) {
        return;
    }
    // The path is a prim in this content: its own draws there, by their prims' paths, and what is placed at or above it.
    for (auto slot : node->slots) {
        const auto& instance = drawn.meshInstances[slot];
        if (!instance.alive || instance.prim == 0 || instance.prim > primPaths.size()) {
            continue;
        }
        if (primpath::isAtOrUnder(primPaths[instance.prim - 1], path)) {
            grow(out, instance.worldBounds);
        }
    }
    for (const auto& child : node->children) {
        part(child, drawn, primPaths, path, out);
    }
    for (const auto& root : node->roots) {
        for (const auto& level : root.levels) {
            if (level) {
                part(level, drawn, primPaths, path, out);
            }
        }
    }
}

auto PlacementBounds::letGo() -> void {
    if (kept.size() < (keptAfterLetGo * 2) + 1024) {
        return;
    }
    std::erase_if(kept, [](const auto& entry) { return entry.second.node.expired(); });
    keptAfterLetGo = kept.size();
}

auto findTransform(const Placement& tree, const std::string& path) -> std::optional<ContentPrimTransform> {
    // The deepest drawn placement at or above the path that holds it: a prim is in the content placed nearest above it. A PointInstancer's
    // points aren't looked into: the instancer prim itself is in the content holding it.
    auto deeper = [&](const std::shared_ptr<Placement>& child) -> std::optional<ContentPrimTransform> {
        if (!child || !child->drawn || child->kind == Placement::Kind::Instancer || !primpath::isAtOrUnder(path, child->path)) {
            return std::nullopt;
        }
        return findTransform(*child, path);
    };
    for (const auto& child : tree.children) {
        if (auto found = deeper(child)) {
            return found;
        }
    }
    for (const auto& root : tree.roots) {
        for (const auto& level : root.levels) {
            if (auto found = deeper(level)) {
                return found;
            }
        }
    }
    if (tree.segments.empty() || !primpath::isAtOrUnder(path, tree.path)) {
        return std::nullopt;
    }
    const auto& segment = tree.segments.front();
    std::string relative = "/";
    if (tree.path == "/") {
        relative = path;
    } else if (path != tree.path) {
        relative = path.substr(tree.path.size());
    }
    auto prim = segment.walk->transforms->find(relative);
    if (prim == segment.walk->transforms->end()) {
        return std::nullopt;
    }
    auto out = prim->second;
    if (!out.absolute) {
        out.world = segment.world * out.world;
    }
    return out;
}

auto gatherRecords(const Placement& tree) -> PlacementRecords {
    PlacementRecords out;
    // The mesh prims a placement draws and those below it: a prim index per drawn mesh prim and per light.
    std::function<uint64_t(const Placement&)> visit = [&](const Placement& node) -> uint64_t {
        if (!node.drawn) {
            return 0;
        }
        out.cameras.insert(out.cameras.end(), node.cameras.begin(), node.cameras.end());
        out.payloads.insert(out.payloads.end(), node.payloads.begin(), node.payloads.end());
        out.variantPrims.insert(out.variantPrims.end(), node.variantPrims.begin(), node.variantPrims.end());
        size_t instancerRow = 0;
        if (node.instancerRow) {
            instancerRow = out.instancers.size();
            out.instancers.push_back(*node.instancerRow);
        }
        for (const auto& root : node.roots) {
            if (root.listed) {
                out.lodRoots.push_back(root.row);
            }
        }
        uint64_t primsDrawn = node.prims.size() - node.lights.size();
        for (const auto& child : node.children) {
            primsDrawn += visit(*child);
        }
        for (const auto& root : node.roots) {
            for (const auto& level : root.levels) {
                if (level) {
                    primsDrawn += visit(*level);
                }
            }
        }
        if (node.instancerRow) {
            out.instancers[instancerRow].primsDrawn = primsDrawn;
        }
        return primsDrawn;
    };
    visit(tree);
    return out;
}

auto PlacedScene::records() const -> const PlacementRecords& {
    std::call_once(recordsGathered, [this] {
        if (placements) {
            gathered = gatherRecords(*placements);
        }
    });
    return gathered;
}

auto PlacedScene::slotsByPrim() const -> const std::vector<std::vector<uint32_t>>& {
    std::call_once(primIndexBuilt, [this] {
        primSlots.resize(primPaths.size() + 1);
        for (size_t slot = 0; slot < drawn.meshInstances.size(); slot++) {
            const auto& instance = drawn.meshInstances[slot];
            if (instance.alive && instance.prim < primSlots.size()) {
                primSlots[instance.prim].push_back((uint32_t) slot);
            }
        }
    });
    return primSlots;
}

auto PlacedScene::primsByAsset() const -> const std::unordered_map<std::string, std::vector<uint32_t>>& {
    std::call_once(assetIndexBuilt, [this] {
        for (size_t i = 0; i < assetsByPrim.size(); i++) {
            if (!assetsByPrim[i]) {
                continue;
            }
            for (const auto& [key, binding] : assetsByPrim[i]->instances) {
                auto& instance = instanceIndex[key];
                instance.pack = binding.pack;
                instance.prims.push_back(primPaths[i]);
                if (!binding.fallbacks.empty()) {
                    instance.uvFallbacks.emplace(primPaths[i], binding.fallbacks);
                }
            }
            for (const auto& asset : assetsByPrim[i]->ids) {
                assetIndex[asset].push_back((uint32_t) i + 1);
            }
        }
    });
    return assetIndex;
}

auto PlacedScene::materialInstances() const -> const std::map<std::string, MaterialInstance>& {
    primsByAsset();
    return instanceIndex;
}

// A use with a gizmo's session opinion under it is walked afresh, not taken from the kept walks.
auto ViewScene::overridesUnder(const std::string& usePath) const -> bool {
    if (localOverrides.empty()) {
        return false;
    }
    return std::ranges::any_of(localOverrides, [&](const auto& entry) { return primpath::isAtOrUnder(entry.first, usePath); });
}

auto ViewScene::buildWalk(const WorldContent& content, bool rootIsPrim, Purpose purpose, const std::string& material, bool strong, const std::string& overrideBase, PrimId root)
    -> std::shared_ptr<const ContentWalk> {
    stats.walksBuilt++;
    auto walkRoot = root != noPrim ? root : (rootIsPrim ? (PrimId) 0 : noPrim);
    auto out = std::make_shared<ContentWalk>();
    out->version = content.version;
    auto prims = std::make_shared<ContentTransforms>();
    struct State {
        std::string path;
        glm::mat4 world = glm::mat4(1.0f);
        bool absolute = false;
        Purpose purpose = Purpose::Default;
        std::string material;
        bool strong = false;
        int32_t lodRootItem = -1; // under a level of a LOD-group root: the root's item and the level
        uint32_t lodLevel = 0;
    };
    std::function<void(PrimId, const State&)> walk = [&](PrimId id, const State& parent) {
        const auto& worldPrim = content.prims[id];
        State state;
        state.path = id == walkRoot ? std::string("/") : primpath::child(parent.path, worldPrim.name);
        glm::mat4 local(worldPrim.localTransform);
        if (!overrideBase.empty() && worldPrim.xformable) {
            if (auto authored = localOverrides.find(primpath::join(overrideBase, state.path)); authored != localOverrides.end()) {
                local = authored->second;
            }
        }
        state.absolute = parent.absolute;
        state.lodRootItem = parent.lodRootItem;
        state.lodLevel = parent.lodLevel;
        if (!worldPrim.xformable) {
            state.world = parent.world;
        } else if (worldPrim.resetsXformStack) {
            state.world = local;
            state.absolute = true;
        } else {
            state.world = parent.world * local;
        }
        // A LOD item's own visibility is for readers that don't select LOD; the drawn level is shown whatever it authors.
        if (!worldPrim.active || !worldPrim.defined || worldPrim.abstract || (worldPrim.invisible && !worldPrim.lodItem)) {
            return;
        }
        state.purpose = worldPrim.purpose.value_or(parent.purpose);
        state.material = parent.material;
        state.strong = parent.strong;
        if (!parent.strong && worldPrim.binding) {
            state.material = worldPrim.binding->materialAsset;
            state.strong = worldPrim.binding->strongerThanDescendants;
        }
        (*prims)[state.path] = {.local = local, .world = state.world, .xformable = worldPrim.xformable, .resetsXformStack = worldPrim.resetsXformStack, .absolute = state.absolute};
        if (id != walkRoot && !content.pointInstancers.empty() && content.isInstancerPrototype(id)) {
            // A PointInstancer's prototype beneath it is drawn per point, not where it is.
            return;
        }
        WalkItem prim{.kind = WalkItem::Kind::Prim,
                      .path = state.path,
                      .world = state.world,
                      .absolute = state.absolute,
                      .prim = &worldPrim,
                      .id = id,
                      .purpose = state.purpose,
                      .material = state.material,
                      .strongBinding = state.strong,
                      .camera = worldPrim.typeName == "Camera",
                      .payload = content.payloads.contains(id),
                      .lodRoot = content.lodRoots.contains(id) && content.lodRoots.at(id).streams,
                      .light = content.lights.contains(id),
                      .variants = !worldPrim.variantSets.empty(),
                      .lodGroupRoot = content.lodRoots.contains(id) && !content.lodRoots.at(id).streams,
                      .lodRootItem = state.lodRootItem,
                      .lodLevel = state.lodLevel};
        bool drawsMesh = !worldPrim.meshAsset.empty();
        if (drawsMesh) {
            prim.subsets = std::ranges::any_of(worldPrim.children, [&](PrimId child) { return content.prims[child].binding.has_value(); });
        }
        int32_t primItem = -1;
        if (drawsMesh || prim.camera || prim.payload || prim.lodRoot || prim.light || prim.variants || prim.lodGroupRoot) {
            auto index = (uint32_t) out->items.size();
            primItem = (int32_t) index;
            if (drawsMesh) {
                out->meshItems.push_back(index);
                if (!std::ranges::contains(out->meshAssets, worldPrim.meshAsset)) {
                    out->meshAssets.push_back(worldPrim.meshAsset);
                }
            }
            if (prim.camera || prim.payload || prim.lodRoot || prim.variants) {
                out->rowItems.push_back(index);
            }
            out->items.push_back(std::move(prim));
        }
        if (content.pointInstancers.contains(id)) {
            out->items.push_back({.kind = WalkItem::Kind::PointInstancer,
                                  .path = state.path,
                                  .world = state.world,
                                  .absolute = state.absolute,
                                  .id = id,
                                  .purpose = state.purpose,
                                  .material = state.material,
                                  .strongBinding = state.strong,
                                  .lodRootItem = state.lodRootItem,
                                  .lodLevel = state.lodLevel});
        }
        if (worldPrim.prototype >= 0) {
            out->items.push_back({.kind = WalkItem::Kind::Instance,
                                  .path = state.path,
                                  .world = state.world,
                                  .absolute = state.absolute,
                                  .purpose = state.purpose,
                                  .material = state.material,
                                  .strongBinding = state.strong,
                                  .content = worldPrim.prototype,
                                  .lodRootItem = state.lodRootItem,
                                  .lodLevel = state.lodLevel});
            return;
        }
        if (auto lod = content.lodRoots.find(id); lod != content.lodRoots.end() && !lod->second.streams) {
            // A LOD-group root's levels are walked like its other children, what is under a level tagged with the root's item and the
            // level: the renderer draws the level the root's group picks.
            for (PrimId child : worldPrim.children) {
                auto level = std::ranges::find(lod->second.levels, child);
                if (level == lod->second.levels.end()) {
                    walk(child, state);
                    continue;
                }
                State levelState = state;
                levelState.lodRootItem = primItem;
                levelState.lodLevel = (uint32_t) (level - lod->second.levels.begin());
                walk(child, levelState);
            }
            return;
        }
        if (auto lod = content.lodRoots.find(id); lod != content.lodRoots.end()) {
            // A level's link to its content changes at resolution without the content changing: it is read where the content is placed.
            for (uint32_t i = 0; i < lod->second.levels.size(); i++) {
                auto standIn = lod->second.levels[i];
                out->items.push_back({.kind = WalkItem::Kind::Level,
                                      .path = primpath::child(state.path, content.prims[standIn].name),
                                      .world = state.world,
                                      .absolute = state.absolute,
                                      .id = standIn,
                                      .purpose = state.purpose,
                                      .material = state.material,
                                      .strongBinding = state.strong,
                                      .root = id,
                                      .level = i});
            }
            return;
        }
        for (PrimId child : worldPrim.children) {
            walk(child, state);
        }
    };
    State top{.path = "/", .world = glm::mat4(1.0f), .absolute = false, .purpose = purpose, .material = material, .strong = strong};
    if (walkRoot != noPrim) {
        walk(walkRoot, top);
    } else if (!content.prims.empty()) {
        // The empty scene's stage has no pseudo-root.
        for (PrimId child : content.prims[0].children) {
            walk(child, top);
        }
    }
    out->transforms = std::move(prims);
    return out;
}

auto ViewScene::walkOf(Placement::Kind kind, int32_t index, const WorldContent& content, Purpose purpose, const std::string& material, bool strong, const std::string& usePath, PrimId root)
    -> std::shared_ptr<const ContentWalk> {
    bool rootIsPrim = kind == Placement::Kind::Level;
    if (overridesUnder(usePath)) {
        return buildWalk(content, rootIsPrim, purpose, material, strong, usePath, root);
    }
    auto key = std::format("{}{} {} {} {} {} {}", kindChar(kind), index, root, content.version, (int) purpose, strong ? 1 : 0, material);
    if (auto it = walks.find(key); it != walks.end()) {
        return it->second;
    }
    auto built = buildWalk(content, rootIsPrim, purpose, material, strong, {}, root);
    walks[key] = built;
    return built;
}

auto ViewScene::contentOf(const World& w, Placement::Kind kind, int32_t index) const -> const WorldContent& {
    if (kind == Placement::Kind::Stage || index < 0) {
        return w.stage;
    }
    return w.contents[(size_t) index];
}

auto ViewScene::touchSlot(uint32_t slot) -> void {
    if (slot < slotCountBefore) {
        slotsBefore.touch(slot, drawn.meshInstances[slot]);
    }
}

// A slot's instance, with the uses of its mesh and material counted.
auto ViewScene::setSlot(uint32_t slot, const RenderMeshInstance& instance) -> void {
    touchSlot(slot);
    const auto& before = drawn.meshInstances[slot];
    if (before.alive) {
        countUse(meshUses, before.mesh.index, -1);
        countUse(materialUses, before.material.index, -1);
    }
    drawn.meshInstances.edit(slot) = instance;
    if (instance.alive) {
        countUse(meshUses, instance.mesh.index, 1);
        countUse(materialUses, instance.material.index, 1);
    }
}

auto ViewScene::countUse(std::vector<uint32_t>& uses, uint32_t index, int delta) -> void {
    if (index >= uses.size()) {
        uses.resize(std::max<size_t>(index + 1, uses.size() * 2), 0);
    }
    uses[index] += delta;
}

auto ViewScene::streamRootSlot(const std::string& path) -> uint32_t {
    if (auto it = streamRootSlots.find(path); it != streamRootSlots.end()) {
        return it->second;
    }
    uint32_t slot = 0;
    if (auto free = freeStreamRootSlots.takeLowest()) {
        slot = *free;
    } else {
        slot = streamRootSlotCount++;
    }
    streamRootSlots[path] = slot;
    return slot;
}

auto ViewScene::allocSlot() -> uint32_t {
    if (auto slot = freeSlots.takeLowest()) {
        return *slot;
    }
    drawn.meshInstances.push_back(RenderMeshInstance{.alive = false});
    return (uint32_t) drawn.meshInstances.size() - 1;
}

auto ViewScene::freeSlot(uint32_t slot) -> void {
    setSlot(slot, RenderMeshInstance{.alive = false});
    freeSlots.insert(slot);
}

auto ViewScene::allocPrim(const std::string& path) -> uint32_t {
    uint32_t prim = 0;
    if (auto free = freePrims.takeLowest()) {
        prim = *free;
        primPaths.edit(prim - 1) = path;
    } else {
        primPaths.push_back(path);
        assetsByPrim.push_back(nullptr);
        prim = (uint32_t) primPaths.size();
    }
    return prim;
}

// Its path stays until the index is taken again: clearing it would copy the path chunk a published snapshot shares, and only a live instance's
// prim is named. Its assets go, as what a drawn prim uses.
auto ViewScene::freePrim(uint32_t prim) -> void {
    if (assetsByPrim[prim - 1]) {
        assetsByPrim.edit(prim - 1).reset();
    }
    if (lightsByPrim.erase(prim) > 0) {
        lightsChanged = true;
    }
    freePrims.insert(prim);
}

// What a placement counts for while it is in the tree: the placements and drawn ones, its content's placements (and the version placed),
// the library entries it holds while not drawn, and its walks' uses, through which the mesh assets it names keep their packs.
auto ViewScene::useNode(const Placement& node, int delta) -> void {
    placementCount += delta;
    for (auto index : node.heldMeshes) {
        countUse(meshUses, index, delta);
    }
    for (auto index : node.heldMaterials) {
        countUse(materialUses, index, delta);
    }
    if (node.drawn) {
        drawnPlacementCount += delta;
        for (const auto& root : node.roots) {
            if (!root.listed) {
                continue;
            }
            if (delta > 0) {
                auto& placed = placedRoots[root.path];
                placed.row = root.row;
                placed.uses++;
            } else if (auto it = placedRoots.find(root.path); it != placedRoots.end() && --it->second.uses == 0) {
                placedRoots.erase(it);
            }
        }
    }
    if (node.kind == Placement::Kind::Prototype || node.kind == Placement::Kind::Level) {
        auto key = ((int64_t) node.kind << 32) | (int64_t) (uint32_t) node.content;
        auto& count = contentPlacements[key];
        count += delta;
        if (count == 0) {
            contentPlacements.erase(key);
            placedVersions.erase(key);
        } else {
            placedVersions[key] = node.version;
        }
    }
    std::vector<const ContentWalk*> seen;
    for (const auto& segment : node.segments) {
        const auto* walk = segment.walk.get();
        if (std::ranges::contains(seen, walk)) {
            continue;
        }
        seen.push_back(walk);
        auto& uses = walkUses[walk];
        bool first = uses == 0;
        uses += delta;
        bool last = uses == 0;
        if (last) {
            walkUses.erase(walk);
        }
        if (!first && !last) {
            continue;
        }
        for (const auto& meshAsset : walk->meshAssets) {
            if (first) {
                meshNames[meshAsset]++;
            } else if (auto it = meshNames.find(meshAsset); it != meshNames.end() && --it->second == 0) {
                meshNames.erase(it);
            }
        }
    }
}

auto ViewScene::releasePlacement(const Placement& node) -> void {
    for (auto slot : node.slots) {
        freeSlot(slot);
    }
    for (auto prim : node.prims) {
        freePrim(prim);
    }
    for (auto group : node.lodGroups) {
        freeLodGroup(group);
    }
    useNode(node, -1);
    for (const auto& child : node.children) {
        releasePlacement(*child);
    }
    for (const auto& root : node.roots) {
        for (const auto& level : root.levels) {
            if (level) {
                releasePlacement(*level);
            }
        }
    }
}

auto lodRootKey(int32_t content, const std::string& pathInContent) -> std::string {
    return std::format("{}:{}", content, pathInContent);
}

auto ViewScene::allocLodGroup() -> uint32_t {
    if (auto group = freeLodGroups.takeLowest()) {
        return *group;
    }
    drawn.lodGroups.push_back(RenderLodGroup{});
    lodGroupInfo.emplace_back();
    lodGroupPaths.push_back({});
    lodGroupSources.push_back(nullptr);
    return (uint32_t) drawn.lodGroups.size() - 1;
}

auto ViewScene::setLodGroup(uint32_t group, const RenderLodGroup& value) -> void {
    if (group < lodGroupCountBefore) {
        lodGroupsBefore.touch(group, drawn.lodGroups[group]);
    }
    drawn.lodGroups.edit(group) = value;
}

auto ViewScene::freeLodGroup(uint32_t group) -> void {
    setLodGroup(group, RenderLodGroup{});
    if (auto it = lodGroupByPath.find(lodGroupInfo[group].path); it != lodGroupByPath.end() && it->second == group) {
        lodGroupByPath.erase(it);
    }
    lodGroupInfo[group] = {};
    if (!lodGroupPaths[group].empty()) {
        lodGroupPaths.edit(group).clear();
    }
    if (lodGroupSources[group] != nullptr) {
        lodGroupSources.edit(group) = nullptr;
    }
    freeLodGroups.insert(group);
}

auto ViewScene::forcedLevelOf(const LodGroupInfo& info) const -> int32_t {
    if (info.levelCount == 0) {
        return -1;
    }
    if (auto hand = handLevels.find(info.path); hand != handLevels.end()) {
        return (int32_t) std::min(hand->second, info.levelCount - 1);
    }
    if (!heuristicOn || chooseLodHeuristic(info.heuristics, LodDomain::Imaging, lodPreferenceNow) < 0) {
        return (int32_t) info.defaultLevel;
    }
    return -1;
}

auto ViewScene::lodGroupOf(const LodGroupInfo& info) const -> RenderLodGroup {
    RenderLodGroup group{
        .toWorld = info.toWorld,
        .toRoot = glm::inverse(info.toWorld),
        .levelCount = info.levelCount,
        .defaultLevel = info.defaultLevel,
        .forcedLevel = forcedLevelOf(info),
        .alive = true,
    };
    auto chosen = chooseLodHeuristic(info.heuristics, LodDomain::Imaging, lodPreferenceNow);
    if (chosen < 0) {
        return group;
    }
    // The thresholds as the view's tuning has them: an override of the authored root's, the bias, the bands dropped with blending off.
    auto heuristic = tunedLodHeuristic(info.heuristics[(size_t) chosen], *tuning);
    // A distance is measured in metres on the GPU: its thresholds and bands too.
    float scale = 1.0f;
    if (heuristic.kind == LodHeuristicKind::Distance) {
        scale = (float) composer->world().metersPerUnit;
        group.kind = RenderLodKind::Distance;
        group.point = heuristic.center;
        if (heuristic.box) {
            group.hasBox = true;
            group.boxMin = (*heuristic.box)[0];
            group.boxMax = (*heuristic.box)[1];
        }
    } else {
        auto worldMin = glm::vec3(info.toWorld * glm::vec4(heuristic.extent[0], 1.0f));
        auto worldMax = glm::vec3(info.toWorld * glm::vec4(heuristic.extent[1], 1.0f));
        group.center = glm::vec3(info.toWorld * glm::vec4((heuristic.extent[0] + heuristic.extent[1]) * 0.5f, 1.0f));
        group.radius = glm::length(worldMax - worldMin) * 0.5f;
    }
    auto boundaries = info.levelCount > 0 ? info.levelCount - 1 : 0;
    group.thresholdCount = (uint32_t) std::min<size_t>(heuristic.thresholds.size(), boundaries);
    for (uint32_t t = 0; t < group.thresholdCount; t++) {
        group.thresholds[t] = heuristic.thresholds[t] * scale;
    }
    group.blendCount = (uint32_t) std::min<size_t>(heuristic.blendThresholds.size(), group.thresholdCount);
    for (uint32_t t = 0; t < group.blendCount; t++) {
        group.blendThresholds[t] = heuristic.blendThresholds[t] * scale;
    }
    return group;
}

auto ViewScene::refreshLodGroups(const std::string& path) -> void {
    auto refresh = [this](uint32_t group) {
        const auto& current = drawn.lodGroups[group];
        if (!current.alive) {
            return;
        }
        auto next = lodGroupOf(lodGroupInfo[group]);
        if (!(next == current)) {
            setLodGroup(group, next);
        }
    };
    if (!path.empty()) {
        if (auto it = lodGroupByPath.find(path); it != lodGroupByPath.end()) {
            refresh(it->second);
        }
        return;
    }
    for (uint32_t group = 0; group < drawn.lodGroups.size(); group++) {
        refresh(group);
    }
}

auto ViewScene::touched(const std::string& path) const -> bool {
    if (std::ranges::any_of(overridesMoved, [&](const std::string& moved) { return primpath::isAtOrUnder(moved, path); })) {
        return true;
    }
    if (rootsToCheck.empty()) {
        return false;
    }
    if (path == "/" || rootsToCheck.contains(path)) {
        return true;
    }
    auto prefix = path + "/";
    auto it = rootsToCheck.lower_bound(prefix);
    return it != rootsToCheck.end() && it->starts_with(prefix);
}

auto ViewScene::wantAsset(Placement& node, const std::string& assetId, AssetKind kind) -> void {
    if (failedAssets.contains(assetId) || std::ranges::contains(node.waiting, assetId)) {
        return;
    }
    node.waiting.push_back(assetId);
    if (kind == AssetKind::Mesh) {
        node.ownWait.meshes++;
    } else if (kind == AssetKind::Material) {
        node.ownWait.materials++;
    } else {
        node.ownWait.textures++;
    }
    passWanted.emplace_back(assetId, kind);
}

auto ViewScene::wantMaterial(const std::string& key, Placement& node) -> void {
    if (key.empty()) {
        return;
    }
    const auto& resolved = resolveMaterial(key);
    if (resolved.pack == nullptr) {
        wantAsset(node, resolved.packId, AssetKind::Material);
        return;
    }
    for (const auto& texture : resolved.textures) {
        if (!texture.empty() && !texturePacks.contains(texture)) {
            wantAsset(node, texture, AssetKind::Texture);
        }
    }
}

auto ViewScene::resolveBinding(const std::string& meshAsset, const std::string& boundMaterial, bool strongBinding, const Prim* subsetsOf, const WorldContent& content)
    -> std::shared_ptr<const ResolvedBinding> {
    // Prims of the same mesh bound to the same material share what they resolve to; a mesh with subset bindings resolves per prim.
    std::string key;
    if (subsetsOf == nullptr) {
        key = std::format("{}\n{}\n{}", meshAsset, boundMaterial, strongBinding ? 1 : 0);
        if (auto it = resolvedBindings.find(key); it != resolvedBindings.end()) {
            return it->second;
        }
    }
    auto out = std::make_shared<ResolvedBinding>();
    const auto& meshPack = meshPacks.at(meshAsset);
    std::optional<std::array<float, 3>> displayColor;
    if (meshPack.hasDisplayColor) {
        displayColor = meshPack.displayColor;
    }
    auto uses = std::make_shared<PrimAssets>();
    uses->ids = {meshAsset, meshAsset.substr(0, meshAsset.find('#'))};
    auto useMaterial = [&](const std::string& materialAsset) {
        if (materialAsset.empty()) {
            return;
        }
        const auto& resolved = resolveMaterial(materialAsset);
        uses->ids.push_back(resolved.packId);
        if (resolved.pack && !uses->instances.contains(materialAsset)) {
            auto& binding = uses->instances[materialAsset];
            binding.pack = resolved.pack;
            for (const auto& input : binding.pack->inputs) {
                auto var = input.parameter("varname");
                if (!var || var->value.strings.empty()) {
                    continue;
                }
                const auto& requested = var->value.strings.front();
                if (requested.empty() || requested == meshPack.uvSet || std::ranges::contains(binding.fallbacks, requested, &UvFallback::requested)) {
                    continue;
                }
                binding.fallbacks.push_back({requested, meshPack.uvSet});
                auto warning = std::format("{}\n{}\n{}\n{}", meshAsset, materialAsset, requested, meshPack.uvSet);
                if (reportedUvFallbacks.insert(warning).second) {
                    LOG_WARNING("Scene", "MaterialUvFallback", meshAsset)
                        .text(std::format("{} requests UV set {}. {} uses {}.", resolved.packId, requested, meshAsset, meshPack.uvSet.empty() ? "default coordinates" : meshPack.uvSet))
                        .field("material", materialAsset)
                        .field("requested", requested)
                        .field("packed", meshPack.uvSet);
                }
            }
        }
        for (const auto& texture : resolved.textures) {
            if (!texture.empty()) {
                uses->ids.push_back(texture);
            }
        }
    };
    for (const auto& submesh : meshPack.submeshes) {
        if (submesh.subsetPath.empty() || subsetsOf == nullptr) {
            out->materials.push_back(material(boundMaterial, submesh.subsetPath.empty() ? displayColor : std::nullopt));
            useMaterial(boundMaterial);
        } else {
            // The subset's own binding, unless an ancestor's is stronger; a subset has no display colour of its own.
            auto name = submesh.subsetPath.substr(submesh.subsetPath.rfind('/') + 1);
            std::string subsetMaterial = boundMaterial;
            for (PrimId child : subsetsOf->children) {
                const auto& subset = content.prims[child];
                if (subset.name == name && subset.binding && !strongBinding) {
                    subsetMaterial = subset.binding->materialAsset;
                }
            }
            out->materials.push_back(material(subsetMaterial, std::nullopt));
            useMaterial(subsetMaterial);
        }
    }
    for (auto handle : out->materials) {
        const auto* materialData = materialLibrary.get(handle);
        bool cuts = materialData != nullptr && materialData->cutout();
        out->cutout.push_back(cuts);
        out->decal.push_back(materialData != nullptr && materialData->decal);
    }
    std::ranges::sort(uses->ids);
    auto [last, end] = std::ranges::unique(uses->ids);
    uses->ids.erase(last, end);
    out->uses = std::move(uses);
    if (!key.empty()) {
        resolvedBindings[key] = out;
    }
    return out;
}

namespace {

// What a placement and everything below it waits for: its waiting assets, and its pending roots with their levels' counts.
auto pendingOf(const Placement& node) -> uint32_t {
    auto pending = (uint32_t) node.waiting.size();
    for (const auto& child : node.children) {
        pending += child->pending;
    }
    for (const auto& root : node.roots) {
        if (root.pending) {
            pending++;
        }
        for (const auto& level : root.levels) {
            if (level) {
                pending += level->pending;
            }
        }
    }
    return pending;
}

// What a placement and what is placed in it wait for (PlacementWait): a LOD root counts by its coarsest level's placement, or as one level
// composing while that isn't linked yet.
auto waitOf(const Placement& node) -> PlacementWait {
    auto wait = node.ownWait;
    for (const auto& child : node.children) {
        wait += child->wait;
    }
    for (const auto& root : node.roots) {
        if (root.levels.empty()) {
            continue;
        }
        if (const auto& floor = root.levels.back()) {
            wait += floor->wait;
        } else {
            wait.composing++;
        }
    }
    return wait;
}

// The level a root draws (the switch rule): the finest loaded level, not finer than the one it wants, whose placement waits for nothing;
// while none does, its coarsest loaded, as it arrives. Never a level finer than the one it wants: with none loaded at or coarser than it,
// nothing (a hole, which the streaming record counts).
auto drawnLevelOf(const LodRoot& lod, uint32_t desired, const std::vector<const Placement*>& levels) -> std::optional<uint32_t> {
    if (lod.loaded.empty()) {
        return std::nullopt;
    }
    // Loaded levels are finest first.
    for (uint32_t level : lod.loaded) {
        if (level < desired || level >= levels.size()) {
            continue;
        }
        if (levels[level] != nullptr && levels[level]->wait.total() == 0) {
            return level;
        }
    }
    auto coarsest = *std::ranges::max_element(lod.loaded);
    if (coarsest < desired) {
        return std::nullopt;
    }
    return coarsest;
}

} // namespace

auto ViewScene::syncPlacement(const std::shared_ptr<Placement>& node, const PlacementSpec& spec, bool mine) -> std::shared_ptr<Placement> {
    // The stage, each LOD level and each point instancer are zones of their own, following the World's structure (an instancer's value: its
    // points placed); prototype instances, tens of thousands in a full pass, count toward the level or instancer that holds them.
    static const uint32_t syncStageLocation = profile::registerSourceLocation("SyncStage", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t syncLevelLocation = profile::registerSourceLocation("SyncLevel", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t syncInstancerLocation = profile::registerSourceLocation("SyncInstancer", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t syncChildrenLocation = profile::registerSourceLocation("SyncChildren", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t syncKeptRootsLocation = profile::registerSourceLocation("SyncRoots", profile::Group::Scene, profile::Level::Detail);
    bool zoned = spec.kind == Placement::Kind::Stage || spec.kind == Placement::Kind::Level;
    profile::ScopedZone zone(spec.kind == Placement::Kind::Stage ? syncStageLocation : syncLevelLocation, zoned);
    profile::ScopedZone instancerZone(syncInstancerLocation, spec.kind == Placement::Kind::Instancer);
    // The scene thread's alone when no published tree holds it: then it changes in place, else as a copy.
    mine = mine && node && node.use_count() == 1;
    const auto& w = composer->world();
    auto version = contentOf(w, spec.kind == Placement::Kind::Instancer ? spec.contentKind : spec.kind, spec.content).version;
    bool rebuild = !node;
    if (!rebuild) {
        const auto& n = *node;
        rebuild = n.kind != spec.kind || n.content != spec.content || n.contentKind != spec.contentKind || n.instancer != spec.instancer || n.version != version || n.path != spec.path ||
                  n.world != spec.world || n.purpose != spec.purpose || n.material != spec.material || n.strong != spec.strong || n.lodTag != spec.lodTag || n.lodDepth != spec.lodDepth || n.drawn != spec.drawn ||
                  n.lodGroup != spec.lodGroup || n.lodGroupLevel != spec.lodGroupLevel || n.streamRoot != spec.streamRoot;
    }
    if (!rebuild) {
        rebuild = std::ranges::any_of(overridesMoved, [&](const std::string& moved) { return primpath::isAtOrUnder(moved, spec.path); });
    }
    if (!rebuild) {
        rebuild = std::ranges::any_of(node->waiting, [this](const std::string& asset) { return arrived.contains(asset); });
    }
    // Drawn before and not now, and nothing else changed: its instances go, their entries held, without building it again.
    bool undraw = rebuild && node && node->drawn && !spec.drawn;
    if (undraw) {
        auto drawnSpec = spec;
        drawnSpec.drawn = true;
        const auto& n = *node;
        undraw = n.kind == drawnSpec.kind && n.content == drawnSpec.content && n.contentKind == drawnSpec.contentKind && n.instancer == drawnSpec.instancer && n.version == version &&
                 n.path == drawnSpec.path && n.world == drawnSpec.world && n.purpose == drawnSpec.purpose && n.material == drawnSpec.material && n.strong == drawnSpec.strong &&
                 n.lodTag == drawnSpec.lodTag && n.lodDepth == drawnSpec.lodDepth && n.lodGroup == drawnSpec.lodGroup && n.lodGroupLevel == drawnSpec.lodGroupLevel && n.streamRoot == drawnSpec.streamRoot &&
                 !std::ranges::any_of(overridesMoved, [&](const std::string& moved) { return primpath::isAtOrUnder(moved, spec.path); }) &&
                 !std::ranges::any_of(node->waiting, [this](const std::string& asset) { return arrived.contains(asset); });
    }
    if (undraw) {
        static const uint32_t undrawLocation = profile::registerSourceLocation("Undraw", profile::Group::Scene, profile::Level::Detail);
        profile::ScopedZone undrawZone(undrawLocation, zoned);
        return undrawPlacement(node, mine);
    }
    if (rebuild) {
        return buildPlacement(node, spec, version, mine);
    }
    std::shared_ptr<Placement> out;
    auto edit = [&]() -> Placement& {
        passEdited = true;
        if (!out) {
            out = mine ? node : std::make_shared<Placement>(*node);
        }
        return *out;
    };
    // A child that waits for nothing, with no root changed and no gizmo move under it, stays as it is.
    {
        profile::ScopedZone childrenZone(syncChildrenLocation, zoned);
        for (size_t i = 0; i < node->children.size(); i++) {
            const auto& child = node->children[i];
            if (!fullPass && child->pending == 0 && !touched(child->path)) {
                continue;
            }
            PlacementSpec childSpec{.kind = child->kind,
                                    .content = child->content,
                                    .contentKind = child->contentKind,
                                    .instancer = child->instancer,
                                    .path = child->path,
                                    .world = child->world,
                                    .purpose = child->purpose,
                                    .material = child->material,
                                    .strong = child->strong,
                                    .lodTag = child->lodTag,
                                    .lodDepth = child->lodDepth,
                                    .streamRoot = child->streamRoot,
                                    .drawn = child->drawn,
                                    .lodGroup = child->lodGroup,
                                    .lodGroupLevel = child->lodGroupLevel};
            auto next = syncPlacement(child, childSpec, mine);
            if (next != child) {
                edit().children[i] = next;
            }
        }
    }
    {
        profile::ScopedZone rootsZone(syncKeptRootsLocation, zoned);
        syncRoots(*node, edit, mine, false);
    }
    const auto& now = out ? *out : *node;
    auto pending = pendingOf(now);
    if (pending != now.pending) {
        edit().pending = pending;
    }
    auto wait = waitOf(now);
    if (!(wait == now.wait)) {
        edit().wait = wait;
    }
    return out ? out : node;
}

// A drawn placement no longer drawn (a level its root switched away from, kept for the unload delay): its slots, prim indices and groups are
// freed, the mesh and material entries its slots drew with held instead, and what is placed in it is undrawn the same way.
auto ViewScene::undrawPlacement(const std::shared_ptr<Placement>& node, bool mine) -> std::shared_ptr<Placement> {
    passEdited = true;
    auto out = mine ? node : std::make_shared<Placement>(*node);
    useNode(*out, -1);
    for (auto slot : out->slots) {
        const auto& instance = drawn.meshInstances[slot];
        if (instance.alive) {
            out->heldMeshes.push_back(instance.mesh.index);
            out->heldMaterials.push_back(instance.material.index);
        }
        freeSlot(slot);
    }
    for (auto prim : out->prims) {
        freePrim(prim);
    }
    for (auto group : out->lodGroups) {
        freeLodGroup(group);
    }
    out->slots.clear();
    out->prims.clear();
    out->lodGroups.clear();
    out->lights.clear();
    out->cameras.clear();
    out->payloads.clear();
    out->variantPrims.clear();
    out->instancerRow.reset();
    out->drawn = false;
    useNode(*out, 1);
    for (auto& child : out->children) {
        PlacementSpec childSpec{.kind = child->kind,
                                .content = child->content,
                                .contentKind = child->contentKind,
                                .instancer = child->instancer,
                                .path = child->path,
                                .world = child->world,
                                .purpose = child->purpose,
                                .material = child->material,
                                .strong = child->strong,
                                .lodTag = child->lodTag,
                                .lodDepth = child->lodDepth,
                                .streamRoot = child->streamRoot,
                                .drawn = false,
                                .lodGroup = child->lodGroup,
                                .lodGroupLevel = child->lodGroupLevel};
        child = syncPlacement(child, childSpec, mine);
    }
    auto edit = [&]() -> Placement& {
        return *out;
    };
    syncRoots(*out, edit, mine, true);
    out->pending = pendingOf(*out);
    out->wait = waitOf(*out);
    return out;
}

auto ViewScene::buildPlacement(const std::shared_ptr<Placement>& old, const PlacementSpec& spec, uint64_t version, bool mine) -> std::shared_ptr<Placement> {
    passBuilt++;
    const auto& w = composer->world();
    // Its instances are placed again in the slots and prim indices it had, in order, so an instance that didn't change changes nothing for the
    // renderer; what it has left over is freed, what it lacks is taken from the free lists.
    std::vector<uint32_t> oldSlots;
    std::vector<uint32_t> oldPrims;
    std::vector<uint32_t> oldGroups;
    std::vector<std::shared_ptr<Placement>> previousChildren;
    std::vector<PlacedRoot> previousRoots;
    bool wasDrawn = old && old->drawn;
    // A stage or level placement's build in its stages; the tens of thousands of instance placements count toward their level.
    bool zoned = spec.kind == Placement::Kind::Stage || spec.kind == Placement::Kind::Level;
    if (old) {
        static const uint32_t unuseLocation = profile::registerSourceLocation("UnuseOld", profile::Group::Scene, profile::Level::Detail);
        profile::ScopedZone unuseZone(unuseLocation, zoned);
        oldSlots = old->slots;
        oldPrims = old->prims;
        oldGroups = old->lodGroups;
        useNode(*old, -1);
    }
    std::shared_ptr<Placement> node;
    if (old && mine) {
        node = old;
        previousChildren = std::move(node->children);
        previousRoots = std::move(node->roots);
    } else {
        node = std::make_shared<Placement>();
        if (old) {
            previousChildren = old->children;
            previousRoots = old->roots;
        }
    }
    node->kind = spec.kind;
    node->content = spec.content;
    node->contentKind = spec.contentKind;
    node->instancer = spec.instancer;
    node->version = version;
    node->path = spec.path;
    node->world = spec.world;
    node->purpose = spec.purpose;
    node->material = spec.material;
    node->strong = spec.strong;
    node->lodTag = spec.lodTag;
    node->lodDepth = spec.lodDepth;
    node->streamRoot = spec.streamRoot;
    node->drawn = spec.drawn;
    node->lodGroup = spec.lodGroup;
    node->lodGroupLevel = spec.lodGroupLevel;
    node->lodGroups.clear();
    node->segments.clear();
    node->slots.clear();
    node->prims.clear();
    node->lights.clear();
    node->waiting.clear();
    node->ownWait = {};
    node->heldMeshes.clear();
    node->heldMaterials.clear();
    node->children.clear();
    node->roots.clear();
    node->cameras.clear();
    node->payloads.clear();
    node->variantPrims.clear();
    node->instancerRow.reset();
    size_t slotCursor = 0;
    size_t primCursor = 0;
    size_t groupCursor = 0;
    auto takeGroup = [&]() -> uint32_t {
        if (groupCursor < oldGroups.size()) {
            return oldGroups[groupCursor++];
        }
        return allocLodGroup();
    };
    auto takeSlot = [&]() -> uint32_t {
        if (slotCursor < oldSlots.size()) {
            return oldSlots[slotCursor++];
        }
        return allocSlot();
    };
    auto takePrim = [&](const std::string& path) -> uint32_t {
        if (primCursor < oldPrims.size()) {
            auto prim = oldPrims[primCursor++];
            if (primPaths[prim - 1] != path) {
                primPaths.edit(prim - 1) = path;
            }
            if (lightsByPrim.erase(prim) > 0) {
                lightsChanged = true;
            }
            return prim;
        }
        return allocPrim(path);
    };

    static const uint32_t walksLocation = profile::registerSourceLocation("PlacementWalks", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t segmentsLocation = profile::registerSourceLocation("PlaceSegments", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t leftoversLocation = profile::registerSourceLocation("FreeLeftovers", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t useLocation = profile::registerSourceLocation("UseNode", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t rootsLocation = profile::registerSourceLocation("SyncRoots", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t indexLocation = profile::registerSourceLocation("IndexPrevious", profile::Group::Scene, profile::Level::Detail);
    static const uint32_t rowsLocation = profile::registerSourceLocation("PlaceRows", profile::Group::Scene, profile::Level::Detail);
    if (zoned) {
        profile::beginZone(walksLocation);
    }
    auto contentKind = placedContentKind(*node);
    const auto& content = contentOf(w, contentKind, spec.content);
    if (spec.kind == Placement::Kind::Instancer) {
        // A segment per shown point: its prototype's walk, at a path of its own (the prototype's, then "#" and the point's id).
        const auto& data = content.pointInstancers.at(spec.instancer);
        std::vector<std::shared_ptr<const ContentWalk>> prototypeWalks;
        std::vector<std::string> prototypePaths;
        auto instancerInContent = content.path(spec.instancer);
        for (PrimId prototype : data.prototypes) {
            if (prototype == noPrim) {
                prototypeWalks.push_back(nullptr);
                prototypePaths.emplace_back();
                continue;
            }
            auto inContent = content.path(prototype);
            prototypePaths.push_back(spec.path + inContent.substr(std::min(inContent.size(), instancerInContent.size())));
            prototypeWalks.push_back(walkOf(contentKind, spec.content, content, spec.purpose, spec.material, spec.strong, prototypePaths.back(), prototype));
        }
        for (size_t point = 0; point < data.protoIndices.size(); point++) {
            auto which = data.protoIndices[point];
            if (data.visible[point] == 0 || which >= prototypeWalks.size() || !prototypeWalks[which]) {
                continue;
            }
            auto id = data.ids.empty() ? (int64_t) point : data.ids[point];
            node->segments.push_back({.walk = prototypeWalks[which], .path = std::format("{}#{}", prototypePaths[which], id), .world = spec.world * glm::mat4(data.transforms[point])});
        }
        if (spec.drawn) {
            node->instancerRow = SceneInstancer{.path = spec.path, .points = (uint32_t) data.protoIndices.size(), .visiblePoints = (uint32_t) node->segments.size(), .prototypes = prototypePaths};
        }
        // The SyncInstancer zone syncPlacement opened: the points this instancer places.
        profile::zoneValue(node->segments.size());
    } else {
        node->segments.push_back({.walk = walkOf(spec.kind, spec.content, content, spec.purpose, spec.material, spec.strong, spec.path), .path = spec.path, .world = spec.world});
    }
    if (zoned) {
        profile::endZone();
    }

    std::unordered_map<std::string, size_t> previousByPath;
    {
        profile::ScopedZone indexZone(indexLocation, zoned);
        for (size_t i = 0; i < previousChildren.size(); i++) {
            previousByPath[previousChildren[i]->path] = i;
        }
    }
    std::vector<bool> kept(previousChildren.size(), false);
    auto adopt = [&](const PlacementSpec& childSpec) {
        std::shared_ptr<Placement> previous;
        if (auto it = previousByPath.find(childSpec.path); it != previousByPath.end() && !kept[it->second]) {
            kept[it->second] = true;
            previous = std::move(previousChildren[it->second]);
        }
        node->children.push_back(syncPlacement(previous, childSpec, mine));
    };

    {
        profile::ScopedZone stageZone(segmentsLocation, zoned);
        // The value: the walk items placed, over every segment.
        uint64_t itemsPlaced = 0;
        for (uint32_t s = 0; s < node->segments.size(); s++) {
            const auto& segment = node->segments[s];
            const auto& items = segment.walk->items;
            itemsPlaced += items.size();
            // The group slot + 1 of each LOD-group root item in this segment, as its item is reached (before its levels' items).
            std::unordered_map<int32_t, uint32_t> groupOfItem;
            {
                profile::ScopedZone rowsZone(rowsLocation, zoned && spec.drawn);
                if (spec.drawn) {
                    for (auto index : segment.walk->rowItems) {
                        const auto& item = items[index];
                        auto world = unitScale * (item.absolute ? item.world : segment.world * item.world);
                        auto path = primpath::join(segment.path, item.path);
                        if (item.camera) {
                            node->cameras.push_back({.path = path, .worldTransform = world});
                        }
                        if (item.variants) {
                            node->variantPrims.push_back({.path = path, .sets = item.prim->variantSets});
                        }
                        if (!item.payload) {
                        } else if (auto payload = content.payloads.find(item.id); payload != content.payloads.end()) {
                            ScenePayload placed = {.path = path, .assetIds = payload->second.assetIds, .loaded = payload->second.loaded};
                            if (const auto& hint = payload->second.extentsHint) {
                                placed.worldBounds = AABB{.min = (*hint)[0], .max = (*hint)[1]}.transformed(world);
                            }
                            node->payloads.push_back(std::move(placed));
                        }
                    }
                }
            }
            for (uint32_t i = 0; i < items.size(); i++) {
                const auto& item = items[i];
                auto world = item.absolute ? item.world : segment.world * item.world;
                auto path = primpath::join(segment.path, item.path);
                // The LOD group and level its instances are tagged with: its root's in this segment, else the one this placement is under.
                uint32_t tagGroup = spec.lodGroup;
                uint32_t tagLevel = spec.lodGroupLevel;
                // How many LOD roots its instances are under: the placement's, and one more under a root in this segment.
                uint32_t tagDepth = spec.lodDepth;
                if (item.lodRootItem >= 0) {
                    auto group = groupOfItem.find(item.lodRootItem);
                    tagGroup = group != groupOfItem.end() ? group->second : 0;
                    tagLevel = item.lodLevel;
                    tagDepth = spec.lodDepth + 1;
                    if (tagLevel >= RenderLodGroup::maxLevels) {
                        // A level past the group's: not drawn (the composer says so).
                        continue;
                    }
                }
                if (item.kind == WalkItem::Kind::Instance) {
                    adopt({.kind = Placement::Kind::Prototype,
                           .content = item.content,
                           .contentKind = Placement::Kind::Prototype,
                           .path = path,
                           .world = world,
                           .purpose = item.purpose,
                           .material = item.material,
                           .strong = item.strongBinding,
                           .lodTag = spec.lodTag,
                           .lodDepth = tagDepth,
                           .streamRoot = spec.streamRoot,
                           .drawn = spec.drawn,
                           .lodGroup = tagGroup,
                           .lodGroupLevel = tagLevel});
                    continue;
                }
                if (item.kind == WalkItem::Kind::PointInstancer) {
                    adopt({.kind = Placement::Kind::Instancer,
                           .content = spec.content,
                           .contentKind = contentKind,
                           .instancer = item.id,
                           .path = path,
                           .world = world,
                           .purpose = item.purpose,
                           .material = item.material,
                           .strong = item.strongBinding,
                           .lodTag = spec.lodTag,
                           .lodDepth = tagDepth,
                           .streamRoot = spec.streamRoot,
                           .drawn = spec.drawn,
                           .lodGroup = tagGroup,
                           .lodGroupLevel = tagLevel});
                    continue;
                }
                if (item.lodGroupRoot && spec.drawn) {
                    // A group where the root is placed: its heuristics and transform, from which its record is made under the preference
                    // (lodGroupOf), its default and forced level.
                    const auto& lod = content.lodRoots.at(item.id);
                    LodGroupInfo info{
                        .path = path,
                        .defaultLevel = 0,
                        .levelCount = (uint32_t) std::min<size_t>(lod.levels.size(), RenderLodGroup::maxLevels),
                        .heuristics = lod.heuristics,
                        .toWorld = unitScale * world,
                        .key = lodRootKey(spec.content, content.path(item.id)),
                    };
                    if (info.levelCount > 0) {
                        info.defaultLevel = std::min(lod.defaultIndex, info.levelCount - 1);
                        auto group = lodGroupOf(info);
                        auto slot = takeGroup();
                        node->lodGroups.push_back(slot);
                        if (auto stale = lodGroupByPath.find(lodGroupInfo[slot].path); stale != lodGroupByPath.end() && stale->second == slot && lodGroupInfo[slot].path != path) {
                            lodGroupByPath.erase(stale);
                        }
                        lodGroupInfo[slot] = std::move(info);
                        lodGroupByPath[path] = slot;
                        if (lodGroupPaths[slot] != path) {
                            lodGroupPaths.edit(slot) = path;
                        }
                        const auto& source = lodGroupSources[slot];
                        if (source == nullptr || source->key != lodGroupInfo[slot].key || source->depth != tagDepth + 1 || source->heuristics != lod.heuristics ||
                            source->levels.size() != lod.levels.size()) {
                            auto made = std::make_shared<LodGroupSource>();
                            made->key = lodGroupInfo[slot].key;
                            made->depth = tagDepth + 1;
                            made->heuristics = lod.heuristics;
                            for (PrimId level : lod.levels) {
                                made->levels.push_back(content.prims[level].name);
                            }
                            lodGroupSources.edit(slot) = std::move(made);
                        }
                        if (!(drawn.lodGroups[slot] == group)) {
                            setLodGroup(slot, group);
                        }
                        groupOfItem[(int32_t) i] = slot + 1;
                    }
                }
                if (item.kind == WalkItem::Kind::Level) {
                    continue;
                }
                if (item.lodRoot) {
                    const auto& lod = content.lodRoots.at(item.id);
                    PlacedRoot root{.segment = s, .item = i, .path = path};
                    // A LOD root in a point's prototype ("<prototype>#<id>/…") draws its default level and isn't the heuristic's to choose.
                    root.listed = path.find('#') == std::string::npos;
                    root.levels.resize(lod.levels.size());
                    auto& row = root.row;
                    row.path = path;
                    for (PrimId level : lod.levels) {
                        row.levels.push_back(content.prims[level].name);
                        auto payload = content.payloads.find(level);
                        row.levelPayloads.push_back(payload != content.payloads.end() ? payload->second.assetIds : std::vector<std::string>{});
                    }
                    row.heuristics = lod.heuristics;
                    row.key = lodRootKey(spec.content, content.path(item.id));
                    row.defaultIndex = lod.defaultIndex;
                    row.depth = tagDepth + 1;
                    row.worldTransform = unitScale * world;
                    auto previous = std::ranges::find(previousRoots, path, &PlacedRoot::path);
                    if (previous != previousRoots.end()) {
                        root.drawn = previous->drawn;
                        root.pending = previous->pending;
                        for (size_t level = 0; level < root.levels.size() && level < previous->levels.size(); level++) {
                            root.levels[level] = std::move(previous->levels[level]);
                        }
                    }
                    if (spec.drawn && root.listed && (!wasDrawn || previous == previousRoots.end())) {
                        passNewRoots = true;
                    }
                    node->roots.push_back(std::move(root));
                }
                if (item.light && spec.drawn) {
                    // Every light takes a prim index, whatever the renderer makes of it (collectLights): one that doesn't light says why.
                    const auto& light = content.lights.at(item.id);
                    auto prim = takePrim(path);
                    node->prims.push_back(prim);
                    node->lights.push_back(prim);
                    if (assetsByPrim[prim - 1]) {
                        assetsByPrim.edit(prim - 1).reset();
                    }
                    lightsByPrim[prim] = PlacedLight{.light = light, .worldTransform = unitScale * world};
                    lightsChanged = true;
                    if (light.shape == LightShape::Dome) {
                        // A dome is the scene's sky: its image is asked for as a material's texture is, and the pass that holds it makes the
                        // environment (collectEnvironment).
                        if (!light.texture.empty() && !texturePacks.contains(light.texture)) {
                            wantAsset(*node, light.texture, AssetKind::Texture);
                        }
                        if (light.texture.ends_with(".exr") && !texturePacks.contains(light.texture + "#specular")) {
                            wantAsset(*node, light.texture + "#specular", AssetKind::Texture);
                        }
                    }
                }
                const auto& worldPrim = *item.prim;
                if (worldPrim.meshAsset.empty() || !drawsPurpose(item.purpose)) {
                    continue;
                }
                // What it draws with: the mesh, its binding's material and the subsets' own, each asked for while it isn't held.
                wantMaterial(item.material, *node);
                if (item.subsets && !item.strongBinding) {
                    for (PrimId child : worldPrim.children) {
                        const auto& subset = content.prims[child];
                        if (subset.binding) {
                            wantMaterial(subset.binding->materialAsset, *node);
                        }
                    }
                }
                if (!meshPacks.contains(worldPrim.meshAsset)) {
                    wantAsset(*node, worldPrim.meshAsset, AssetKind::Mesh);
                    continue;
                }
                auto meshHandle = mesh(worldPrim.meshAsset);
                if (!meshHandle) {
                    continue;
                }
                auto resolved = resolveBinding(worldPrim.meshAsset, item.material, item.strongBinding, item.subsets ? &worldPrim : nullptr, content);
                if (!spec.drawn) {
                    // Not drawn: it holds the entries it would draw with, so drawing it (the root switching to it) uploads nothing.
                    node->heldMeshes.push_back(meshHandle.index);
                    for (auto material : resolved->materials) {
                        node->heldMaterials.push_back(material.index);
                    }
                    continue;
                }
                const auto* meshData = meshLibrary.get(meshHandle);
                auto worldTransform = unitScale * world;
                auto prim = takePrim(path);
                node->prims.push_back(prim);
                if (assetsByPrim[prim - 1] != resolved->uses) {
                    assetsByPrim.edit(prim - 1) = resolved->uses;
                }
                for (size_t sub = 0; sub < meshData->submeshes.size(); sub++) {
                    const auto& submesh = meshData->submeshes[sub];
                    auto slot = takeSlot();
                    RenderMeshInstance instance{
                        .mesh = meshHandle,
                        .material = resolved->materials[sub],
                        .prim = prim,
                        .worldTransform = worldTransform,
                        // Its own submesh's box: each instance is culled apart from the prim's other submeshes.
                        .worldBounds = submesh.bounds.transformed(worldTransform),
                        .indexOffset = submesh.indexOffset,
                        .indexCount = submesh.indexCount,
                        .meshletOffset = submesh.meshletOffset,
                        .meshletCount = submesh.meshletCount,
                        .doubleSided = meshData->doubleSided,
                        .cutout = resolved->cutout[sub],
                        .decal = resolved->decal[sub],
                        .lodLevel = tagGroup != 0 ? tagLevel + 1 : spec.lodTag,
                        .lodDepth = tagGroup != 0 || spec.lodTag != 0 ? tagDepth : 0,
                        .lodGroup = tagGroup,
                        .streamRoot = spec.streamRoot,
                    };
                    if (!(drawn.meshInstances[slot] == instance)) {
                        setSlot(slot, instance);
                    }
                    node->slots.push_back(slot);
                }
            }
        }
        if (zoned) {
            profile::zoneValue(itemsPlaced);
        }
    }
    {
        profile::ScopedZone stageZone(leftoversLocation, zoned);
        for (; slotCursor < oldSlots.size(); slotCursor++) {
            freeSlot(oldSlots[slotCursor]);
        }
        for (; primCursor < oldPrims.size(); primCursor++) {
            freePrim(oldPrims[primCursor]);
        }
        for (; groupCursor < oldGroups.size(); groupCursor++) {
            freeLodGroup(oldGroups[groupCursor]);
        }
        for (size_t i = 0; i < previousChildren.size(); i++) {
            if (!kept[i] && previousChildren[i]) {
                releasePlacement(*previousChildren[i]);
            }
        }
        for (const auto& previous : previousRoots) {
            if (std::ranges::find(node->roots, previous.path, &PlacedRoot::path) != node->roots.end()) {
                continue;
            }
            for (const auto& level : previous.levels) {
                if (level) {
                    releasePlacement(*level);
                }
            }
        }
    }
    {
        profile::ScopedZone stageZone(useLocation, zoned);
        useNode(*node, 1);
    }
    auto edit = [&]() -> Placement& {
        return *node;
    };
    {
        profile::ScopedZone stageZone(rootsLocation, zoned);
        syncRoots(*node, edit, mine, true);
    }
    node->pending = pendingOf(*node);
    node->wait = waitOf(*node);
    return node;
}

auto ViewScene::syncRoots(const Placement& node, const std::function<Placement&()>& edit, bool mine, bool all) -> void {
    const auto& w = composer->world();
    const auto& content = contentOf(w, placedContentKind(node), node.content);
    for (size_t r = 0; r < node.roots.size(); r++) {
        const auto& root = node.roots[r];
        // A settled root (drawing the level it wants) with no change to its desired level and nothing below it waiting stays as it is.
        bool levelsPending = std::ranges::any_of(root.levels, [](const std::shared_ptr<Placement>& level) { return level && level->pending > 0; });
        if (!all && !fullPass && !root.pending && !levelsPending && !touched(root.path)) {
            continue;
        }
        const auto& segment = node.segments[root.segment];
        const auto& rootItem = segment.walk->items[root.item];
        const auto& lod = content.lodRoots.at(rootItem.id);
        auto rootWorld = rootItem.absolute ? rootItem.world : segment.world * rootItem.world;
        auto desired = w.desiredLevel(root.path, lod);
        auto isLoaded = [&](uint32_t i) {
            return i < lod.levels.size() && content.prims[lod.levels[i]].linkedContent >= 0 && std::ranges::contains(lod.loaded, i);
        };
        // A level's placement as the spec says, drawn when it is `drawnLevel`; released when it isn't loaded. Read through the node, which
        // edit() may replace with a copy holding the same pointers.
        std::vector<const Placement*> levelsNow(lod.levels.size(), nullptr);
        auto syncLevel = [&](uint32_t i, std::optional<uint32_t> drawnLevel, bool replace) {
            // Replacing one synced already: taken out of the node being edited, so a node only the tree holds changes in place.
            std::shared_ptr<Placement> taken;
            if (replace) {
                taken = std::move(edit().roots[r].levels[i]);
            }
            const auto& current = replace ? taken : node.roots[r].levels[i];
            levelsNow[i] = nullptr;
            if (!isLoaded(i)) {
                if (current) {
                    releasePlacement(*current);
                }
                if (replace || current) {
                    edit().roots[r].levels[i] = nullptr;
                }
                return;
            }
            auto standIn = lod.levels[i];
            PlacementSpec spec{.kind = Placement::Kind::Level,
                               .content = content.prims[standIn].linkedContent,
                               .contentKind = Placement::Kind::Level,
                               .path = primpath::child(root.path, content.prims[standIn].name),
                               .world = rootWorld,
                               .purpose = rootItem.purpose,
                               .material = rootItem.material,
                               .strong = rootItem.strongBinding,
                               .lodTag = i + 1,
                               .lodDepth = node.lodDepth + 1,
                               .streamRoot = node.drawn && root.listed ? streamRootSlot(root.path) + 1 : 0,
                               .drawn = node.drawn && drawnLevel == i};
            auto next = syncPlacement(current, spec, mine);
            levelsNow[i] = next.get();
            if (replace || next != current) {
                edit().roots[r].levels[i] = std::move(next);
            }
        };
        // The level placements first, the level drawn before still drawn (the coarsest loaded at first, which is what a root draws while
        // nothing is ready): the root then picks from what they wait for, so it switches in the pass the last piece arrives.
        std::optional<uint32_t> before = root.drawn;
        if (!before || !std::ranges::contains(lod.loaded, *before)) {
            before = lod.loaded.empty() ? std::nullopt : std::optional<uint32_t>(*std::ranges::max_element(lod.loaded));
        }
        for (uint32_t i = 0; i < lod.levels.size(); i++) {
            syncLevel(i, before, false);
        }
        auto drawnLevel = drawnLevelOf(lod, desired, levelsNow);
        if (drawnLevel != before && node.drawn) {
            // The level drawn now is built drawn, the one before undrawn.
            if (before && *before < lod.levels.size()) {
                syncLevel(*before, drawnLevel, true);
            }
            if (drawnLevel && *drawnLevel < lod.levels.size()) {
                syncLevel(*drawnLevel, drawnLevel, true);
            }
        }
        if (drawnLevel != root.drawn) {
            if (node.drawn && root.drawn && drawnLevel) {
                if (*drawnLevel < *root.drawn) {
                    passSwitchedFiner++;
                } else {
                    passSwitchedCoarser++;
                }
                if (passFirstSwitched.empty()) {
                    passFirstSwitched = std::format("{} {} -> {}", root.path, *root.drawn, *drawnLevel);
                }
            }
            edit().roots[r].drawn = drawnLevel;
        }
        // Pending while it doesn't draw the level it wants, or a level it loads isn't linked yet (still composing): a later pass places it.
        bool pending = !drawnLevel || *drawnLevel != desired;
        for (auto level : lod.loaded) {
            if (level < lod.levels.size() && content.prims[lod.levels[level]].linkedContent < 0) {
                pending = true;
            }
        }
        if (pending != node.roots[r].pending) {
            edit().roots[r].pending = pending;
        }
        if (root.listed) {
            // The row's state: what it wants, draws and holds, set by hand or not, and while it wants a level it doesn't draw yet, what that
            // level waits for (its placement's count, or one level composing while it isn't linked).
            std::optional<PlacementWait> waiting;
            if (drawnLevel && *drawnLevel != desired && std::ranges::contains(lod.loaded, desired) && desired < lod.levels.size()) {
                if (levelsNow[desired] != nullptr) {
                    waiting = levelsNow[desired]->wait;
                } else {
                    waiting = PlacementWait{.composing = 1};
                }
            }
            std::vector<std::optional<PlacementWait>> levelWaits(lod.levels.size());
            for (size_t i = 0; i < levelsNow.size(); i++) {
                if (levelsNow[i] != nullptr) {
                    levelWaits[i] = levelsNow[i]->wait;
                }
            }
            const auto& row = node.roots[r].row;
            bool setByHand = handLevels.contains(root.path);
            uint32_t streamSlot = node.drawn ? streamRootSlot(root.path) + 1 : 0;
            if (row.desired != desired || row.drawn != drawnLevel || row.loaded != lod.loaded || row.setByHand != setByHand || row.waiting != waiting || row.levelWaits != levelWaits ||
                row.streamSlot != streamSlot) {
                auto& changed = edit().roots[r].row;
                changed.streamSlot = streamSlot;
                changed.desired = desired;
                changed.drawn = drawnLevel;
                changed.loaded = lod.loaded;
                changed.setByHand = setByHand;
                changed.waiting = waiting;
                changed.levelWaits = std::move(levelWaits);
                if (node.drawn) {
                    if (auto placed = placedRoots.find(root.path); placed != placedRoots.end()) {
                        placed->second.row = changed;
                    }
                }
            }
        }
    }
}

// One placement pass: the stage placed as the World is now, looking only where something changed; then the slots it touched as changes for
// the renderer, the library entries the slots use, the lights, and the assets the placements want and lack asked for.
auto ViewScene::place() -> void {
    PROFILE_ZONE("Place", Scene);
    placeNeeded = false;
    auto start = std::chrono::steady_clock::now();
    materialByAsset.clear();
    resolvedBindings.clear();
    resolvedMaterials.clear();
    passWanted.clear();
    passBuilt = 0;
    passEdited = false;
    passNewRoots = false;
    passSwitchedFiner = 0;
    passSwitchedCoarser = 0;
    passFirstSwitched.clear();
    const auto& w = composer->world();
    auto scale = glm::mat4(1.0f);
    if (w.metersPerUnit != 1.0) {
        scale = glm::scale(glm::mat4(1.0f), glm::vec3((float) w.metersPerUnit));
    }
    if (scale != unitScale) {
        unitScale = scale;
        resetPlacements = true;
    }
    if (resetPlacements) {
        resetPlacements = false;
        if (tree) {
            releasePlacement(*tree);
        }
        tree.reset();
    }
    // A placed content composed again (repacked, or let go and composed again) changes where it is placed: every placement is looked at.
    fullPass = std::ranges::any_of(placedVersions, [&](const auto& entry) {
        auto kind = (Placement::Kind) (entry.first >> 32);
        auto index = (int32_t) (uint32_t) entry.first;
        if (index < 0 || (size_t) index >= w.contents.size()) {
            return true;
        }
        // A content released (emptied: no level reaches it any more) goes with the placement of the level that held it, not everywhere.
        const auto& content = contentOf(w, kind, index);
        return content.version != entry.second && !content.prims.empty();
    });
    PlacementSpec stage{.kind = Placement::Kind::Stage, .content = -1, .contentKind = Placement::Kind::Stage, .path = "/"};
    std::shared_ptr<Placement> next;
    {
        PROFILE_ZONE("PlaceSync", Scene);
        next = syncPlacement(tree, stage, true);
    }
    bool changed = next != tree || passBuilt > 0 || passEdited || !slotsBefore.empty() || drawn.meshInstances.size() != slotCountBefore || lightsChanged ||
                   !lodGroupsBefore.empty() || drawn.lodGroups.size() != lodGroupCountBefore;
    tree = std::move(next);
    overridesMoved.clear();
    rootsToCheck.clear();
    arrived.clear();
    requestAssets(passWanted, false);
    passWanted.clear();
    stats.places++;
    evaluateNeeded = evaluateNeeded || passNewRoots;
    if (!changed) {
        return;
    }

    PROFILE_ZONE("PlaceChanges", Scene);
    SceneChanges changes;
    if (changed) {
        static const uint32_t dropStaleWalksLocation = profile::registerSourceLocation("DropStaleWalks", profile::Group::Scene, profile::Level::Detail);
        profile::beginZone(dropStaleWalksLocation);
        profile::zoneValue(walks.size());
        // Kept walks of contents composed again since are dropped.
        std::erase_if(walks, [&](const auto& entry) {
            const auto& key = entry.first;
            auto index = std::atoi(key.c_str() + 1);
            const WorldContent* content = nullptr;
            if (key[0] == 'S') {
                content = &w.stage;
            } else if (index < (int) w.contents.size()) {
                content = &w.contents[(size_t) index];
            }
            return content == nullptr || content->version != entry.second->version;
        });
        profile::endZone();
        lightsChanged = false;
        std::map<uint32_t, SceneLight> domes;
        auto environment = collectEnvironment(domes);
        auto previousLights = std::move(drawn.lights);
        collectLights(std::move(domes));
        changes.lightsChanged = drawn.lights != previousLights;
        if (environment != drawn.environment) {
            drawn.environment = environment;
            changes.environmentChanged = true;
            changes.environment = environment;
            if (environment) {
                LOG_EVENT("Scene", "EnvironmentChanged", primPaths[environment->primHandle.index - 1])
                    .text(std::format("the sky is {}'s image", primPaths[environment->primHandle.index - 1]))
                    .field("radiance", (double) glm::length(environment->radiance));
            } else {
                LOG_EVENT("Scene", "EnvironmentChanged", "(none)").text("no sky: the clear colour, and no light from a dome");
            }
        }
    }
    static const uint32_t libraryInUseLocation = profile::registerSourceLocation("LibraryInUse", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(libraryInUseLocation);
    // Library entries first, so the instances below name only what the renderer has been told about.
    std::set<uint32_t> meshesNow;
    std::set<uint32_t> materialsNow;
    std::set<uint32_t> texturesNow;
    for (uint32_t index = 0; index < meshUses.size(); index++) {
        if (meshUses[index] > 0) {
            meshesNow.insert(index);
        }
    }
    if (drawn.environment) {
        texturesNow.insert(drawn.environment->texture.index);
        if (drawn.environment->reflections) {
            texturesNow.insert(drawn.environment->reflections.index);
        }
    }
    for (uint32_t index = 0; index < materialUses.size(); index++) {
        if (materialUses[index] == 0) {
            continue;
        }
        materialsNow.insert(index);
        if (const auto* material = materialLibrary.get(MaterialHandle{index})) {
            for (auto [texture, address] : material->bindings()) {
                if (texture) {
                    texturesNow.insert(texture.index);
                }
            }
        }
    }
    profile::endZone();
    collectChanges(meshesNow, materialsNow, texturesNow, changes);
    static const uint32_t releaseUnusedPacksLocation = profile::registerSourceLocation("ReleaseUnusedPacks", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(releaseUnusedPacksLocation);
    // A pack no placement names and no library entry holds any more (its level unloaded after its entry went) is released.
    for (auto pack = meshPacks.begin(); pack != meshPacks.end();) {
        if (meshNames.contains(pack->first) || meshLibrary.find(pack->first)) {
            ++pack;
            continue;
        }
        releaseMeshPack(pack->second);
        pack = meshPacks.erase(pack);
    }
    profile::endZone();

    static const uint32_t slotChangesLocation = profile::registerSourceLocation("SlotChanges", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(slotChangesLocation);
    uint32_t added = 0;
    uint32_t removed = 0;
    uint32_t updated = 0;
    static const uint32_t changedSlotsLocation = profile::registerSourceLocation("ChangedSlots", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(changedSlotsLocation);
    profile::zoneValue(slotsBefore.entries().size());
    for (const auto& [slot, before] : slotsBefore.entries()) {
        const auto& now = drawn.meshInstances[slot];
        if (now == before) {
            continue;
        }
        changes.instances.emplace_back(slot, now);
        if (before.alive && now.alive) {
            updated++;
        } else if (now.alive) {
            added++;
        } else {
            removed++;
        }
    }
    profile::endZone();
    static const uint32_t newSlotsLocation = profile::registerSourceLocation("NewSlots", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(newSlotsLocation);
    profile::zoneValue(drawn.meshInstances.size() - std::min<size_t>(slotCountBefore, drawn.meshInstances.size()));
    for (auto slot = slotCountBefore; slot < drawn.meshInstances.size(); slot++) {
        changes.instances.emplace_back(slot, drawn.meshInstances[slot]);
        if (drawn.meshInstances[slot].alive) {
            added++;
        }
    }
    profile::endZone();
    static const uint32_t clearSlotsLocation = profile::registerSourceLocation("ClearSlotsBefore", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(clearSlotsLocation);
    slotsBefore.clear();
    profile::endZone();
    slotCountBefore = (uint32_t) drawn.meshInstances.size();
    changes.slotCount = slotCountBefore;
    profile::endZone();
    static const uint32_t lodGroupChangesLocation = profile::registerSourceLocation("LodGroupChanges", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(lodGroupChangesLocation);
    // The groups touched, against what they held, and the new ones.
    auto groupChanges = changes.lodGroups.size();
    for (const auto& [group, before] : lodGroupsBefore.entries()) {
        if (!(drawn.lodGroups[group] == before)) {
            changes.lodGroups.emplace_back(group, drawn.lodGroups[group]);
        }
    }
    for (auto group = lodGroupCountBefore; group < drawn.lodGroups.size(); group++) {
        changes.lodGroups.emplace_back(group, drawn.lodGroups[group]);
    }
    lodGroupsBefore.clear();
    lodGroupCountBefore = (uint32_t) drawn.lodGroups.size();
    changes.lodGroupCount = lodGroupCountBefore;
    auto groupsChanged = (uint32_t) (changes.lodGroups.size() - groupChanges);
    profile::endZone();
    static const uint32_t addChangesLocation = profile::registerSourceLocation("AddChanges", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(addChangesLocation);
    addChanges(std::move(changes));
    profile::endZone();
    if (!changed) {
        return;
    }

    // A streaming root no longer placed gives its slot back; its levels' draws went with its placements.
    for (auto it = streamRootSlots.begin(); it != streamRootSlots.end();) {
        if (placedRoots.contains(it->first)) {
            ++it;
            continue;
        }
        freeStreamRootSlots.insert(it->second);
        it = streamRootSlots.erase(it);
    }

    static const uint32_t shareDrawsLocation = profile::registerSourceLocation("ShareDraws", profile::Group::Scene, profile::Level::Detail);
    profile::beginZone(shareDrawsLocation);
    // What the snapshots read: the lists are shared in chunks, so this copies only their chunk pointers.
    auto built = std::make_shared<PlacedScene>();
    built->drawn = drawn;
    built->lights = sceneLights;
    built->lightsRevision = lightsRevision;
    built->placements = tree;
    built->primPaths = primPaths;
    built->assetsByPrim = assetsByPrim;
    built->lodGroupPaths = lodGroupPaths;
    built->lodGroupSources = lodGroupSources;
    placedScene = std::move(built);
    profile::endZone();
    inputsRevision++;
    if (passSwitchedFiner + passSwitchedCoarser > 0) {
        LOG_EVENT("Scene", "LevelsSwitched", id)
            .text(std::format("{} roots draw another level: {} finer, {} coarser (first: {})", passSwitchedFiner + passSwitchedCoarser, passSwitchedFiner, passSwitchedCoarser, passFirstSwitched))
            .field("finer", (int64_t) passSwitchedFiner)
            .field("coarser", (int64_t) passSwitchedCoarser);
    }
    auto ms = msSince(start);
    stats.lastPlaceMs = ms;
    stats.placementsBuilt = passBuilt;
    stats.instancesAdded = added;
    stats.instancesRemoved = removed;
    stats.instancesUpdated = updated;
    stats.placements = placementCount;
    stats.placementsDrawn = drawnPlacementCount;
    stats.walksKept = walks.size();
    stats.lodGroups = (uint32_t) (drawn.lodGroups.size() - freeLodGroups.size());
    stats.lodGroupsChanged = groupsChanged;
    LOG_EVENT("Scene", "PlacementsChanged", id)
        .text(std::format("{} placements built of {} ({} drawn){}: {} slots added, {} removed, {} updated, {} LOD groups changed of {}, in {:.1f} ms",
                          passBuilt,
                          placementCount,
                          drawnPlacementCount,
                          fullPass ? ", every placement looked at" : "",
                          added,
                          removed,
                          updated,
                          groupsChanged,
                          stats.lodGroups,
                          ms))
        .field("lodGroups", (int64_t) stats.lodGroups)
        .field("lodGroupsChanged", (int64_t) groupsChanged)
        .field("built", (int64_t) passBuilt)
        .field("placements", (int64_t) placementCount)
        .field("drawn", (int64_t) drawnPlacementCount)
        .field("full", fullPass)
        .field("added", (int64_t) added)
        .field("removed", (int64_t) removed)
        .field("updated", (int64_t) updated)
        .field("ms", ms);
}

// The scene's sky: the first dome light, by its prim's full path as the direct lights are ordered, that can be one, its image an HDR lat-long the asset server packed with its
// irradiance. While that image is on its way there is no sky, not the next dome's. `domes` gets what became of each. The image's frame has its
// pole on +Z (packedtexture.h): a world direction goes into the dome's own space, then its pole axis (Z, Y, or the stage's up axis for "scene")
// onto +Z.
auto ViewScene::collectEnvironment(std::map<uint32_t, SceneLight>& domes) -> std::optional<RenderEnvironment> {
    PROFILE_ZONE_DETAIL("CollectEnvironment", Scene);
    const auto& w = composer->world();
    std::optional<RenderEnvironment> environment;
    bool chosen = false;
    // Not by prim index: those are taken again as payloads come and go, so their order is that of loading.
    std::vector<uint32_t> domePrims;
    for (const auto& [prim, placed] : lightsByPrim) {
        if (placed.light.shape == LightShape::Dome) {
            domePrims.push_back(prim);
        }
    }
    std::ranges::sort(domePrims, {}, [this](uint32_t prim) -> const std::string& { return primPaths[prim - 1]; });
    for (auto prim : domePrims) {
        const auto& dome = lightsByPrim.at(prim);
        const auto& light = dome.light;
        auto& entry = domes[prim];
        entry = {.light = light, .worldTransform = dome.worldTransform};
        auto leaveOut = [&entry](SceneLightState state, std::string why) {
            entry.state = state;
            entry.reason = std::move(why);
        };
        if (chosen) {
            leaveOut(SceneLightState::Excluded, "the scene has a dome light before it; one sky is drawn");
            continue;
        }
        if (light.textureFormat != "latlong" && light.textureFormat != "automatic") {
            leaveOut(SceneLightState::Unsupported, std::format("its texture format is {}; only latlong is read", light.textureFormat));
            continue;
        }
        if (light.texture.empty()) {
            leaveOut(SceneLightState::Unsupported, "it has no texture");
            continue;
        }
        if (failedAssets.contains(light.texture)) {
            leaveOut(SceneLightState::Excluded, std::format("its image {} can't be had", light.texture));
            continue;
        }
        auto handle = texture(light.texture);
        const auto* desc = handle ? textureLibrary.get(handle) : nullptr;
        if (desc == nullptr) {
            chosen = true;
            leaveOut(SceneLightState::Pending, "its image is on its way");
            continue;
        }
        if (desc->format != TextureFormat::Rgb9e5 || !desc->irradiance) {
            leaveOut(SceneLightState::Unsupported, std::format("{} isn't an HDR image (OpenEXR)", light.texture));
            continue;
        }
        if (glm::determinant(glm::dmat3(dome.worldTransform)) == 0.0) {
            leaveOut(SceneLightState::Excluded, "its transform leaves it no orientation (a scale of zero)");
            continue;
        }
        chosen = true;
        entry.state = SceneLightState::Dome;
        glm::mat3 rotation;
        for (int axis = 0; axis < 3; axis++) {
            rotation[axis] = glm::normalize(glm::vec3(dome.worldTransform[axis]));
        }
        bool poleY = light.poleAxis == "Y" || (light.poleAxis == "scene" && w.upAxis != "Z");
        // Y onto +Z: (x, y, z) to (x, -z, y), which keeps the frame right-handed.
        glm::mat3 pole = poleY ? glm::mat3(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f, -1.0f, 0.0f)) : glm::mat3(1.0f);
        environment = RenderEnvironment{
            .reflections = texture(light.texture + "#specular"),
            .texture = handle,
            .radiance = light.color * (light.intensity * std::exp2(light.exposure)),
            .toImage = pole * glm::transpose(rotation),
            .irradiance = *desc->irradiance,
            .primHandle = PrimHandle{prim},
        };
    }
    return environment;
}

// Every light placed, by its prim's full path, which a reload doesn't change as it does prim indices; the ones that light directly in that order
// for the renderer. A light that doesn't light is logged once for each reason (LightUnsupported, for a dome DomeLightIgnored), and again
// when it comes back.
auto ViewScene::collectLights(std::map<uint32_t, SceneLight> domes) -> void {
    PROFILE_ZONE_DETAIL("CollectLights", Scene);
    std::vector<SceneLight> lights;
    lights.reserve(lightsByPrim.size());
    for (const auto& [prim, light] : lightsByPrim) {
        auto dome = domes.find(prim);
        auto entry = dome != domes.end() ? std::move(dome->second) : interpretLight(light.light, light.worldTransform, PrimHandle{prim});
        entry.path = primPaths[prim - 1];
        lights.push_back(std::move(entry));
    }
    std::ranges::stable_sort(lights, {}, &SceneLight::path);
    drawn.lights.clear();
    std::set<std::pair<std::string, std::string>> reported;
    for (auto& light : lights) {
        if (light.placed) {
            light.index = (uint32_t) drawn.lights.size();
            drawn.lights.push_back(*light.placed);
        }
        if (light.state != SceneLightState::Excluded && light.state != SceneLightState::Unsupported) {
            continue;
        }
        if (!lightsReported.contains({light.path, light.reason})) {
            bool dome = light.light.shape == LightShape::Dome;
            LOG_WARNING("Scene", dome ? "DomeLightIgnored" : "LightUnsupported", light.path).text(std::format("{} {} ignored: {}", lightShapeName(light.light.shape), light.path, light.reason));
        }
        reported.emplace(light.path, light.reason);
    }
    lightsReported = std::move(reported);
    if (lights != *sceneLights) {
        sceneLights = std::make_shared<const std::vector<SceneLight>>(std::move(lights));
        lightsRevision++;
    }
}
