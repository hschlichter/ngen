#include "primquery.h"

#include "primpath.h"

#include <algorithm>

namespace {

// Where a full path leads: a prim of a content, and what it inherits on the way.
struct PrimSite {
    const WorldContent* content = nullptr;
    PrimId id = 0;
    std::string path = "/";
    bool instanceProxy = false;
    std::string boundMaterial;
    bool strongBinding = false;
    glm::dmat4 worldTransform = glm::dmat4(1.0);
    bool visible = true;
    Purpose purpose = Purpose::Default;
};

// What a prim inherits from the one above it, as World::visit resolves it: the binding in force, the world transform, visibility and purpose.
auto inherit(PrimSite& site) -> void {
    const auto& prim = site.content->prims[site.id];
    if (prim.xformable) {
        site.worldTransform = prim.resetsXformStack ? prim.localTransform : site.worldTransform * prim.localTransform;
    }
    site.visible = site.visible && (!prim.invisible || prim.lodItem);
    site.purpose = prim.purpose.value_or(site.purpose);
    if (!site.strongBinding && prim.binding) {
        site.boundMaterial = prim.binding->materialAsset;
        site.strongBinding = prim.binding->strongerThanDescendants;
    }
}

// Where a prim's children are: an instance's are its prototype's, a linked LOD level's are its content's.
auto childrenSite(const World& world, const PrimSite& site) -> PrimSite {
    PrimSite out = site;
    const auto& prim = site.content->prims[site.id];
    if (prim.prototype >= 0) {
        out.content = &world.contents[(size_t) prim.prototype];
        out.id = 0;
        out.instanceProxy = true;
    }
    return out;
}

// A child stepped into: a linked LOD level is its content's root, the level prim as composed.
auto stepInto(const World& world, const PrimSite& parent, PrimId child) -> PrimSite {
    PrimSite out = parent;
    out.id = child;
    out.path = primpath::child(parent.path, parent.content->prims[child].name);
    if (auto linked = parent.content->prims[child].linkedContent; linked >= 0) {
        out.content = &world.contents[(size_t) linked];
        out.id = 0;
    }
    inherit(out);
    return out;
}

auto locate(const World& world, const std::string& path) -> std::optional<PrimSite> {
    PrimSite at;
    at.content = &world.stage;
    if (path == "/" || path.empty()) {
        return at;
    }
    if (!path.starts_with('/')) {
        return std::nullopt;
    }
    size_t start = 1;
    while (start <= path.size()) {
        auto end = path.find('/', start);
        auto name = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
        auto inside = childrenSite(world, at);
        const auto& children = inside.content->prims[inside.id].children;
        auto child = std::ranges::find_if(children, [&](PrimId id) { return inside.content->prims[id].name == name; });
        if (child == children.end()) {
            return std::nullopt;
        }
        at = stepInto(world, inside, *child);
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return at;
}

// The full path of a prim of the site's content: the site's own path, less its path in the content, joined to the prim's path there.
auto fullPathOf(const PrimSite& site, PrimId id) -> std::string {
    auto relative = site.content->path(id);
    auto siteRelative = site.content->path(site.id);
    std::string base = site.path;
    if (siteRelative != "/" && base.ends_with(siteRelative)) {
        base.resize(base.size() - siteRelative.size());
    }
    if (relative == "/") {
        return base.empty() ? std::string("/") : base;
    }
    return base == "/" ? relative : base + relative;
}

// The site's prim as the stand-in in its parent content sees it: a linked level's stand-in carries the level's payloads and its LOD item flag.
// `standInContent` holds the prim's parent (`parent`) and the prim as its child (`standIn`); null for the root.
auto info(const World& world, const PrimSite& site, const WorldContent* standInContent, PrimId parent, PrimId standIn, bool details, const std::vector<std::string>& messages) -> PrimInfo {
    const auto& content = *site.content;
    const auto& prim = content.prims[site.id];
    PrimInfo out;
    out.path = site.path;
    out.name = site.path == "/" ? std::string("/") : site.path.substr(site.path.rfind('/') + 1);
    out.typeName = prim.typeName;
    out.defined = prim.defined;
    out.abstract = prim.abstract;
    out.active = prim.active;
    out.instance = prim.prototype >= 0;
    out.instanceProxy = site.instanceProxy;
    out.purpose = prim.purpose;
    out.invisible = prim.invisible;
    if (auto root = content.lodRoots.find(site.id); root != content.lodRoots.end()) {
        out.lodRoot = true;
        out.lodStreams = root->second.streams;
        out.lodLevelCount = (uint32_t) root->second.levels.size();
    }
    if (standInContent != nullptr) {
        if (auto root = standInContent->lodRoots.find(parent); root != standInContent->lodRoots.end() && root->second.streams) {
            out.lodLevel = std::ranges::find(root->second.levels, standIn) != root->second.levels.end();
            out.lodLevelLinked = standInContent->prims[standIn].linkedContent >= 0;
        }
    }
    if (auto instancer = content.pointInstancers.find(site.id); instancer != content.pointInstancers.end()) {
        out.pointInstancer = true;
        out.instancerPoints = (uint32_t) instancer->second.protoIndices.size();
    }
    out.light = content.lights.contains(site.id);
    const PayloadPlacement* payload = nullptr;
    if (auto found = content.payloads.find(site.id); found != content.payloads.end()) {
        payload = &found->second;
    } else if (standInContent != nullptr) {
        if (auto standInPayload = standInContent->payloads.find(standIn); standInPayload != standInContent->payloads.end()) {
            payload = &standInPayload->second;
        }
    }
    out.hasPayload = payload != nullptr;
    out.payloadLoaded = payload != nullptr && payload->loaded;
    out.payloadPending = payload != nullptr && payload->pending;
    out.payloadFailed = payload != nullptr && payload->failed;
    out.loadRulesApply = site.content->kind == ContentKind::Stage && !out.lodLevel;
    auto inside = childrenSite(world, site);
    out.childCount = (uint32_t) inside.content->prims[inside.id].children.size();
    out.variantSets = prim.variantSets;
    if (!details) {
        return out;
    }
    if (payload != nullptr) {
        out.payload = *payload;
    }
    out.meshAsset = prim.meshAsset;
    out.materialAsset = prim.materialAsset;
    out.boundMaterial = site.boundMaterial;
    out.pointCount = prim.pointCount;
    out.xformable = prim.xformable;
    out.resetsXformStack = prim.resetsXformStack;
    out.localTransform = prim.localTransform;
    out.worldTransform = site.worldTransform;
    out.visible = site.visible;
    out.effectivePurpose = site.purpose;
    out.ownBinding = prim.binding;
    out.strongBinding = site.strongBinding;
    out.materialInputs = prim.materialInputs;
    if (auto light = content.lights.find(site.id); light != content.lights.end()) {
        out.lightInputs = light->second;
    }
    if (auto root = content.lodRoots.find(site.id); root != content.lodRoots.end()) {
        for (PrimId level : root->second.levels) {
            out.lodLevelNames.push_back(content.prims[level].name);
        }
        out.lodDefault = root->second.defaultIndex;
        out.lodLoaded = root->second.loaded;
        out.lodHeuristics = root->second.heuristics;
        if (root->second.streams && !root->second.levels.empty()) {
            out.lodDesired = world.desiredLevel(site.path, root->second);
            out.lodDrawn = world.drawnLevel(site.path, root->second);
        }
    }
    if (auto instancer = content.pointInstancers.find(site.id); instancer != content.pointInstancers.end()) {
        const auto& data = instancer->second;
        std::vector<uint32_t> uses(data.prototypes.size(), 0);
        for (uint32_t index : data.protoIndices) {
            if (index < uses.size()) {
                uses[index]++;
            }
        }
        for (size_t i = 0; i < data.prototypes.size(); i++) {
            auto path = data.prototypes[i] == noPrim ? std::string("(not in this content)") : fullPathOf(site, data.prototypes[i]);
            out.instancerPrototypes.emplace_back(path, uses[i]);
        }
        out.instancerVisible = (uint32_t) std::ranges::count_if(data.visible, [](uint8_t shown) { return shown != 0; });
    }
    if (prim.prototype >= 0) {
        out.prototypeIndex = prim.prototype;
        out.prototypeSource = world.contents[(size_t) prim.prototype].sourcePath;
    }
    auto prefix = site.path + ":";
    for (const auto& message : messages) {
        if (message.starts_with(prefix)) {
            out.messages.push_back(message);
        }
    }
    return out;
}

} // namespace

auto queryPrim(const World& world, const std::vector<std::string>& messages, const PrimQuery& query) -> PrimQueryAnswer {
    PrimQueryAnswer answer;
    answer.childOffset = query.childOffset;
    auto site = locate(world, query.path);
    if (!site) {
        return answer;
    }
    answer.found = true;
    // The stand-in of a linked level, in the content above, for its payload and LOD item flag.
    const WorldContent* standInContent = nullptr;
    PrimId parentId = 0;
    PrimId standIn = 0;
    if (query.path != "/" && !query.path.empty()) {
        auto parentPath = query.path.substr(0, std::max<size_t>(query.path.rfind('/'), 1));
        if (auto parent = locate(world, parentPath)) {
            auto inside = childrenSite(world, *parent);
            auto name = query.path.substr(query.path.rfind('/') + 1);
            const auto& children = inside.content->prims[inside.id].children;
            auto child = std::ranges::find_if(children, [&](PrimId id) { return inside.content->prims[id].name == name; });
            if (child != children.end()) {
                standInContent = inside.content;
                parentId = inside.id;
                standIn = *child;
            }
        }
    }
    answer.prim = info(world, *site, standInContent, parentId, standIn, query.details, messages);
    if (query.childCount == 0) {
        return answer;
    }
    auto inside = childrenSite(world, *site);
    const auto& children = inside.content->prims[inside.id].children;
    auto first = std::min<size_t>(query.childOffset, children.size());
    auto last = std::min<size_t>(first + query.childCount, children.size());
    for (size_t i = first; i < last; i++) {
        auto child = stepInto(world, inside, children[i]);
        answer.children.push_back(info(world, child, inside.content, inside.id, children[i], false, messages));
    }
    return answer;
}

auto payloadState(const PrimInfo& prim, const LoadRules& rules) -> PayloadState {
    if (prim.payloadFailed) {
        return PayloadState::Failed;
    }
    if (prim.payloadLoaded && prim.payloadPending) {
        return PayloadState::Loading;
    }
    if (prim.loadRulesApply) {
        bool wanted = rules.loads(prim.path);
        if (prim.payloadLoaded && !wanted) {
            return PayloadState::Unloading;
        }
        if (!prim.payloadLoaded && wanted) {
            return PayloadState::Loading;
        }
    }
    return prim.payloadLoaded ? PayloadState::Loaded : PayloadState::Unloaded;
}

auto payloadStateName(PayloadState state) -> const char* {
    switch (state) {
        case PayloadState::Unloaded:
            return "unloaded";
        case PayloadState::Loading:
            return "loading";
        case PayloadState::Loaded:
            return "loaded";
        case PayloadState::Unloading:
            return "unloading";
        case PayloadState::Failed:
            return "failed";
    }
    return "unloaded";
}

auto lightShapeName(LightShape shape) -> const char* {
    switch (shape) {
        case LightShape::Distant:
            return "DistantLight";
        case LightShape::Sphere:
            return "SphereLight";
        case LightShape::Rect:
            return "RectLight";
        case LightShape::Disk:
            return "DiskLight";
        case LightShape::Cylinder:
            return "CylinderLight";
        case LightShape::Dome:
            return "DomeLight";
    }
    return "DistantLight";
}

auto purposeName(Purpose purpose) -> const char* {
    switch (purpose) {
        case Purpose::Default:
            return "default";
        case Purpose::Render:
            return "render";
        case Purpose::Proxy:
            return "proxy";
        case Purpose::Guide:
            return "guide";
    }
    return "default";
}
