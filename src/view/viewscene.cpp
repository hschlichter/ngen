#include "viewscene.h"

#include "assetclient.h"
#include "log.h"
#include "packedtexture.h"
#include "profile.h"
#include "rendercvars.h"
#include "scenepack.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <utility>

namespace {

auto msSince(std::chrono::steady_clock::time_point start) -> double {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// sRGB-encodes a linear colour channel for an R8G8B8A8_SRGB texel, so sampling decodes it back to the authored colour.
auto encodeSrgb(float c) -> uint8_t {
    c = std::clamp(c, 0.0f, 1.0f);
    float s = (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
    return (uint8_t) std::lround(s * 255.0f);
}

auto toVertex(const PackVertex& vertex) -> Vertex {
    return {.position = vertex.position, .normal = vertex.normal, .color = vertex.color, .texCoord = vertex.texCoord};
}

// A packed texture as the renderer takes it; null when the bytes aren't one.
auto textureDesc(std::string_view assetId, std::span<const std::byte> bytes) -> std::shared_ptr<const TextureDesc> {
    PROFILE_ZONE_DETAIL("ReadTextureDesc", Assets);
    auto texture = readPackedTexture(bytes);
    if (!texture) {
        return nullptr;
    }
    auto desc = std::make_shared<TextureDesc>();
    desc->width = texture->width;
    desc->height = texture->height;
    desc->mipLevels = texture->mipLevels;
    if (texture->format == PackedTextureFormat::Rgb9e5) {
        desc->format = TextureFormat::Rgb9e5;
        desc->form = assetId.ends_with("#specular") ? TextureForm::Specular : TextureForm::Sky;
    } else if (texture->format == PackedTextureFormat::Rgba8Unorm) {
        desc->format = TextureFormat::Rgba8Unorm;
        desc->form = assetId.ends_with("#raw-normal") ? TextureForm::RawNormal : TextureForm::Raw;
    } else {
        desc->form = TextureForm::Colour;
    }
    desc->levels.assign(texture->levels.begin(), texture->levels.end());
    if (texture->irradiance) {
        std::array<glm::vec3, 9> irradiance;
        for (size_t i = 0; i < irradiance.size(); i++) {
            irradiance[i] = glm::vec3((*texture->irradiance)[i * 3], (*texture->irradiance)[(i * 3) + 1], (*texture->irradiance)[(i * 3) + 2]);
        }
        desc->irradiance = irradiance;
    }
    return desc;
}

} // namespace

auto decomposeTransform(const glm::mat4& local) -> Transform {
    Transform out;
    out.position = glm::vec3(local[3]);
    out.scale = glm::vec3(glm::length(glm::vec3(local[0])), glm::length(glm::vec3(local[1])), glm::length(glm::vec3(local[2])));
    glm::mat3 rotation(glm::vec3(local[0]) / out.scale.x, glm::vec3(local[1]) / out.scale.y, glm::vec3(local[2]) / out.scale.z);
    out.rotation = glm::quat_cast(rotation);
    return out;
}

ViewScene::ViewScene(AssetClient& client) : assets(client) {
    published = current;
    assets.setAnsweredCallback([this] {
        {
            std::lock_guard lock(mutex);
            answered = true;
        }
        wake.notify_one();
    });
    thread = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

ViewScene::~ViewScene() {
    assets.setAnsweredCallback({});
    thread.request_stop();
    wake.notify_one();
}

auto ViewScene::post(Request request) -> void {
    requestsPosted++;
    {
        std::lock_guard lock(mutex);
        requests.push_back(std::move(request));
    }
    wake.notify_one();
}

auto ViewScene::open(const std::string& sceneId, bool forgetCamera) -> void {
    post(OpenRequest{.id = sceneId, .forgetCamera = forgetCamera});
}

auto ViewScene::setLodLevel(const std::string& rootPath, uint32_t level) -> void {
    post(LodRequest{.root = rootPath, .level = level});
}

auto ViewScene::resetLodLevel(const std::string& rootPath) -> void {
    post(LodRequest{.root = rootPath, .level = std::nullopt});
}

auto ViewScene::setCamera(const glm::vec3& position, float fovY, float aspect) -> void {
    {
        std::lock_guard lock(mutex);
        postedCamera = CameraInput{.position = position, .fovY = fovY, .aspect = aspect};
    }
    wake.notify_one();
}

auto ViewScene::cameraAspect() const -> float {
    std::lock_guard lock(mutex);
    return postedCamera ? postedCamera->aspect : 1.0f;
}

auto ViewScene::setLodHeuristic(bool on) -> void {
    post(HeuristicRequest{.on = on});
}

auto ViewScene::setLodPreference(LodPreference preference) -> void {
    post(HeuristicRequest{.on = std::nullopt, .prefer = preference});
}

auto ViewScene::resetStreamingCounters() -> void {
    post(StreamingResetRequest{});
}

auto ViewScene::setLodTuning(std::optional<float> bias, std::optional<float> hysteresis, std::optional<bool> blending) -> void {
    post(TuningRequest{.bias = bias, .hysteresis = hysteresis, .blending = blending});
}

auto ViewScene::setPurposeShown(Purpose purpose, bool shown) -> void {
    if (purpose == Purpose::Default || purpose == Purpose::Render) {
        return;
    }
    if (shown) {
        shownPurposes.insert(purpose);
    } else {
        shownPurposes.erase(purpose);
    }
    post(PurposeRequest{.purpose = purpose, .shown = shown});
}

auto ViewScene::purposeShown(Purpose purpose) const -> bool {
    return shownPurposes.contains(purpose);
}

auto ViewScene::refresh(const std::vector<std::string>& ids, bool force) -> void {
    if (ids.empty()) {
        return;
    }
    post(RefreshRequest{.ids = ids, .force = force});
}

auto ViewScene::setLocalTransform(const std::string& path, const glm::mat4& local) -> bool {
    if (!current->placedScene->placements) {
        return false;
    }
    auto found = findTransform(*current->placedScene->placements, path);
    if (!found || !found->xformable) {
        return false;
    }
    post(TransformRequest{.path = path, .local = local});
    return true;
}

auto ViewScene::setVariantSelection(const std::string& path, const std::string& set, const std::string& variant) -> void {
    post(VariantRequest{.path = path, .set = set, .variant = variant});
}

auto ViewScene::resetVariantSelection(const std::string& path, const std::string& set) -> void {
    post(VariantRequest{.path = path, .set = set, .variant = std::nullopt});
}

auto ViewScene::setLoadRule(const std::string& path, LoadRule rule) -> void {
    post(LoadRuleRequest{.path = path, .rule = rule, .policy = std::nullopt});
}

auto ViewScene::resetLoadRule(const std::string& path) -> void {
    post(LoadRuleRequest{.path = path, .rule = std::nullopt, .policy = std::nullopt});
}

auto ViewScene::setLoadPolicy(LoadPolicy policy) -> void {
    post(LoadRuleRequest{.path = {}, .rule = std::nullopt, .policy = policy});
}

auto ViewScene::queryPrim(PrimQuery query, std::function<void(const PrimQueryAnswer&)> answer) -> void {
    auto ticket = nextQueryTicket++;
    queryCallbacks[ticket] = std::move(answer);
    post(PrimQueryRequest{.ticket = ticket, .query = std::move(query)});
}

auto ViewScene::update() -> bool {
    bool fresh = false;
    std::vector<std::pair<uint64_t, PrimQueryAnswer>> answers;
    {
        std::lock_guard lock(mutex);
        answers = std::move(answeredQueries);
        answeredQueries.clear();
        if (published != current) {
            retired.push_back(std::move(current));
            current = published;
            fresh = true;
        }
    }
    if (fresh) {
        wake.notify_one();
    }
    // Run after the lock: an answer may ask again.
    for (auto& [ticket, answer] : answers) {
        auto callback = queryCallbacks.find(ticket);
        if (callback == queryCallbacks.end()) {
            continue;
        }
        auto run = std::move(callback->second);
        queryCallbacks.erase(callback);
        run(answer);
    }
    return fresh;
}

auto ViewScene::idle() const -> bool {
    if (requestsApplied.load() != requestsPosted.load()) {
        return false;
    }
    std::lock_guard lock(mutex);
    // The snapshot taken is the latest, and it was published with nothing left to do: no request, answer or camera the scene thread hasn't
    // taken (a camera moved may want other levels), and none it took and is still working on.
    return published == current && current->idle && requests.empty() && !answered && !postedCamera.has_value() && !working;
}

auto ViewScene::takeChanges() -> SceneChanges {
    std::unique_lock lock(mutex, std::defer_lock);
    {
        PROFILE_ZONE_DETAIL("WaitSceneLock", Wait);
        lock.lock();
    }
    PROFILE_ZONE_DETAIL("TakeSceneChanges", Frame);
    auto changes = std::move(pending);
    pending = {};
    pending.slotCount = changes.slotCount;
    pending.lodGroupCount = changes.lodGroupCount;
    return changes;
}

auto ViewScene::addChanges(SceneChanges changes) -> void {
    std::lock_guard lock(mutex);
    pending.append(std::move(changes));
}

// The scene thread: requests in order, then what the asset server answered, then one compose and placement pass for the update. Nothing waits
// but the loop itself, for the next request or answer.
auto ViewScene::run(const std::stop_token& stop) -> void {
    profile::registerThread("Scene");
    while (!stop.stop_requested()) {
        std::deque<Request> taken;
        bool answers = false;
        std::vector<std::shared_ptr<const SceneSnapshot>> toFree;
        {
            std::unique_lock lock(mutex);
            auto woken = [this] {
                return !requests.empty() || answered || postedCamera.has_value() || !retired.empty();
            };
            bool work = false;
            while (!work && !stop.stop_requested()) {
                PROFILE_ZONE_DETAIL("Idle", Wait);
                work = wake.wait_for(lock, stop, profile::idleSlice, woken);
            }
            if (stop.stop_requested()) {
                return;
            }
            toFree = std::move(retired);
            retired.clear();
            // Woken only to free what the main thread let go of: no update, so nothing is published (which would hand back another).
            if (requests.empty() && !answered && !postedCamera.has_value()) {
                lock.unlock();
                PROFILE_ZONE("SceneRetire", Scene);
                toFree.clear();
                continue;
            }
            taken = std::move(requests);
            requests.clear();
            answers = answered;
            answered = false;
            working = true;
            if (postedCamera) {
                camera = postedCamera;
                postedCamera.reset();
                evaluateNeeded = true;
            }
        }
        {
            PROFILE_ZONE("SceneRetire", Scene);
            toFree.clear();
        }
        PROFILE_ZONE("SceneUpdate", Scene);
        stats.updates++;
        for (auto& request : taken) {
            apply(request);
        }
        if (answers) {
            for (const auto& assetId : assets.takeAnswered()) {
                receive(assetId);
            }
        }
        if (composeNeeded) {
            compose();
        }
        if (placeNeeded) {
            place();
        }
        // Roots placed for the first time are evaluated; levels it changes are linked and placed, which may place new roots.
        while (evaluateNeeded) {
            evaluateNeeded = false;
            if (evaluateLevels()) {
                relink();
                place();
            }
        }
        measureStreaming();
        reportReleases();
        reportAssets();
        answerQueries();
        publish();
        requestsApplied += taken.size();
    }
}

auto ViewScene::apply(Request& request) -> void {
    PROFILE_ZONE_DETAIL("SceneRequest", Scene);
    if (auto* open = std::get_if<OpenRequest>(&request)) {
        if (open->forgetCamera) {
            camera.reset();
        }
        applyOpen(open->id);
    } else if (auto* lod = std::get_if<LodRequest>(&request)) {
        // A level set by hand holds until reset; the heuristic's evaluation gives the composer what changed.
        if (lod->level) {
            handLevels[lod->root] = *lod->level;
        } else {
            handLevels.erase(lod->root);
        }
        rootsToCheck.insert(lod->root);
        // A LOD-group root's group takes the level as its forced one.
        refreshLodGroups(lod->root);
        placeNeeded = true;
        evaluateNeeded = true;
    } else if (auto* heuristic = std::get_if<HeuristicRequest>(&request)) {
        if (heuristic->on) {
            heuristicOn = *heuristic->on;
            refreshLodGroups({});
            placeNeeded = true;
        }
        if (heuristic->prefer && *heuristic->prefer != lodPreferenceNow) {
            lodPreferenceNow = *heuristic->prefer;
            LOG_EVENT("Scene", "LodPreferenceChanged", id).text(std::format("LOD roots measure by {} first", lodPreferenceName(lodPreferenceNow))).field("prefer", std::string(lodPreferenceName(lodPreferenceNow)));
            refreshLodGroups({});
            placeNeeded = true;
        }
        evaluateNeeded = true;
    } else if (std::holds_alternative<StreamingResetRequest>(request)) {
        auto roots = std::move(streamingNow.roots);
        streamingNow = {};
        streamingNow.roots = std::move(roots);
        releasedOf.clear();
        // A root late now counts from the reset.
        auto now = std::chrono::steady_clock::now();
        for (auto& [path, times] : rootTimes) {
            if (times.lateSince) {
                times.lateSince = now;
            }
        }
        streamingChanged = true;
        LOG_EVENT("Scene", "StreamingCountersReset", id).text("streaming counters reset");
    } else if (auto* tuningRequest = std::get_if<TuningRequest>(&request)) {
        applyTuning(*tuningRequest);
    } else if (auto* purpose = std::get_if<PurposeRequest>(&request)) {
        if (purpose->shown) {
            drawnPurposes.insert(purpose->purpose);
        } else {
            drawnPurposes.erase(purpose->purpose);
        }
        resetPlacements = true;
        placeNeeded = true;
    } else if (auto* refresh = std::get_if<RefreshRequest>(&request)) {
        applyRefresh(refresh->ids, refresh->force);
    } else if (auto* transform = std::get_if<TransformRequest>(&request)) {
        applyTransform(transform->path, transform->local);
    } else if (auto* variant = std::get_if<VariantRequest>(&request)) {
        applyVariant(*variant);
    } else if (auto* rule = std::get_if<LoadRuleRequest>(&request)) {
        applyLoadRule(*rule);
    } else if (auto* query = std::get_if<PrimQueryRequest>(&request)) {
        pendingQueries.push_back(std::move(*query));
    }
}

auto ViewScene::applyVariant(const VariantRequest& request) -> void {
    if (request.variant) {
        auto& sets = sessionVariantsNow[request.path];
        if (auto it = sets.find(request.set); it != sets.end() && it->second == *request.variant) {
            return;
        }
        sets[request.set] = *request.variant;
        if (composer) {
            composer->setVariantSelection(request.path, request.set, *request.variant);
        }
        LOG_EVENT("Scene", "VariantSelectionSet", request.path)
            .text(std::format("{} selects {} for {} (a session opinion)", request.path, *request.variant, request.set))
            .field("prim", request.path)
            .field("set", request.set)
            .field("variant", *request.variant);
    } else if (request.path.empty()) {
        if (sessionVariantsNow.empty()) {
            return;
        }
        sessionVariantsNow.clear();
        if (composer) {
            composer->resetVariantSelections();
        }
        LOG_EVENT("Scene", "VariantSelectionReset", "(all)").text("every session variant selection reset");
    } else {
        auto sets = sessionVariantsNow.find(request.path);
        if (sets == sessionVariantsNow.end() || !sets->second.contains(request.set)) {
            return;
        }
        sets->second.erase(request.set);
        if (sets->second.empty()) {
            sessionVariantsNow.erase(sets);
        }
        if (composer) {
            composer->resetVariantSelection(request.path, request.set);
        }
        LOG_EVENT("Scene", "VariantSelectionReset", request.path)
            .text(std::format("{} selects for {} as authored again", request.path, request.set))
            .field("prim", request.path)
            .field("set", request.set);
    }
    // The composer forgets what it kept: the placements go with it.
    resetPlacements = true;
    composeNeeded = !id.empty();
    placeNeeded = true;
}

auto ViewScene::applyLoadRule(const LoadRuleRequest& request) -> void {
    auto before = loadRulesNow;
    if (request.policy) {
        loadRulesNow.policy = *request.policy;
    } else if (request.rule) {
        loadRulesNow.rules[request.path] = *request.rule;
    } else if (request.path.empty()) {
        loadRulesNow.rules.clear();
    } else {
        loadRulesNow.rules.erase(request.path);
    }
    if (loadRulesNow == before) {
        return;
    }
    if (composer) {
        composer->resetLoadRules();
        for (const auto& [path, rule] : loadRulesNow.rules) {
            composer->setLoadRule(path, rule);
        }
        composer->setLoadPolicy(loadRulesNow.policy);
    }
    auto ruleName = [](LoadRule rule) {
        return rule == LoadRule::All ? "all" : (rule == LoadRule::Only ? "only" : "none");
    };
    if (request.policy) {
        LOG_EVENT("Scene", "LoadPolicySet", *request.policy == LoadPolicy::LoadAll ? "all" : "none")
            .text(*request.policy == LoadPolicy::LoadAll ? std::string("payloads no rule covers load") : std::string("payloads no rule covers don't load"))
            .field("policy", std::string(*request.policy == LoadPolicy::LoadAll ? "all" : "none"));
    } else if (request.rule) {
        LOG_EVENT("Scene", "LoadRuleSet", request.path)
            .text(std::format("load rule {} on {}", ruleName(*request.rule), request.path))
            .field("prim", request.path)
            .field("rule", std::string(ruleName(*request.rule)));
    } else {
        LOG_EVENT("Scene", "LoadRulesReset", request.path.empty() ? "(all)" : request.path)
            .text(request.path.empty() ? std::string("every load rule reset") : std::format("load rule on {} reset", request.path))
            .field("prim", request.path);
    }
    composeNeeded = !id.empty();
    placeNeeded = true;
}

auto ViewScene::answerQueries() -> void {
    if (pendingQueries.empty()) {
        return;
    }
    PROFILE_ZONE_DETAIL("AnswerPrimQueries", Scene);
    std::vector<std::pair<uint64_t, PrimQueryAnswer>> answers;
    static const World emptyWorld;
    static const std::vector<std::string> noMessages;
    const World& world = composer ? composer->world() : emptyWorld;
    const auto& messages = composer ? composer->messages() : noMessages;
    for (const auto& request : pendingQueries) {
        answers.emplace_back(request.ticket, ::queryPrim(world, messages, request.query));
    }
    pendingQueries.clear();
    std::lock_guard lock(mutex);
    for (auto& answer : answers) {
        answeredQueries.push_back(std::move(answer));
    }
}

auto ViewScene::applyOpen(const std::string& sceneId) -> void {
    PROFILE_ZONE_DETAIL("OpenScene", Scene);
    // The counters are per scene.
    stats = {};
    // Every placement of the scene before goes: its slots die and are reused, lowest first, so a scene opened draws in tree order.
    resetPlacements = true;
    walks.clear();
    // Session opinions name prims of a scene: they hold while the same scene opens again, the open policy across every open. The local
    // opinions (gizmo moves) are of a scene's prims too.
    if (sceneId != id) {
        sessionVariantsNow.clear();
        loadRulesNow.rules.clear();
        localOverrides.clear();
        overrideSequence.clear();
        refreshSequence.clear();
        handLevels.clear();
    }
    // The new composer has been told no level: what the heuristic chose and gave the old one goes, and the levels set by hand are given
    // again by the first evaluation. Prim counts are kept by content address, which the new World's contents may reuse.
    heuristicLevels.clear();
    composerLevels.clear();
    choices = std::make_shared<SceneLodChoices>();
    primCounts.clear();
    worldPrims = 0;
    lightsReported.clear();
    stats.localOpinions = (uint32_t) localOverrides.size();
    id = sceneId;
    composer = std::make_unique<WorldComposer>(sceneId);
    for (const auto& [path, sets] : sessionVariantsNow) {
        for (const auto& [set, variant] : sets) {
            composer->setVariantSelection(path, set, variant);
        }
    }
    for (const auto& [path, rule] : loadRulesNow.rules) {
        composer->setLoadRule(path, rule);
    }
    composer->setLoadPolicy(loadRulesNow.policy);
    requestedPacks.clear();
    meshPacks.clear();
    materialPacks.clear();
    reportedUvFallbacks.clear();
    reportedTransformConflicts.clear();
    publishedMaterials.reset();
    texturePacks.clear();
    packHashes.clear();
    failedAssets.clear();
    refreshing.clear();
    composeReported = false;
    streamingStates.clear();
    residentSets.clear();
    streamingNow = {};
    rootTimes.clear();
    releasedOf.clear();
    streamingChanged = true;
    reportedReleasedLevels = 0;
    reportedReleasedContents = 0;
    reportedReleasedMeshes = 0;
    reportedReleasedBytes = 0;
    openedAt = std::chrono::steady_clock::now();
    LOG_EVENT("Scene", "SceneRequested", sceneId.empty() ? "(empty scene)" : sceneId).text(sceneId.empty() ? std::string("an empty scene") : std::format("scene {} requested", sceneId));
    composeNeeded = !sceneId.empty();
    placeNeeded = true;
}

auto ViewScene::requestAssets(const std::vector<std::pair<std::string, AssetKind>>& wanted, bool force) -> void {
    PROFILE_ZONE_DETAIL("RequestAssets", Scene);
    std::vector<std::string> ids;
    for (const auto& [assetId, kind] : wanted) {
        if (!force && inFlight.contains(assetId)) {
            continue;
        }
        inFlight[assetId] = kind;
        ids.push_back(assetId);
    }
    if (ids.empty()) {
        return;
    }
    assetsReported = false;
    assets.request(ids, force);
}

// A refresh: the ids are fetched again (repacked first when forced); what arrives replaces what the scene holds.
auto ViewScene::applyRefresh(const std::vector<std::string>& ids, bool force) -> void {
    PROFILE_ZONE_DETAIL("ApplyRefresh", Scene);
    auto kindOf = [this](const std::string& assetId) -> std::optional<AssetKind> {
        if (requestedPacks.contains(assetId)) {
            return AssetKind::Layer;
        }
        if (meshPacks.contains(assetId)) {
            return AssetKind::Mesh;
        }
        if (materialPacks.contains(assetId)) {
            return AssetKind::Material;
        }
        if (texturePacks.contains(assetId)) {
            return AssetKind::Texture;
        }
        if (failedAssets.contains(assetId)) {
            // Failed before: what it is shows when it arrives.
            return AssetKind::Other;
        }
        return std::nullopt;
    };
    std::vector<std::pair<std::string, AssetKind>> wanted;
    size_t sceneAssets = 0;
    for (const auto& assetId : ids) {
        auto kind = kindOf(assetId);
        if (kind) {
            sceneAssets++;
            refreshing.insert(assetId);
            wanted.emplace_back(assetId, *kind);
            if (*kind == AssetKind::Layer) {
                refreshSequence[assetId] = overrideCounter;
            }
        } else if (force) {
            // Not the scene's (a shader): repacked on the server; whoever uses it fetches it.
            wanted.emplace_back(assetId, AssetKind::Other);
        }
    }
    requestAssets(wanted, force);
    LOG_EVENT("Scene", "AssetsRefreshRequested", id)
        .text(std::format("{} assets {} ({} of the scene's)", wanted.size(), force ? "to repack" : "changed at their source, fetched again", sceneAssets))
        .field("forced", force)
        .field("assets", (int64_t) wanted.size())
        .field("scene_assets", (int64_t) sceneAssets);
}

// What the asset server answered for an asset this thread asked for: stored by its kind, or a failure. A refreshed one replaces what the
// scene held; a mesh or texture that arrives unchanged (the same hash) keeps its library entry, so nothing is uploaded again.
auto ViewScene::receive(const std::string& assetId) -> void {
    PROFILE_ZONE_DETAIL("AssetReceive", Assets);
    auto it = inFlight.find(assetId);
    if (it == inFlight.end()) {
        return;
    }
    auto kind = it->second;
    inFlight.erase(it);
    stats.assetsReceived++;
    bool refreshed = refreshing.erase(assetId) > 0;
    auto noted = refreshSequence.extract(assetId);
    assetsSinceReport++;
    auto asset = kind == AssetKind::Other && !refreshed ? std::optional<PackedAsset>{} : assets.take(assetId);
    if (kind == AssetKind::Other && !refreshed) {
        return;
    }
    if (!asset) {
        std::string reason;
        for (const auto& line : assets.errors(assetId)) {
            reason += reason.empty() ? line : "; " + line;
        }
        if (refreshed) {
            LOG_WARNING("Scene", "SceneAssetFailed", assetId).text(std::format("{}: fetching it again failed, the scene keeps what it had: {}", assetId, reason.empty() ? std::string("no reason given") : reason));
            return;
        }
        failedAssets.insert(assetId);
        LOG_WARNING("Scene", "SceneAssetFailed", assetId).text(std::format("{} failed: {}", assetId, reason.empty() ? std::string("no reason given") : reason));
        if (kind == AssetKind::Layer && composer) {
            composer->markFailed(assetId);
            composeNeeded = true;
        }
        arrived.insert(assetId);
        placeNeeded = true;
        return;
    }
    failedAssets.erase(assetId);
    bool unchanged = refreshed && packHashes[assetId] == asset->hash;
    packHashes[assetId] = asset->hash;
    auto packKind = scenePackKind(asset->bytes);
    if (packKind && *packKind == ScenePackKind::Layer) {
        if (auto error = composer->addPack(assetId, asset->bytes)) {
            LOG_WARNING("Scene", "SceneAssetFailed", assetId).text(*error);
            composer->markFailed(assetId);
        }
        composeNeeded = true;
        composeReported = false;
        if (refreshed && !unchanged && !noted.empty()) {
            dropLocalOpinions(noted.mapped(), assetId, composer->lastChange());
        }
        if (refreshed && !unchanged) {
            // The file's meshes and materials, which the file's job packed with it, are fetched again too.
            auto file = assetId + "#";
            std::vector<std::pair<std::string, AssetKind>> again;
            for (const auto& [meshId, pack] : meshPacks) {
                if (meshId.starts_with(file)) {
                    again.emplace_back(meshId, AssetKind::Mesh);
                    refreshing.insert(meshId);
                }
            }
            for (const auto& [materialId, pack] : materialPacks) {
                if (materialId.starts_with(file)) {
                    again.emplace_back(materialId, AssetKind::Material);
                    refreshing.insert(materialId);
                }
            }
            requestAssets(again, false);
        }
    } else if (packKind && *packKind == ScenePackKind::Mesh) {
        if (!refreshed && !meshNames.contains(assetId)) {
            // Asked for by a level no longer resident: dropped by the pass that finds no placement naming it.
            streamingNow.arrivedUnwanted++;
            streamingChanged = true;
        }
        if (auto mesh = readMeshPack(asset->bytes)) {
            meshPacks[assetId] = std::move(*mesh);
            if (!unchanged) {
                // New content: a new library entry, so the renderer uploads it; a repack is placed afresh.
                meshLibrary.forget(assetId);
                resetPlacements = resetPlacements || refreshed;
            }
        } else {
            failedAssets.insert(assetId);
        }
    } else if (packKind && *packKind == ScenePackKind::Material) {
        if (auto material = readMaterialPack(asset->bytes)) {
            if (!unchanged) {
                for (const auto& input : material->inputs) {
                    if (!input.diagnostic.empty()) {
                        LOG_WARNING("Scene", "MaterialInputUnsupported", assetId)
                            .text(std::format("{} inputs:{}: {}", assetId, input.source.name, input.diagnostic))
                            .field("input", input.source.name);
                    }
                }
            }
            materialPacks[assetId] = std::make_shared<MaterialPack>(std::move(*material));
            publishedMaterials.reset();
            resetPlacements = resetPlacements || (refreshed && !unchanged);
        } else {
            failedAssets.insert(assetId);
        }
    } else if (auto desc = textureDesc(assetId, asset->bytes)) {
        texturePacks[assetId] = std::move(desc);
        if (!unchanged) {
            textureLibrary.forget(assetId);
            resetPlacements = resetPlacements || refreshed;
        }
    } else {
        failedAssets.insert(assetId);
        LOG_WARNING("Scene", "SceneAssetFailed", assetId).text(std::format("{} isn't a layer, mesh, material or texture pack", assetId));
    }
    // A placement waiting for it is built again.
    arrived.insert(assetId);
    placeNeeded = true;
}

// Composes with the layer packs held, gaps where one hasn't arrived, and asks for those it names and lacks.
auto ViewScene::compose() -> void {
    PROFILE_ZONE_DETAIL("Compose", Scene);
    composeNeeded = false;
    placeNeeded = true;
    if (!composer) {
        return;
    }
    stats.composes++;
    auto start = std::chrono::steady_clock::now();
    std::vector<std::pair<std::string, AssetKind>> fresh;
    auto needs = composer->compose();
    stats.lastComposeCallMs = msSince(start);
    countWorld();
    const auto& composed = composer->stats();
    stats.composeStageMs = composed.stageMs;
    stats.composeResolveMs = composed.resolveMs;
    stats.composeFinishMs = composed.finishMs;
    stats.prototypesComposed = composed.prototypesComposed;
    stats.levelsComposed = composed.levelsComposed;
    stats.prototypesHeld = composed.prototypesHeld;
    stats.levelsHeld = composed.levelsHeld;
    stats.contentsReached = composed.contentsReached;
    stats.contentsInvalidated = composed.invalidated;
    stats.allDropped = composed.allDropped;
    stats.releasedContents += composed.released;
    logCompleted();
    for (const auto& needed : needs) {
        if (requestedPacks.insert(needed).second) {
            fresh.emplace_back(needed, AssetKind::Layer);
        }
    }
    requestAssets(fresh, false);
    bool layersInFlight = std::ranges::any_of(inFlight, [](const auto& entry) { return entry.second == AssetKind::Layer; });
    if (layersInFlight || composeReported) {
        return;
    }
    // Every layer pack it names has been answered: the composition is the scene's.
    composeReported = true;
    for (const auto& message : composer->messages()) {
        LOG_WARNING("Scene", "CompositionMessage", id).text(message);
    }
    const auto& world = composer->world();
    if (world.layerStack.empty()) {
        LOG_ERROR("Scene", "SceneFailed", id).text(std::format("scene {}: its root layer can't be had", id));
    }
    PROFILE_ZONE_DETAIL("CountPrims", Scene);
    size_t prims = 0;
    world.visit([&prims](const VisitedPrim&) {
        prims++;
        return true;
    });
    auto ms = msSince(start);
    stats.lastComposeMs = ms;
    LOG_EVENT("Scene", "PacksComposed", id)
        .text(std::format("{} composed: {} layer packs, {} prims, {} prototypes, {:.0f} ms after it was requested; {} contents composed, {} released by changed packs{}",
                          id,
                          requestedPacks.size(),
                          prims,
                          world.prototypeCount(),
                          msSince(openedAt),
                          composed.levelsComposed + composed.prototypesComposed,
                          composed.invalidated,
                          composed.allDropped ? " (all: a pack's own fields changed)" : ""))
        .field("packs", (int64_t) requestedPacks.size())
        .field("composed", (int64_t) (composed.levelsComposed + composed.prototypesComposed))
        .field("invalidated", (int64_t) composed.invalidated)
        .field("prims", (int64_t) prims)
        .field("prototypes", (int64_t) world.prototypeCount())
        .field("ms", ms);
}

// The meshes and materials of everything drawn, and the textures of the materials held; each asked for once.
auto ViewScene::releaseMeshPack(const MeshPack& pack) -> void {
    PROFILE_ZONE_DETAIL("ReleaseMeshPack", Scene);
    stats.releasedMeshBytes += pack.vertices.size() * sizeof(PackVertex) + pack.indices.size() * sizeof(uint32_t);
    stats.releasedMeshes++;
}

// Once every asset the drawn scene asked for has been answered, after it composed: SceneAssetsReceived.
auto ViewScene::reportAssets() -> void {
    PROFILE_ZONE_DETAIL("ReportAssets", Scene);
    bool assetsInFlight = std::ranges::any_of(inFlight, [](const auto& entry) { return entry.second != AssetKind::Layer; });
    if (assetsInFlight || assetsReported || !composeReported) {
        return;
    }
    assetsReported = true;
    LOG_EVENT("Scene", "SceneAssetsReceived", id)
        .text(std::format("{} meshes, {} materials and {} textures drawn; {} answers since the last report, {:.0f} ms after the scene was requested", meshPacks.size(), materialPacks.size(), texturePacks.size(), assetsSinceReport, msSince(openedAt)))
        .field("meshes", (int64_t) meshPacks.size())
        .field("materials", (int64_t) materialPacks.size())
        .field("textures", (int64_t) texturePacks.size())
        .field("received", (int64_t) assetsSinceReport);
    assetsSinceReport = 0;
}

// A gizmo's move: the view's session opinion of the prim (localOverrides), kept until a changed layer pack drops it. The placements holding
// the prim are built again in this update's pass, walking it afresh with the opinion, and what is drawn under it moves with them.
auto ViewScene::applyTransform(const std::string& path, const glm::mat4& local) -> void {
    PROFILE_ZONE_DETAIL("ApplyTransform", Scene);
    auto found = tree ? findTransform(*tree, path) : std::nullopt;
    if (!found || !found->xformable) {
        return;
    }
    localOverrides[path] = local;
    overrideSequence[path] = ++overrideCounter;
    stats.localOpinions = (uint32_t) localOverrides.size();
    overridesMoved.push_back(path);
    placeNeeded = true;
}

// A layer pack asked for again arrived changed: the local opinions set before it was asked for, on the prims whose specs it changed, go, so
// the layer's values show. The path is the prim's in the layer: an editor authors into a layer of the root layer stack, whose namespace is
// the composed one. When the layer's own fields changed (no paths), every opinion set before goes. It is composed in this update, so the
// image goes from the opinion to the layer's value in one pass; when the layer holds what the opinion did (an editor saved the gizmo's edit),
// nothing moves. An opinion set since (a drag still under way), or on a prim another layer will author (its pack still on the way), stays.
auto ViewScene::dropLocalOpinions(uint64_t upTo, const std::string& layer, const std::optional<std::vector<std::string>>& changed) -> void {
    uint32_t dropped = 0;
    for (auto it = localOverrides.begin(); it != localOverrides.end();) {
        if (overrideSequence[it->first] > upTo) {
            ++it;
            continue;
        }
        if (changed && !std::ranges::binary_search(*changed, it->first)) {
            ++it;
            continue;
        }
        overridesMoved.push_back(it->first);
        overrideSequence.erase(it->first);
        it = localOverrides.erase(it);
        dropped++;
    }
    if (dropped == 0) {
        return;
    }
    stats.localOpinions = (uint32_t) localOverrides.size();
    stats.localOpinionsDropped += dropped;
    placeNeeded = true;
    LOG_EVENT("Scene", "LocalOpinionsDropped", layer)
        .text(std::format("{} changed: {} local opinions dropped, {} held", layer, dropped, localOverrides.size()))
        .field("dropped", (int64_t) dropped)
        .field("held", (int64_t) localOverrides.size());
}

auto lodWindowArea(float fovY, float aspect) -> float {
    float windowHeight = 2.0f * std::tan(fovY * 0.5f);
    return windowHeight * windowHeight * aspect;
}

auto lodMeasure(const LodHeuristic& heuristic, const glm::mat4& rootToWorld, double metersPerUnit, const glm::vec3& eye, float windowArea) -> float {
    if (heuristic.kind == LodHeuristicKind::Distance) {
        auto target = heuristic.center;
        if (heuristic.box) {
            auto eyeRoot = glm::vec3(glm::inverse(rootToWorld) * glm::vec4(eye, 1.0f));
            const auto& box = *heuristic.box;
            if (glm::all(glm::greaterThanEqual(eyeRoot, box[0])) && glm::all(glm::lessThanEqual(eyeRoot, box[1]))) {
                return 0.0f;
            }
            target = glm::clamp(eyeRoot, box[0], box[1]);
        }
        auto world = glm::vec3(rootToWorld * glm::vec4(target, 1.0f));
        return (float) (glm::length(world - eye) / metersPerUnit);
    }
    auto worldMin = glm::vec3(rootToWorld * glm::vec4(heuristic.extent[0], 1.0f));
    auto worldMax = glm::vec3(rootToWorld * glm::vec4(heuristic.extent[1], 1.0f));
    auto radius = glm::length(worldMax - worldMin) * 0.5f;
    auto center = glm::vec3(rootToWorld * glm::vec4((heuristic.extent[0] + heuristic.extent[1]) * 0.5f, 1.0f));
    auto distance = glm::length(eye - center);
    if (distance <= 1e-6f) {
        return 1e30f;
    }
    float r = radius / distance;
    return glm::pi<float>() * r * r / windowArea;
}

auto tunedLodHeuristic(const LodHeuristic& heuristic, const LodTuning& tuning) -> LodHeuristic {
    auto tuned = heuristic;
    if (!tuning.blending) {
        tuned.blendThresholds.clear();
    }
    if (tuning.bias != 1.0f) {
        // As if `bias` times closer: a distance's thresholds reached `bias` times farther, a screen size's at a size `bias` squared smaller.
        float scale = heuristic.kind == LodHeuristicKind::Distance ? tuning.bias : 1.0f / (tuning.bias * tuning.bias);
        for (auto& threshold : tuned.thresholds) {
            threshold *= scale;
        }
        for (auto& threshold : tuned.blendThresholds) {
            threshold *= scale;
        }
        for (auto& threshold : tuned.unloadThresholds) {
            threshold *= scale;
        }
    }
    return tuned;
}

auto ViewScene::applyTuning(const TuningRequest& request) -> void {
    PROFILE_ZONE_DETAIL("ApplyTuning", Scene);
    auto next = std::make_shared<LodTuning>(*tuning);
    if (request.bias) {
        next->bias = std::max(0.01f, *request.bias);
    }
    if (request.hysteresis) {
        next->hysteresis = std::clamp(*request.hysteresis, 0.0f, 0.9f);
    }
    if (request.blending) {
        next->blending = *request.blending;
    }
    if (*next == *tuning) {
        return;
    }
    tuning = std::move(next);
    LOG_EVENT("Scene", "LodTuningChanged", id)
        .text(std::format("LOD tuning: bias {:.2f}, hysteresis {:.0f}%, blending {}", tuning->bias, tuning->hysteresis * 100.0f, tuning->blending ? "on" : "off"))
        .field("bias", (double) tuning->bias)
        .field("hysteresis", (double) tuning->hysteresis)
        .field("blending", tuning->blending);
    refreshLodGroups({});
    placeNeeded = true;
    evaluateNeeded = true;
}

auto ViewScene::evaluateLevels() -> bool {
    PROFILE_ZONE_DETAIL("EvaluateLevels", Scene);
    if (!composer) {
        return false;
    }
    auto start = std::chrono::steady_clock::now();
    auto next = std::make_shared<SceneLodChoices>();
    uint32_t evaluated = 0;
    uint32_t finer = 0;
    uint32_t coarser = 0;
    uint32_t requested = 0;
    uint32_t releasedNow = 0;
    uint32_t findings = 0;
    bool changed = false;
    // A root no longer placed forgets its state, and the composer its resident levels: placed again, it starts afresh.
    {
        PROFILE_ZONE_DETAIL("ForgetUnplacedRoots", Scene);
        for (auto it = residentSets.begin(); it != residentSets.end();) {
            if (placedRoots.contains(it->first)) {
                ++it;
                continue;
            }
            composer->resetResidentLevels(it->first);
            streamingStates.erase(it->first);
            it = residentSets.erase(it);
        }
        for (auto it = streamingStates.begin(); it != streamingStates.end();) {
            it = placedRoots.contains(it->first) ? std::next(it) : streamingStates.erase(it);
        }
    }
    auto metersPerUnit = composer->world().metersPerUnit;
    auto windowArea = camera ? lodWindowArea(camera->fovY, camera->aspect) : 1.0f;
    // Every placed root, one at a time: its size on screen, the level it wants, what streams. One root's evaluation is the leaf.
    {
        PROFILE_ZONE_DETAIL("EvaluateRoots", Scene);
        PROFILE_ZONE_VALUE(placedRoots.size());
        for (const auto& [path, placed] : placedRoots) {
            const auto& root = placed.row;
            auto levelCount = (uint32_t) root.levels.size();
            if (levelCount == 0) {
                continue;
            }
            SceneLodChoice choice;
            if (auto hand = handLevels.find(root.path); hand != handLevels.end()) {
                choice.level = std::min(hand->second, levelCount - 1);
                choice.reason = "hand-set";
            } else if (!heuristicOn) {
                choice.level = root.defaultIndex;
                choice.reason = "heuristic off";
            } else if (choice.heuristic = chooseLodHeuristic(root.heuristics, LodDomain::Imaging, lodPreferenceNow); choice.heuristic < 0) {
                choice.level = root.defaultIndex;
                choice.reason = "no usable imaging heuristic";
            } else if (!camera) {
                choice.level = root.defaultIndex;
                choice.reason = "no camera";
            } else {
                auto heuristic = tunedLodHeuristic(root.heuristics[(size_t) choice.heuristic], *tuning);
                choice.kind = heuristic.kind;
                choice.measure = lodMeasure(heuristic, root.worldTransform, metersPerUnit, camera->position, windowArea);
                auto previous = heuristicLevels.contains(root.path) ? heuristicLevels[root.path] : root.defaultIndex;
                // A streaming root draws one level: inside a band it wants the finer one.
                auto pick = pickLodLevel(heuristic.kind, heuristic.thresholds, heuristic.blendThresholds, choice.measure, levelCount, previous, tuning->hysteresis);
                choice.level = pick.level;
                heuristicLevels[root.path] = choice.level;
                choice.reason = heuristic.kind == LodHeuristicKind::Distance ? "distance" : "screen size";
            }

            // Residency: the streaming state's level and every coarser one. The state comes from the streaming heuristic's radii, with the
            // previous state as its hysteresis; without one, from the level picked to draw. A level set by hand is resident too, as the tool asks
            // for it. Nothing else: a level picked finer than the state isn't loaded early, it draws late.
            std::vector<LodHeuristic> tunedHeuristics;
            tunedHeuristics.reserve(root.heuristics.size());
            for (size_t i = 0; i < root.heuristics.size(); i++) {
                tunedHeuristics.push_back(tunedLodHeuristic(root.heuristics[i], *tuning));
            }
            uint32_t from = choice.level;
            choice.streamingHeuristic = chooseLodHeuristic(root.heuristics, LodDomain::Streaming, lodPreferenceNow);
            if (!heuristicOn) {
                choice.residentReason = "heuristic off: the level drawn and every coarser one";
            } else if (choice.streamingHeuristic < 0) {
                choice.residentReason = "no usable streaming heuristic: the imaging pick and every coarser level";
            } else if (!camera) {
                choice.residentReason = "no camera: the level drawn and every coarser one";
            } else {
                const auto& streaming = tunedHeuristics[(size_t) choice.streamingHeuristic];
                choice.streamingMeasure = lodMeasure(streaming, root.worldTransform, metersPerUnit, camera->position, windowArea);
                auto previous = streamingStates.find(root.path);
                auto state = streamingState(streaming.kind,
                                            streaming.thresholds,
                                            streaming.unloadThresholds,
                                            choice.streamingMeasure,
                                            levelCount,
                                            previous != streamingStates.end() ? std::optional<uint32_t>(previous->second) : std::nullopt);
                streamingStates[root.path] = state;
                from = state;
                choice.residentReason = "streaming radii";
                if (handLevels.contains(root.path) && choice.level < from) {
                    from = choice.level;
                    choice.residentReason = "streaming radii, and the level set by hand";
                }
            }
            choice.state = from;
            std::set<uint32_t> resident;
            for (uint32_t level = from; level < levelCount; level++) {
                resident.insert(level);
                choice.resident.push_back(level);
            }

            // The authoring contract, against the streaming root nearest above it (its parent cell).
            const std::vector<LodHeuristic>* parentHeuristics = nullptr;
            std::vector<LodHeuristic> parentTuned;
            for (auto slash = root.path.rfind('/'); slash != std::string::npos && slash > 0; slash = root.path.rfind('/', slash - 1)) {
                auto above = placedRoots.find(root.path.substr(0, slash));
                if (above == placedRoots.end()) {
                    continue;
                }
                const auto& parentRow = above->second.row;
                for (size_t i = 0; i < parentRow.heuristics.size(); i++) {
                    parentTuned.push_back(tunedLodHeuristic(parentRow.heuristics[i], *tuning));
                }
                parentHeuristics = &parentTuned;
                break;
            }
            choice.findings = checkLodAuthoring(tunedHeuristics, levelCount, parentHeuristics);
            findings += (uint32_t) choice.findings.size();
            evaluated++;

            // The composer: the level drawn, held only where it isn't the root's default, and the resident levels.
            bool held = choice.level != root.defaultIndex || handLevels.contains(root.path);
            auto pushed = composerLevels.find(root.path);
            uint32_t before = pushed != composerLevels.end() ? pushed->second : root.defaultIndex;
            if (held && (pushed == composerLevels.end() || pushed->second != choice.level)) {
                composer->setLodLevel(root.path, choice.level);
                composerLevels[root.path] = choice.level;
                rootsToCheck.insert(root.path);
                changed = true;
            } else if (!held && pushed != composerLevels.end()) {
                composer->resetLodLevel(root.path);
                composerLevels.erase(pushed);
                rootsToCheck.insert(root.path);
                changed = true;
            }
            auto& residentBefore = residentSets[root.path];
            if (resident != residentBefore) {
                // A root placed for the first time has the composer's default loaded: its default level and its coarsest.
                std::set<uint32_t> loadedBefore = residentBefore;
                if (loadedBefore.empty()) {
                    loadedBefore = {std::min(root.defaultIndex, levelCount - 1), levelCount - 1};
                }
                auto& released = releasedOf[root.path];
                for (auto level : resident) {
                    if (!loadedBefore.contains(level)) {
                        requested++;
                        streamingNow.loads++;
                        if (released.contains(level)) {
                            streamingNow.reloads++;
                            streamingNow.roots[root.path].reloads++;
                        }
                    }
                }
                for (auto level : loadedBefore) {
                    if (!resident.contains(level)) {
                        releasedNow++;
                        streamingNow.released++;
                        stats.releasedLevels++;
                        released.insert(level);
                    }
                }
                composer->setResidentLevels(root.path, resident);
                residentBefore = std::move(resident);
                rootsToCheck.insert(root.path);
                streamingChanged = true;
                changed = true;
            }
            if (choice.level < before) {
                finer++;
            } else if (choice.level > before) {
                coarser++;
            }
            (*next)[root.path] = std::move(choice);
        }
    }
    if (streamingNow.findings != findings) {
        streamingNow.findings = findings;
        streamingChanged = true;
    }
    stats.lodRootsEvaluated = evaluated;
    stats.lodFiner = finer;
    stats.lodCoarser = coarser;
    stats.lodEvaluations++;
    stats.lodEvaluateMs = msSince(start);
    choices = std::move(next);
    if (!changed) {
        return false;
    }
    LOG_EVENT("Scene", "ResidencyChanged", id)
        .text(std::format("LOD levels: {} roots finer, {} coarser of {} evaluated; {} levels requested, {} released", finer, coarser, stats.lodRootsEvaluated, requested, releasedNow))
        .field("finer", (int64_t) finer)
        .field("coarser", (int64_t) coarser)
        .field("roots", (int64_t) stats.lodRootsEvaluated)
        .field("requested", (int64_t) requested)
        .field("released", (int64_t) releasedNow);
    return true;
}

// Measures what streaming did, from the placed roots' rows as the last pass left them: when each level became ready, the lead of each switch
// of the desired level, and the time drawn coarser than desired or nothing. It measures; nothing here changes what is loaded or drawn.
auto ViewScene::measureStreaming() -> void {
    PROFILE_ZONE_DETAIL("MeasureStreaming", Scene);
    auto now = std::chrono::steady_clock::now();
    uint32_t lateNow = 0;
    uint32_t holesNow = 0;
    for (auto it = rootTimes.begin(); it != rootTimes.end();) {
        if (placedRoots.contains(it->first)) {
            ++it;
            continue;
        }
        if (it->second.lateSince) {
            streamingNow.lateSeconds += std::chrono::duration<double>(now - *it->second.lateSince).count();
        }
        streamingNow.roots.erase(it->first);
        it = rootTimes.erase(it);
        streamingChanged = true;
    }
    for (const auto& [path, placed] : placedRoots) {
        const auto& row = placed.row;
        auto levelCount = row.levels.size();
        auto& times = rootTimes[path];
        auto& measured = streamingNow.roots[path];
        times.readySince.resize(levelCount);
        if (measured.ready.size() != levelCount) {
            measured.ready.assign(levelCount, false);
            measured.lead.assign(levelCount, -1.0);
            streamingChanged = true;
        }
        for (size_t level = 0; level < levelCount; level++) {
            bool ready = level < row.levelWaits.size() && row.levelWaits[level] && row.levelWaits[level]->total() == 0;
            if (ready && !times.readySince[level]) {
                times.readySince[level] = now;
            } else if (!ready) {
                times.readySince[level].reset();
            }
            if (measured.ready[level] != ready) {
                measured.ready[level] = ready;
                streamingChanged = true;
            }
        }
        // A switch of the level picked to draw: its lead, 0 when the level isn't ready (a late switch).
        auto desired = row.desired;
        if (times.desired && *times.desired != desired && desired < levelCount) {
            double lead = 0.0;
            if (times.readySince[desired]) {
                lead = std::chrono::duration<double>(now - *times.readySince[desired]).count();
            } else {
                streamingNow.lateSwitches++;
            }
            measured.lead[desired] = lead;
            streamingNow.leads.push_back(lead);
            streamingChanged = true;
        }
        times.desired = desired;
        bool hole = !row.drawn;
        bool late = row.drawn && *row.drawn > desired;
        if (hole || late) {
            if (!times.lateSince) {
                times.lateSince = now;
            }
        } else if (times.lateSince) {
            streamingNow.lateSeconds += std::chrono::duration<double>(now - *times.lateSince).count();
            times.lateSince.reset();
            streamingChanged = true;
        }
        if (hole && !measured.hole) {
            streamingNow.holes++;
        }
        if (measured.late != late || measured.hole != hole) {
            measured.late = late;
            measured.hole = hole;
            streamingChanged = true;
        }
        lateNow += late ? 1 : 0;
        holesNow += hole ? 1 : 0;
    }
    if (streamingNow.lateNow != lateNow || streamingNow.holesNow != holesNow) {
        streamingNow.lateNow = lateNow;
        streamingNow.holesNow = holesNow;
        streamingChanged = true;
    }
}

auto ViewScene::reportReleases() -> void {
    PROFILE_ZONE_DETAIL("ReportReleases", Scene);
    auto levels = stats.releasedLevels - reportedReleasedLevels;
    auto contents = stats.releasedContents - reportedReleasedContents;
    auto meshes = stats.releasedMeshes - reportedReleasedMeshes;
    auto bytes = stats.releasedMeshBytes - reportedReleasedBytes;
    if (levels == 0 && contents == 0 && meshes == 0) {
        return;
    }
    reportedReleasedLevels = stats.releasedLevels;
    reportedReleasedContents = stats.releasedContents;
    reportedReleasedMeshes = stats.releasedMeshes;
    reportedReleasedBytes = stats.releasedMeshBytes;
    LOG_EVENT("Scene", "LevelsUnloaded", id)
        .text(std::format("unloaded {} levels (out of their roots' resident levels), {} composed contents no level reaches, {} mesh packs ({:.1f} MiB)", levels, contents, meshes, (double) bytes / (1024.0 * 1024.0)))
        .field("levels", (int64_t) levels)
        .field("contents", (int64_t) contents)
        .field("meshes", (int64_t) meshes)
        .field("bytes", (int64_t) bytes);
}

// Levels changed and nothing else: the composer links them again, composing level contents it doesn't keep yet, and asks for their packs.
auto ViewScene::relink() -> void {
    PROFILE_ZONE_DETAIL("Relink", Scene);
    std::vector<std::pair<std::string, AssetKind>> fresh;
    for (const auto& needed : composer->relink()) {
        if (requestedPacks.insert(needed).second) {
            fresh.emplace_back(needed, AssetKind::Layer);
        }
    }
    stats.releasedContents += composer->stats().released;
    logCompleted();
    requestAssets(fresh, false);
    stats.relinks++;
    countWorld();
    placeNeeded = true;
}

auto ViewScene::logCompleted() -> void {
    PROFILE_ZONE_DETAIL("LogCompleted", Scene);
    for (const auto& completed : composer->stats().completed) {
        auto kind = completed.kind == ContentKind::Prototype ? "prototype" : "level";
        LOG_EVENT("Scene", "ContentComposed", completed.path)
            .text(std::format("{} {} composed with every pack it names, in {} composes", kind, completed.path, completed.rounds))
            .field("kind", std::string(kind))
            .field("rounds", (int64_t) completed.rounds);
    }
}

// The prims World::visit reaches in a content: its prims (a level content's root among them, the stage's and a prototype's not), an
// instance's prototype in place of the instance's children, and a LOD level's linked content in place of its stand-in.
auto ViewScene::countWorld() -> void {
    PROFILE_ZONE_DETAIL("CountWorld", Scene);
    worldPrims = composer ? countPrims(composer->world(), composer->world().stage, false) : 0;
}

auto ViewScene::countPrims(const World& world, const WorldContent& content, bool rootIsPrim) -> size_t {
    if (auto it = primCounts.find(&content); it != primCounts.end() && it->second.first == content.version && &content != &world.stage) {
        return it->second.second;
    }
    size_t count = 0;
    std::vector<PrimId> pending;
    if (content.prims.empty()) {
        // The empty scene's stage.
        return 0;
    }
    if (rootIsPrim) {
        pending.push_back(0);
    } else {
        pending.assign(content.prims[0].children.begin(), content.prims[0].children.end());
    }
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        const auto& worldPrim = content.prims[id];
        if (worldPrim.linkedContent >= 0) {
            count += countPrims(world, world.contents[(size_t) worldPrim.linkedContent], true);
            continue;
        }
        count++;
        if (worldPrim.prototype >= 0) {
            count += countPrims(world, world.contents[(size_t) worldPrim.prototype], false);
            continue;
        }
        pending.insert(pending.end(), worldPrim.children.begin(), worldPrim.children.end());
    }
    primCounts[&content] = {content.version, count};
    return count;
}

auto ViewScene::publish() -> void {
    PROFILE_ZONE_DETAIL("Publish", Scene);
    auto publishStart = std::chrono::steady_clock::now();
    auto snapshot = std::make_shared<SceneSnapshot>();
    snapshot->id = id;
    snapshot->revision = inputsRevision;
    snapshot->placedScene = placedScene;
    snapshot->lodChoices = choices;
    snapshot->lodHeuristic = heuristicOn;
    snapshot->lodPreference = lodPreferenceNow;
    snapshot->lodTuning = tuning;
    // Shared with the snapshot before unless they changed (the same for the layer stack and the World's LOD levels below).
    const auto* before = published.get();
    {
        PROFILE_ZONE_DETAIL("ShareHandLevels", Scene);
        if (before != nullptr && *before->lodHandLevels == handLevels) {
            snapshot->lodHandLevels = before->lodHandLevels;
        } else {
            snapshot->lodHandLevels = std::make_shared<std::unordered_map<std::string, uint32_t>>(handLevels);
        }
    }
    snapshot->metersPerUnitOfLod = composer ? composer->world().metersPerUnit : 1.0;
    if (streamingChanged) {
        streamingChanged = false;
        auto published = std::make_shared<SceneStreaming>(streamingNow);
        // Roots late now count up to the publish.
        auto now = std::chrono::steady_clock::now();
        for (const auto& [path, times] : rootTimes) {
            if (times.lateSince) {
                published->lateSeconds += std::chrono::duration<double>(now - *times.lateSince).count();
            }
        }
        streamingPublished = std::move(published);
    }
    snapshot->streaming = streamingPublished;
    snapshot->thread = stats;
    snapshot->environment.reset();
    const SceneLight* sky = nullptr;
    uint32_t domesIgnored = 0;
    for (const auto& light : *placedScene->lights) {
        if (light.light.shape != LightShape::Dome) {
            continue;
        }
        bool chosen = light.state == SceneLightState::Dome || light.state == SceneLightState::Pending;
        if (!chosen) {
            domesIgnored++;
        }
        if (chosen || sky == nullptr) {
            sky = &light;
        }
    }
    if (sky != nullptr) {
        const auto& dome = *sky;
        SceneEnvironment environment{
            .prim = dome.path,
            .texture = dome.light.texture,
            .textureFormat = dome.light.textureFormat,
            .poleAxis = dome.light.poleAxis,
            .color = dome.light.color,
            .intensity = dome.light.intensity,
            .exposure = dome.light.exposure,
            .placed = drawn.environment,
            .domesIgnored = domesIgnored,
        };
        if (auto pack = texturePacks.find(dome.light.texture); pack != texturePacks.end()) {
            environment.imageHeld = pack->second->format == TextureFormat::Rgb9e5 && pack->second->irradiance.has_value();
            environment.width = pack->second->width;
            environment.height = pack->second->height;
        }
        if (dome.light.texture.ends_with(".exr")) {
            environment.reflectionAsset = dome.light.texture + "#specular";
            if (auto pack = texturePacks.find(environment.reflectionAsset); pack != texturePacks.end()) {
                environment.reflectionWidth = pack->second->width;
                environment.reflectionHeight = pack->second->height;
                environment.reflectionLevels = pack->second->mipLevels;
            }
        }
        snapshot->environment = std::move(environment);
    }
    for (const auto& [assetId, kind] : inFlight) {
        if (kind == AssetKind::Layer) {
            snapshot->thread.inFlightLayers++;
        } else if (kind == AssetKind::Mesh) {
            snapshot->thread.inFlightMeshes++;
        } else if (kind == AssetKind::Material) {
            snapshot->thread.inFlightMaterials++;
        } else if (kind == AssetKind::Texture) {
            snapshot->thread.inFlightTextures++;
        } else {
            snapshot->thread.inFlightOther++;
        }
    }
    snapshot->thread.layerPacks = (uint32_t) requestedPacks.size();
    snapshot->thread.meshPacks = (uint32_t) meshPacks.size();
    snapshot->thread.materialPacks = (uint32_t) materialPacks.size();
    snapshot->thread.texturePacks = (uint32_t) texturePacks.size();
    snapshot->thread.failedAssets = (uint32_t) failedAssets.size();
    snapshot->thread.meshEntries = meshLibrary.count();
    snapshot->thread.materialEntries = materialLibrary.count();
    snapshot->thread.textureEntries = textureLibrary.count();
    snapshot->thread.composeNeeded = composeNeeded;
    snapshot->thread.placeNeeded = placeNeeded;
    snapshot->thread.sinceOpenMs = id.empty() ? 0.0 : msSince(openedAt);
    snapshot->unitScale = unitScale;
    auto idKey = requestedPacks.size() + (meshPacks.size() << 16) + (materialPacks.size() << 32) + (texturePacks.size() << 40) + (failedAssets.size() << 48);
    if (idKey != assetIdKey) {
        PROFILE_ZONE_DETAIL("AssetIdList", Scene);
        assetIdKey = idKey;
        std::set<std::string> ids(requestedPacks.begin(), requestedPacks.end());
        for (const auto& [assetId, pack] : meshPacks) {
            ids.insert(assetId);
        }
        for (const auto& [assetId, pack] : materialPacks) {
            ids.insert(assetId);
        }
        for (const auto& [assetId, pack] : texturePacks) {
            ids.insert(assetId);
        }
        ids.insert(failedAssets.begin(), failedAssets.end());
        assetIdList = std::make_shared<std::vector<std::string>>(ids.begin(), ids.end());
        PROFILE_ZONE_VALUE(ids.size());
    }
    snapshot->assetIds = assetIdList;
    if (!publishedMaterials) {
        publishedMaterials = std::make_shared<SceneMaterialPacks>(materialPacks);
    }
    snapshot->materials = publishedMaterials;
    if (composer) {
        PROFILE_ZONE_DETAIL("ShareWorldState", Scene);
        const auto& world = composer->world();
        if (before != nullptr && *before->layerStack == world.layerStack) {
            snapshot->layerStack = before->layerStack;
        } else {
            snapshot->layerStack = std::make_shared<std::vector<std::string>>(world.layerStack);
        }
        snapshot->upAxis = world.upAxis;
        snapshot->metersPerUnit = world.metersPerUnit;
        snapshot->prims = worldPrims;
        snapshot->prototypes = world.prototypeCount();
        if (before != nullptr && *before->lodLevels == world.lodLevels) {
            snapshot->lodLevels = before->lodLevels;
        } else {
            snapshot->lodLevels = std::make_shared<std::unordered_map<std::string, uint32_t>>(world.lodLevels);
        }
    }
    snapshot->sessionVariants = sessionVariantsNow;
    snapshot->loadRules = loadRulesNow;
    snapshot->idle = inFlight.empty() && !composeNeeded && !placeNeeded;
    // The snapshot this replaces, when the main thread never took it, is freed here after the lock, not under it: update() waits on it.
    std::shared_ptr<const SceneSnapshot> replaced;
    {
        std::lock_guard lock(mutex);
        replaced = std::exchange(published, std::move(snapshot));
        working = false;
    }
    if (publishedCallback) {
        publishedCallback();
    }
    {
        PROFILE_ZONE_DETAIL("FreeReplacedSnapshot", Scene);
        replaced.reset();
    }
    stats.publishMs = msSince(publishStart);
}

auto ViewScene::setPublishedCallback(std::function<void()> callback) -> void {
    std::lock_guard lock(mutex);
    publishedCallback = std::move(callback);
}

auto ViewScene::drawsPurpose(Purpose purpose) const -> bool {
    return drawnPurposes.contains(purpose);
}

auto ViewScene::worldUp() const -> glm::vec3 {
    if (current->upAxis == "Z") {
        return {0.0f, 0.0f, 1.0f};
    }
    return {0.0f, 1.0f, 0.0f};
}

auto ViewScene::primPath(uint32_t prim) const -> std::string {
    if (prim == 0 || prim > current->placedScene->primPaths.size()) {
        return {};
    }
    return current->placedScene->primPaths[prim - 1];
}

auto ViewScene::instancePath(uint32_t instance) const -> std::string {
    const auto& instances = current->placedScene->drawn.meshInstances;
    if (instance >= instances.size() || !instances[instance].alive) {
        return {};
    }
    return primPath(instances[instance].prim);
}

auto ViewScene::primsUsing(const std::string& assetId) const -> std::vector<uint32_t> {
    const auto& byAsset = current->placedScene->primsByAsset();
    if (auto it = byAsset.find(assetId); it != byAsset.end()) {
        return it->second;
    }
    return {};
}

auto ViewScene::primCountUsing(const std::string& assetId) const -> size_t {
    const auto& byAsset = current->placedScene->primsByAsset();
    if (auto it = byAsset.find(assetId); it != byAsset.end()) {
        return it->second.size();
    }
    return 0;
}

auto ViewScene::assetsUnder(const std::string& path) const -> std::vector<std::string> {
    std::set<std::string> out;
    const auto& byPrim = current->placedScene->assetsByPrim;
    for (size_t i = 0; i < byPrim.size(); i++) {
        const auto& uses = byPrim[i];
        if (!uses) {
            continue;
        }
        const auto& candidate = current->placedScene->primPaths[i];
        bool under = path == "/" || candidate == path || (candidate.size() > path.size() && candidate.starts_with(path) && candidate[path.size()] == '/');
        if (under) {
            out.insert(uses->ids.begin(), uses->ids.end());
        }
    }
    return {out.begin(), out.end()};
}

auto ViewScene::drawnUnder(const std::string& path) const -> DrawnCount {
    DrawnCount out;
    const auto& paths = current->placedScene->primPaths;
    const auto& slots = current->placedScene->slotsByPrim();
    for (size_t i = 0; i < paths.size() && i + 1 < slots.size(); i++) {
        const auto& candidate = paths[i];
        bool under = path == "/" || candidate == path || (candidate.size() > path.size() && candidate.starts_with(path) && candidate[path.size()] == '/');
        if (!under || slots[i + 1].empty()) {
            continue;
        }
        out.prims++;
        out.instances += slots[i + 1].size();
    }
    return out;
}

auto ViewScene::primBounds(uint32_t prim) const -> AABB {
    AABB out = {.min = glm::vec3(1e30f), .max = glm::vec3(-1e30f)};
    const auto& byPrim = current->placedScene->slotsByPrim();
    if (prim >= byPrim.size()) {
        return out;
    }
    for (auto i : byPrim[prim]) {
        const auto& bounds = current->placedScene->drawn.meshInstances[i].worldBounds;
        if (bounds.valid()) {
            out.min = glm::min(out.min, bounds.min);
            out.max = glm::max(out.max, bounds.max);
        }
    }
    return out;
}

auto ViewScene::bounds(const std::string& path) const -> AABB {
    return placementBounds.under(current->placedScene->placements, current->placedScene->drawn, current->placedScene->primPaths, path);
}

auto ViewScene::transform(const std::string& path) const -> std::optional<PrimTransform> {
    if (!current->placedScene->placements) {
        return std::nullopt;
    }
    auto found = findTransform(*current->placedScene->placements, path);
    if (!found) {
        return std::nullopt;
    }
    return PrimTransform{.local = found->local, .world = current->unitScale * found->world, .xformable = found->xformable};
}

auto ViewScene::texture(const std::string& textureAsset) -> TextureHandle {
    if (auto handle = textureLibrary.find(textureAsset)) {
        return handle;
    }
    auto pack = texturePacks.find(textureAsset);
    if (pack == texturePacks.end()) {
        return {};
    }
    return textureLibrary.add(textureAsset, pack->second);
}

// A constant colour as a 1x1 texel, so it takes the same sampling path as a texture; one per colour, shared.
auto ViewScene::constantTexture(const glm::vec4& color) -> TextureHandle {
    std::array<uint8_t, 4> texel = {encodeSrgb(color.r), encodeSrgb(color.g), encodeSrgb(color.b), 255};
    auto key = std::format("constant {} {} {}", texel[0], texel[1], texel[2]);
    if (auto handle = textureLibrary.find(key)) {
        return handle;
    }
    auto desc = std::make_shared<TextureDesc>();
    desc->width = 1;
    desc->height = 1;
    desc->mipLevels = 1;
    const auto* bytes = reinterpret_cast<const std::byte*>(texel.data());
    desc->levels.assign(bytes, bytes + texel.size());
    return textureLibrary.add(key, std::move(desc));
}

auto ViewScene::mesh(const std::string& meshAsset) -> MeshHandle {
    if (auto handle = meshLibrary.find(meshAsset)) {
        return handle;
    }
    auto pack = meshPacks.find(meshAsset);
    if (pack == meshPacks.end() || pack->second.submeshes.empty()) {
        return {};
    }
    const auto& meshPack = pack->second;
    auto desc = std::make_shared<MeshDesc>();
    desc->vertices.reserve(meshPack.vertices.size());
    for (const auto& vertex : meshPack.vertices) {
        desc->vertices.push_back(toVertex(vertex));
    }
    desc->indices = meshPack.indices;
    desc->doubleSided = meshPack.doubleSided;
    for (const auto& submesh : meshPack.submeshes) {
        desc->submeshes.push_back({.indexOffset = submesh.indexOffset, .indexCount = submesh.indexCount, .meshletOffset = submesh.meshletOffset, .meshletCount = submesh.meshletCount});
    }
    for (auto& submesh : desc->submeshes) {
        submesh.bounds = subsetBounds(*desc, submesh);
    }
    desc->meshlets.reserve(meshPack.meshlets.size());
    for (const auto& meshlet : meshPack.meshlets) {
        desc->meshlets.push_back({
            .vertexOffset = meshlet.vertexOffset,
            .triangleOffset = meshlet.triangleOffset,
            .vertexCount = meshlet.vertexCount,
            .triangleCount = meshlet.triangleCount,
            .center = meshlet.center,
            .radius = meshlet.radius,
            .cone = meshlet.cone,
        });
    }
    desc->meshletVertices = meshPack.meshletVertices;
    desc->meshletTriangles = meshPack.meshletTriangles;
    return meshLibrary.add(meshAsset, std::move(desc));
}

auto previewSurfaceDefaults() -> const MaterialPack& {
    static const MaterialPack defaults{.inputs = {
                                           {.source = {.name = "diffuseColor", .value = {.typeName = "color3f", .numbers = {0.18, 0.18, 0.18}}}},
                                           {.source = {.name = "emissiveColor", .value = {.typeName = "color3f", .numbers = {0.0, 0.0, 0.0}}}},
                                           {.source = {.name = "useSpecularWorkflow", .value = {.typeName = "int", .numbers = {0}}}},
                                           {.source = {.name = "specularColor", .value = {.typeName = "color3f", .numbers = {0.0, 0.0, 0.0}}}},
                                           {.source = {.name = "metallic", .value = {.typeName = "float", .numbers = {0.0}}}},
                                           {.source = {.name = "roughness", .value = {.typeName = "float", .numbers = {0.5}}}},
                                           {.source = {.name = "clearcoat", .value = {.typeName = "float", .numbers = {0.0}}}},
                                           {.source = {.name = "clearcoatRoughness", .value = {.typeName = "float", .numbers = {0.01}}}},
                                           {.source = {.name = "opacity", .value = {.typeName = "float", .numbers = {1.0}}}},
                                           {.source = {.name = "opacityMode", .value = {.typeName = "token", .strings = {"transparent"}}}},
                                           {.source = {.name = "opacityThreshold", .value = {.typeName = "float", .numbers = {0.0}}}},
                                           {.source = {.name = "ior", .value = {.typeName = "float", .numbers = {1.5}}}},
                                           {.source = {.name = "normal", .value = {.typeName = "normal3f", .numbers = {0.0, 0.0, 1.0}}}},
                                           {.source = {.name = "displacement", .value = {.typeName = "float", .numbers = {0.0}}}},
                                           {.source = {.name = "occlusion", .value = {.typeName = "float", .numbers = {1.0}}}},
                                       }};
    return defaults;
}

auto usesSurfaceDefault(const MaterialPack& pack, const std::string& name) -> bool {
    auto input = pack.input(name);
    return !input || (input->output.empty() && input->source.value.numbers.empty() && input->source.value.strings.empty());
}

// Whether the engine draws the material as a decal. In UsdPreviewSurface's "presence" mode the opacity fades the whole surface, its
// reflections too, so the surface can be mixed into the one behind it before lighting. "transparent", the default, keeps the reflections at
// opacity 0, as glass does. A threshold above 0 cuts the surface out in either mode.
auto isDecal(const MaterialPack& pack) -> bool {
    auto mode = pack.input("opacityMode");
    bool presence = mode && mode->source.value.strings.size() == 1 && mode->source.value.strings.front() == "presence";
    return presence && pack.scalar("opacityThreshold", 0.0f) <= 0.0f;
}

// Whether the engine reads the material's opacity: a cutout tests it, a decal blends by it.
auto usesOpacity(const MaterialPack& pack) -> bool {
    return pack.scalar("opacityThreshold", 0.0f) > 0.0f || isDecal(pack);
}

auto materialInputState(const MaterialPack& pack, const PackMaterialInput& input) -> const char* {
    if (!input.diagnostic.empty()) {
        return "unsupported";
    }
    const auto& name = input.source.name;
    if (usesSurfaceDefault(pack, name) && previewSurfaceDefaults().input(name)) {
        return "default";
    }
    if (isDecal(pack) && (name == "normal" || name == "ior")) {
        return "packed"; // the surface behind keeps its own
    }
    if (rendercvars::specular.get() && (name == "metallic" || name == "roughness" || name == "occlusion" || (name == "ior" && input.output.empty()) ||
                                        (name == "normal" && rendercvars::normalMaps.get()))) {
        return "shaded";
    }
    if (name == "diffuseColor" || name == "opacityThreshold" || (name == "opacity" && usesOpacity(pack)) || (name == "opacityMode" && isDecal(pack))) {
        return "shaded";
    }
    return "packed";
}

namespace {

auto textureParameter(const PackMaterialInput& input, const char* name, glm::vec4 fallback) -> glm::vec4 {
    if (auto parameter = input.parameter(name)) {
        const auto& values = parameter->value.numbers;
        for (size_t i = 0; i < values.size() && i < 4; i++) {
            fallback[i] = (float) values[i];
        }
    }
    return fallback;
}

auto textureAddress(const PackMaterialInput& input) -> TextureAddress {
    auto mode = [&](const char* name) {
        auto parameter = input.parameter(name);
        if (parameter && !parameter->value.strings.empty()) {
            const auto& value = parameter->value.strings.front();
            if (value == "clamp") {
                return TextureWrap::Clamp;
            }
            if (value == "mirror") {
                return TextureWrap::Mirror;
            }
        }
        return TextureWrap::Repeat;
    };
    return {mode("wrapS"), mode("wrapT")};
}

auto textureTransform(const PackMaterialInput& input) -> TextureTransform {
    auto scale = textureParameter(input, "transform:scale", glm::vec4(1.0f));
    auto translation = textureParameter(input, "transform:translation", glm::vec4(0.0f));
    auto angle = glm::radians(textureParameter(input, "transform:rotation", glm::vec4(0.0f)).x);
    auto c = std::cos(angle);
    auto s = std::sin(angle);
    // The mesh stores (u, 1-v). Flip V before and after the USD transform.
    return {
        .row0 = {c * scale.x, s * scale.y, translation.x - s * scale.y},
        .row1 = {-s * scale.x, c * scale.y, 1.0f - translation.y - c * scale.y},
    };
}

auto applyInterfaceValue(PackMaterialValue& field, const MaterialUse& use) -> bool {
    if (field.interfaceInput.empty()) {
        return true;
    }
    auto text = use.input(field.interfaceInput);
    if (!text) {
        return true;
    }
    auto& value = field.value;
    const auto& type = value.typeName;
    if (type == "asset" || type == "string" || type == "token") {
        value.strings = {*text};
        return true;
    }
    size_t count = 1;
    if (type == "float2" || type == "texCoord2f") {
        count = 2;
    } else if (type == "float3" || type == "color3f" || type == "normal3f" || type == "vector3f") {
        count = 3;
    } else if (type == "float4" || type == "color4f") {
        count = 4;
    }
    std::vector<double> numbers(count);
    const char* at = text->data();
    const char* end = at + text->size();
    for (size_t i = 0; i < count; i++) {
        if (i != 0) {
            if (at == end || *at != ',') {
                return false;
            }
            at++;
        }
        auto [next, error] = std::from_chars(at, end, numbers[i]);
        if (error != std::errc{} || !std::isfinite(numbers[i])) {
            return false;
        }
        at = next;
    }
    if (at != end) {
        return false;
    }
    value.numbers = std::move(numbers);
    return true;
}

} // namespace

static constexpr std::array surfaceInputs = {"roughness", "metallic", "occlusion", "normal"};

auto ViewScene::resolveMaterial(const std::string& key) -> const ResolvedMaterial& {
    auto [entry, added] = resolvedMaterials.try_emplace(key);
    auto& resolved = entry->second;
    if (!added) {
        return resolved;
    }
    auto use = parseMaterialInstanceKey(key);
    resolved.packId = use.asset;
    auto pack = materialPacks.find(use.asset);
    if (pack == materialPacks.end()) {
        return resolved;
    }
    resolved.pack = pack->second;
    if (!use.inputs.empty()) {
        auto instance = std::make_shared<MaterialPack>(*resolved.pack);
        for (auto& input : instance->inputs) {
            auto apply = [&](PackMaterialValue& field) {
                if (!applyInterfaceValue(field, use)) {
                    if (!input.interfaceDiagnostic.empty()) {
                        input.interfaceDiagnostic += " ";
                    }
                    input.interfaceDiagnostic += std::format("Invalid inputs:{}. The authored default applies.", field.interfaceInput);
                }
            };
            apply(input.source);
            for (auto& parameter : input.parameters) {
                apply(parameter);
            }
        }
        resolved.pack = std::move(instance);
    }
    auto textureOf = [&](const char* name) -> std::string {
        auto input = resolved.pack->input(name);
        auto id = input ? materialTextureId(*input) : std::string{};
        if (!id.empty() && !std::ranges::contains(resolved.textures, id)) {
            resolved.textures.push_back(id);
        }
        return id;
    };
    resolved.baseColorTexture = textureOf("diffuseColor");
    if (usesOpacity(*resolved.pack)) {
        resolved.opacityTexture = textureOf("opacity");
    }
    for (std::string_view name : surfaceInputs) {
        if (name == "normal" && isDecal(*resolved.pack)) {
            continue;
        }
        textureOf(name.data());
    }
    return resolved;
}

// A bound material uses its shader defaults. An unbound mesh uses its display colour.
auto ViewScene::material(const std::string& materialAsset, const std::optional<std::array<float, 3>>& displayColor) -> MaterialHandle {
    std::string key = materialAsset;
    if (key.empty()) {
        auto color = displayColor.value_or(std::array<float, 3>{1.0f, 1.0f, 1.0f});
        key = std::format("displayColor {} {} {}", color[0], color[1], color[2]);
    }
    if (auto it = materialByAsset.find(key); it != materialByAsset.end()) {
        return it->second;
    }
    MaterialDesc desc;
    if (const auto& resolved = resolveMaterial(materialAsset); resolved.pack != nullptr) {
        const auto& material = *resolved.pack;
        bool hasTransform = false;
        auto useTransform = [&](const PackMaterialInput& input) {
            auto transform = textureTransform(input);
            if (!hasTransform) {
                desc.uv = transform;
                hasTransform = true;
            } else if (transform != desc.uv && reportedTransformConflicts.insert(key).second) {
                LOG_WARNING("Scene", "MaterialTransformConflict", key)
                    .text(std::format("{} has different UV transforms. All inputs use the first texture transform.", key));
            }
        };
        desc.baseColorTexture = resolved.baseColorTexture.empty() ? TextureHandle{} : texture(resolved.baseColorTexture);
        auto diffuse = material.input("diffuseColor");
        if (desc.baseColorTexture && diffuse) {
            desc.baseColorAddress = textureAddress(*diffuse);
            desc.baseColorScale = textureParameter(*diffuse, "scale", glm::vec4(1.0f));
            desc.baseColorBias = textureParameter(*diffuse, "bias", glm::vec4(0.0f));
            useTransform(*diffuse);
        } else if (diffuse && !resolved.baseColorTexture.empty() && diffuse->parameter("fallback")) {
            auto fallback = textureParameter(*diffuse, "fallback", glm::vec4(0.0f));
            auto scale = textureParameter(*diffuse, "scale", glm::vec4(1.0f));
            auto bias = textureParameter(*diffuse, "bias", glm::vec4(0.0f));
            desc.baseColorFactor = glm::vec4(glm::vec3(fallback * scale + bias), 1.0f);
        } else {
            const auto& c = diffuse && diffuse->source.value.numbers.size() == 3 ? diffuse->source.value.numbers : previewSurfaceDefaults().input("diffuseColor")->source.value.numbers;
            desc.baseColorFactor = glm::vec4(c[0], c[1], c[2], 1.0f);
        }
        desc.roughness = material.scalar("roughness", desc.roughness);
        desc.metallic = material.scalar("metallic", desc.metallic);
        desc.occlusion = material.scalar("occlusion", desc.occlusion);
        desc.ior = material.scalar("ior", desc.ior);
        desc.opacityThreshold = material.scalar("opacityThreshold", 0.0f);
        desc.decal = isDecal(material);
        if (usesOpacity(material)) {
            desc.opacity = material.scalar("opacity", 1.0f);
            if (auto opacity = material.input("opacity")) {
                const auto& channel = opacity->channel;
                desc.opacityChannel = channel == "g" ? 1 : (channel == "b" ? 2 : (channel == "a" ? 3 : 0));
                desc.opacityAddress = textureAddress(*opacity);
                desc.opacityScale = textureParameter(*opacity, "scale", glm::vec4(1.0f))[desc.opacityChannel];
                desc.opacityBias = textureParameter(*opacity, "bias", glm::vec4(0.0f))[desc.opacityChannel];
                if (!resolved.opacityTexture.empty()) {
                    desc.opacityTexture = texture(resolved.opacityTexture);
                    if (desc.opacityTexture) {
                        useTransform(*opacity);
                    } else if (opacity->parameter("fallback")) {
                        auto fallback = textureParameter(*opacity, "fallback", glm::vec4(0.0f));
                        desc.opacity = fallback[desc.opacityChannel] * desc.opacityScale + desc.opacityBias;
                    }
                }
            }
        }
        std::array constants = {&desc.roughness, &desc.metallic, &desc.occlusion};
        for (size_t i = 0; i < surfaceInputs.size(); i++) {
            auto input = material.input(surfaceInputs[i]);
            if (!input || !input->diagnostic.empty()) {
                continue;
            }
            bool normal = i == desc.scalarMaps.size();
            if (normal && desc.decal) {
                continue; // the surface behind keeps its normal
            }
            if (normal && input->source.value.numbers.size() == 3) {
                const auto& value = input->source.value.numbers;
                desc.tangentNormal = glm::vec3(value[0], value[1], value[2]);
            }
            auto id = materialTextureId(*input);
            if (id.empty()) {
                continue;
            }
            auto& map = normal ? desc.normalMap : desc.scalarMaps[i];
            map.texture = texture(id);
            map.address = textureAddress(*input);
            useTransform(*input);
            auto scale = textureParameter(*input, "scale", glm::vec4(1.0f));
            auto bias = textureParameter(*input, "bias", glm::vec4(0.0f));
            auto fallback = textureParameter(*input, "fallback", glm::vec4(0.0f));
            bool useFallback = !map.texture && input->parameter("fallback");
            if (normal) {
                map.scale = glm::vec3(scale);
                map.bias = glm::vec3(bias);
                if (useFallback) {
                    desc.tangentNormal = glm::vec3(fallback * scale + bias);
                }
            } else {
                const auto& channel = input->channel;
                map.channel = channel == "g" ? 1 : (channel == "b" ? 2 : (channel == "a" ? 3 : 0));
                map.scale.x = scale[map.channel];
                map.bias.x = bias[map.channel];
                if (useFallback) {
                    *constants[i] = fallback[map.channel] * map.scale.x + map.bias.x;
                }
            }
        }
    } else if (displayColor) {
        desc.baseColorFactor = glm::vec4((*displayColor)[0], (*displayColor)[1], (*displayColor)[2], 1.0f);
    }
    if (!desc.baseColorTexture) {
        desc.baseColorTexture = constantTexture(desc.baseColorFactor);
    }
    auto handle = materialLibrary.find(key);
    if (const auto* existing = materialLibrary.get(handle); existing == nullptr || !(*existing == desc)) {
        handle = materialLibrary.add(key, std::make_shared<MaterialDesc>(desc));
    }
    materialByAsset[key] = handle;
    return handle;
}

auto lodRootInFrustum(const SceneLodRoot& root, const glm::vec3& eye, const glm::vec3& forward, const glm::vec3& right, float fovY, float aspect) -> bool {
    // The root's bounds: its first screen-size heuristic's extent, else a distance heuristic's box, else its center.
    std::array<glm::vec3, 2> bounds = {glm::vec3(0.0f), glm::vec3(0.0f)};
    bool found = false;
    for (const auto& heuristic : root.heuristics) {
        if (heuristic.kind == LodHeuristicKind::ScreenSize) {
            bounds = heuristic.extent;
            found = true;
            break;
        }
    }
    for (size_t i = 0; i < root.heuristics.size() && !found; i++) {
        const auto& heuristic = root.heuristics[i];
        if (heuristic.kind == LodHeuristicKind::Distance) {
            bounds = heuristic.box.value_or(std::array<glm::vec3, 2>{heuristic.center, heuristic.center});
            found = true;
        }
    }
    auto worldMin = glm::vec3(root.worldTransform * glm::vec4(bounds[0], 1.0f));
    auto worldMax = glm::vec3(root.worldTransform * glm::vec4(bounds[1], 1.0f));
    auto radius = glm::length(worldMax - worldMin) * 0.5f;
    auto center = glm::vec3(root.worldTransform * glm::vec4((bounds[0] + bounds[1]) * 0.5f, 1.0f));
    auto toCenter = center - eye;
    auto up = glm::cross(right, forward);
    float depth = glm::dot(toCenter, forward);
    float x = glm::dot(toCenter, right);
    float y = glm::dot(toCenter, up);
    float tanY = std::tan(fovY * 0.5f);
    float tanX = tanY * aspect;
    // A side plane's distance to the centre, against the radius: |x| - depth * tan is along the view, scaled by the plane's normal.
    bool insideX = std::abs(x) - depth * tanX <= radius * std::sqrt(1.0f + tanX * tanX);
    bool insideY = std::abs(y) - depth * tanY <= radius * std::sqrt(1.0f + tanY * tanY);
    return depth >= -radius && insideX && insideY;
}

auto ViewScene::collectChanges(const std::set<uint32_t>& meshesNow, const std::set<uint32_t>& materialsNow, const std::set<uint32_t>& texturesNow, SceneChanges& changes) -> void {
    PROFILE_ZONE_DETAIL("CollectChanges", Scene);
    // What no placement uses any more leaves the libraries and the renderer at once (a level not wanted waited for the unload delay as a
    // level, its placement holding its entries), and a mesh's pack is released (asked for again if wanted later).
    const auto& meshesKept = meshesNow;
    const auto& materialsKept = materialsNow;
    const auto& texturesKept = texturesNow;

    for (auto index : texturesKept) {
        if (!usedTextures.contains(index)) {
            changes.texturesAdded.emplace_back(TextureHandle{index}, textureLibrary.shared(TextureHandle{index}));
        }
    }
    for (auto index : meshesKept) {
        if (!usedMeshes.contains(index)) {
            changes.meshesAdded.emplace_back(MeshHandle{index}, meshLibrary.shared(MeshHandle{index}));
        }
    }
    for (auto index : materialsKept) {
        if (!usedMaterials.contains(index)) {
            changes.materialsChanged.emplace_back(MaterialHandle{index}, *materialLibrary.get(MaterialHandle{index}));
        }
    }
    // What isn't kept any more leaves the libraries; a handle is never reused, so the renderer can't confuse it with a later entry.
    for (auto index : usedMaterials) {
        if (!materialsKept.contains(index)) {
            changes.materialsRemoved.push_back(MaterialHandle{index});
        }
    }
    for (auto index : usedMeshes) {
        if (!meshesKept.contains(index)) {
            changes.meshesRemoved.push_back(MeshHandle{index});
        }
    }
    for (auto index : usedTextures) {
        if (!texturesKept.contains(index)) {
            changes.texturesRemoved.push_back(TextureHandle{index});
        }
    }
    // Entries made this pass but not used (a material replaced within it) and entries not kept are dropped; a dropped mesh's pack too.
    std::vector<MeshHandle> dropMeshes;
    meshLibrary.each([&](MeshHandle handle, const MeshDesc&) {
        if (!meshesKept.contains(handle.index)) {
            dropMeshes.push_back(handle);
        }
    });
    for (auto handle : dropMeshes) {
        auto asset = meshLibrary.key(handle);
        meshLibrary.remove(handle);
        if (!meshLibrary.find(asset) && !meshNames.contains(asset)) {
            if (auto pack = meshPacks.find(asset); pack != meshPacks.end()) {
                releaseMeshPack(pack->second);
                meshPacks.erase(pack);
            }
        }
    }
    std::vector<MaterialHandle> dropMaterials;
    materialLibrary.each([&](MaterialHandle handle, const MaterialDesc&) {
        if (!materialsKept.contains(handle.index)) {
            dropMaterials.push_back(handle);
        }
    });
    for (auto handle : dropMaterials) {
        materialLibrary.remove(handle);
    }
    std::vector<TextureHandle> dropTextures;
    textureLibrary.each([&](TextureHandle handle, const TextureDesc&) {
        if (!texturesKept.contains(handle.index)) {
            dropTextures.push_back(handle);
        }
    });
    for (auto handle : dropTextures) {
        textureLibrary.remove(handle);
    }
    usedMeshes = meshesKept;
    usedMaterials = materialsKept;
    usedTextures = texturesKept;
}

namespace viewcvars {

cvar::Bool purposeGuide{"scene.purposes.guide", false, "Load and draw prims of purpose guide (helpers: bounds, markers) beside the default ones."};
cvar::Bool purposeProxy{"scene.purposes.proxy", false, "Load and draw prims of purpose proxy (stand-ins for heavy geometry) beside the default ones."};

} // namespace viewcvars
