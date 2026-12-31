#pragma once

#include "Core/Memory/VisualAssetStorage.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Core/Memory/VisualCacheKeys.h"
#include "Creatures/Influence/StatusEffectCatalog.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonCache.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureRigidModelLoader.h"
#include "Creatures/Visual/Gltf/CreatureGltfCache.h"
#include "Items/ItemRenderAsset.h"
#include "Test/CreatureItemIconStorageFixture.h"
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include <chrono>
#include <cstring>
#include <thread>

namespace cutum::shared_visual_source_fixture
{
using gui_context_fixture::Require;
using shared_content_preview_fixture::RefuseIndexUpload;
using shared_content_preview_fixture::ReadCallerState;
using Json = nlohmann::json;

inline Json CheckVisualCacheKeys()
{
  using namespace visual_cache;
  {
    observation::Scope observed;
    {
      std::unordered_map<std::string, std::weak_ptr<int>> weak;
      std::unordered_set<std::string> failed;
      std::unordered_map<std::string, std::string> aliases;
      const auto retained = std::make_shared<int>(1);
      auto previous = std::make_shared<int>(2);
      PublishWeak(weak, "retained", retained);
      for (size_t i = 1; i < MaxWeakKeys; ++i)
        PublishWeak(weak, std::to_string(i), previous);
      const auto next = std::make_shared<int>(3);
      PublishWeak(weak, "next", next);
      Require(weak.size() == MaxWeakKeys && !weak.count("next") &&
                  weak.at("retained").lock() == retained && *next == 3,
              "full live table preserves existing entries and the new caller's model");
      std::unordered_map<std::string, std::shared_ptr<int>> strong;
      size_t used = 0;
      Require(PublishStrong(strong, "large", retained, used, MaxStrongBytes - 1) != strong.end() &&
                  PublishStrong(strong, "large", next, used, 1)->second == retained &&
                  used == MaxStrongBytes - 1 &&
                  PublishStrong(strong, "overflow", next, used, SIZE_MAX) == strong.end() &&
                  PublishStrong(strong, "last", next, used, 1) != strong.end() &&
                  used == MaxStrongBytes &&
                  PublishStrong(strong, "large", next, used, 1)->second == retained &&
                  PublishStrong(strong, "extra", next, used, 1) == strong.end() &&
                  strong.size() == 2 && used == MaxStrongBytes, "strong byte admission and concurrent winner");
      strong.clear();
      used = 0;
      for (size_t i = 0; i < MaxStrongKeys; ++i)
        PublishStrong(strong, std::to_string(i), retained, used, 1);
      Require(PublishStrong(strong, "0", next, used, 1)->second == retained &&
                  PublishStrong(strong, "extra", next, used, 1) == strong.end() &&
                  strong.size() == MaxStrongKeys && *next == 3, "strong winner and bypass");
      strong.clear();
      used = 0;
      Require(PublishStrong(strong, "extra", next, used, 1)->second == next, "strong cache resumes");
      static_assert(FitsUpload(MaxUploadBytes - 1, 1) && !FitsUpload(MaxUploadBytes, 1) &&
                    !FitsUpload(size_t(-1), 2) && !FitsUpload(1, size_t(-1)));
      previous.reset();
      PublishWeak(weak, "next", next);
      Require(weak.size() == 2 && weak.at("retained").lock() == retained && weak.at("next").lock() == next,
              "a different key reclaims expired controls and resumes caching");
      for (size_t i = 0; i < MaxFailedKeys; ++i)
        RememberFailure(failed, std::to_string(i));
      Require(!RememberFailure(failed, "0") && failed.size() == MaxFailedKeys &&
                  RememberFailure(failed, "new") && !RememberFailure(failed, "new") &&
                  failed.size() == MaxFailedKeys, "bounded failure history suppresses repeated misses");
      for (size_t i = 0; i < MaxItemAliases; ++i)
        RememberAlias(aliases, std::to_string(i), "retained");
      RememberAlias(aliases, "extra", "next");
      Require(aliases.size() == MaxItemAliases && !aliases.count("extra") &&
                  weak.at(aliases.at("0")).lock() == retained && weak.at("next").lock() == next,
              "alias saturation leaves canonical lookup available");
    }
    Require(!observation::State.live && !observation::State.blocks, "local cache tables fully retire");
  }
  return {{"strong_bytes", MaxStrongBytes}, {"strong_limit", MaxStrongKeys}, {"weak_limit", MaxWeakKeys}, {"negative_limit", MaxFailedKeys},
          {"alias_limit", MaxItemAliases}, {"after_sweep", 2}, {"retired", true}};
}

inline Json CheckItemQueueOwners()
{
  size_t payload{}, control{}, backing{};
  {
    observation::Scope scope;
    CreatureDrawQueue queue;
    auto item = std::make_shared<ItemDrawRequest>();
    item->Path = std::filesystem::path(std::wstring(96, L'p'));
    for (size_t i = 0; i < 16; ++i)
    {
      const auto key = std::string(48, 'k') + std::to_string(i);
      item->State.NodeTransforms.emplace(key, glm::mat4(1.f));
      item->State.HiddenNodes.insert(key);
      item->State.VisibleRoots.insert(key);
    }
    for (int i = 0; i < 2; ++i)
    {
      CreatureDrawRequest draw;
      draw.Kind = CreatureDrawKind::ItemSurface;
      draw.ItemSurface = item;
      queue.Push(std::move(draw));
    }
    item.reset();
    const auto check = [&](size_t references) {
      const auto live = observation::Snapshot().live;
      VisualAssetCensus census;
      census.AddQueue(queue);
      const auto result = census.Result();
      const auto &row = result.rows[static_cast<size_t>(VisualAssetKind::ItemDraw)];
      if (references == 2)
      {
        payload = row.detachedPayloadBytes;
        control = row.detachedControlBytes;
        backing = result.queueBytes;
        Require(payload && control && backing, "item draw has three distinct storage components");
      }
      Require(result.supported && result.queueBytes == backing &&
              row.references[static_cast<size_t>(VisualAssetOwner::Queue)] == references &&
              row.detached == (references ? 1u : 0u) &&
              row.detachedControlBytes == (references ? control : 0) &&
              row.detachedPayloadBytes == (references ? payload : 0) &&
              live == backing + (references ? control + payload : 0) &&
              observation::Snapshot().live == live + result.observerBytes,
              "shared item command and observer agree with live allocation requests");
    };
    check(2);
    queue.DiscardSince(1);
    check(1);
    queue.Clear();
    check(0);
  }
  Require(!observation::Snapshot().live && !observation::Snapshot().blocks, "item queue released");
  return {{"control", control}, {"payload", payload}, {"backing", backing}};
}

inline Json CheckRetainedVisualOwners()
{
  const auto index = [](VisualAssetKind kind) { return static_cast<size_t>(kind); };
  const auto role = [](VisualAssetOwner owner) { return static_cast<size_t>(owner); };
  size_t assetsBytes = 0, queueBytes = 0, observerBytes = 0;
  {
    observation::Scope observed;
    CreatureDrawQueue queue;
    auto gltf = std::make_shared<CreatureGltfMeshAsset>();
    auto &primitive = gltf->primitives.emplace_back();
    primitive.mesh.interleavedPosUv.resize(24);
    auto bones = std::make_shared<CreatureBoneSkeletonMeshAsset>();
    auto &cube = bones->boneMeshes.emplace_back().cubes.emplace_back();
    cube.indices.resize(36);
    auto item = std::make_shared<ItemRenderAsset>();
    item->Primitives.emplace_back().Vertices.resize(96);
    auto request = std::make_shared<ItemDrawRequest>();
    request->Asset = item;
    request->Path = "models/items/retained_fixture_geometry.gltf";
    request->State.HiddenNodes.emplace("retained_fixture_hidden_node");
    auto palette = std::make_shared<std::vector<glm::mat4>>(3);
    auto legacy = std::make_shared<LegacyItemPartsMesh>();
    legacy->meshes.emplace_back().indices.resize(12);
    const auto push = [&](CreatureDrawRequest draw) { queue.Push(std::move(draw)); };
    CreatureDrawRequest mesh;
    mesh.SkeletalMesh = {gltf, &primitive.mesh};
    push(std::move(mesh));
    mesh.SkinnedPrimitive = {gltf, &primitive};
    mesh.BoneMatrices = palette;
    push(std::move(mesh));
    mesh.SkeletalMesh = {bones, &cube};
    push(std::move(mesh));
    mesh.SkeletalMesh = {legacy, &legacy->meshes.front()};
    push(std::move(mesh));
    mesh.ItemSurface = request;
    push(std::move(mesh));
    const auto live = observation::Snapshot().live;
    {
      VisualAssetCensus census;
      census.AddQueue(queue);
      census.Add(gltf, VisualAssetOwner::World);
      census.Add(item, VisualAssetOwner::Preview);
      census.Add(palette, VisualAssetOwner::World);
      const auto snapshot = census.Result();
      Require(snapshot.supported && !snapshot.unmeasuredReferences,
              "known owned and aliasing draws compose to one source snapshot");
      for (const auto &row : snapshot.rows)
        assetsBytes += row.detachedControlBytes + row.detachedPayloadBytes;
      queueBytes = snapshot.queueBytes;
      observerBytes = snapshot.observerBytes;
      Require(assetsBytes + queueBytes == live &&
                  observation::Snapshot().live == live + observerBytes,
              "retained asset, queue and observer requests match independent live allocation");
      const auto &gltfRow = snapshot.rows[index(VisualAssetKind::Gltf)];
      Require(gltfRow.detached == 1 && gltfRow.references[role(VisualAssetOwner::Queue)] == 2 &&
                  gltfRow.references[role(VisualAssetOwner::World)] == 1 &&
                  snapshot.rows[index(VisualAssetKind::Item)].detached == 1 &&
                  snapshot.rows[index(VisualAssetKind::Palette)].detached == 1,
              "aliases across requests and receivers are counted as one coallocation");
      census.Add(gltf, VisualAssetOwner::Cache);
      const auto resident = census.Result().rows[index(VisualAssetKind::Gltf)];
      Require(resident.cached == 1 && resident.shared == 1 && resident.detached == 0 &&
                  !resident.detachedControlBytes && !resident.detachedPayloadBytes,
              "cache accounting is joined without charging the same asset again");
    }
    Require(observation::Snapshot().live == live, "closing the observer retires its own table");
    queue.Clear();
    request.reset();
    gltf.reset();
    bones.reset();
    item.reset();
    palette.reset();
    legacy.reset();
    Require(observation::Snapshot().live == queueBytes,
            "clearing the receivers retires all detached allocations except retained queue backing");
  }
  Require(!observation::Snapshot().live && !observation::Snapshot().blocks,
          "the queue retires its backing on scope exit");
  {
    VisualAssetCensus census;
    const std::shared_ptr<ItemRenderAsset> external(new ItemRenderAsset);
    census.Add(external, VisualAssetOwner::Preview);
    const auto snapshot = census.Result();
    Require(!snapshot.supported && snapshot.unmeasuredReferences == 1 &&
                !snapshot.rows[index(VisualAssetKind::Item)].detached,
            "an external control is reported without assigning a default-factory bound");
  }
  {
    creature_item_icon_fixture::PlatformFixture platform;
    const auto path = IUPlatformPaths::Current().AssetRoot() / "models/items/bucket/model.gltf";
    auto &cache = CreatureGltfCache::Instance();
    cache.Clear();
    auto old = cache.LoadFromPath(path);
    Require(old && !old->primitives.empty(), "load the real glTF cache predecessor");
    std::weak_ptr<CreatureGltfMeshAsset> predecessor = old;
    CreatureDrawQueue queue;
    CreatureDrawRequest draw;
    draw.SkeletalMesh = {old, &old->primitives.front().mesh};
    queue.Push(std::move(draw));
    VisualAssetStorage resident;
    {
      VisualAssetCensus census;
      resident = cache.InspectOwnedStorage(&census);
      census.AddQueue(queue);
      const auto counts = census.Result().rows[index(VisualAssetKind::Gltf)];
      Require(resident.live == 1 && counts.cached == 1 && counts.shared == 1 && !counts.detached,
              "live cache publication overlaps the real queued predecessor");
    }
    old.reset();
    cache.Clear();
    auto current = cache.LoadFromPath(path);
    Require(current && predecessor.lock() != current, "reload publishes a different allocation");
    {
      VisualAssetCensus census;
      const auto loaded = cache.InspectOwnedStorage(&census);
      census.AddQueue(queue);
      const auto counts = census.Result().rows[index(VisualAssetKind::Gltf)];
      Require(loaded.live == 1 && counts.cached == 1 && !counts.shared && counts.detached == 1 &&
                  counts.detachedControlBytes == resident.controlBytes &&
                  counts.detachedPayloadBytes == resident.payloadBytes,
              "the real predecessor moves from shared to detached while the new cache stays live");
    }
    queue.Clear();
    Require(predecessor.expired(), "clearing the final real draw releases the earlier cache payload");
    cache.Clear();
  }
  return {{"status", "PASS"}, {"item_queue", CheckItemQueueOwners()},
          {"asset_bytes", assetsBytes}, {"queue_bytes", queueBytes},
          {"observer_bytes", observerBytes}, {"external_factory_reported", true},
          {"real_cache_reload_composed", true}};
}

struct ColdLoad
{
  size_t peak{}, retained{}, attempts{};
  void Capture(size_t owned)
  {
    const auto sample = observation::Snapshot();
    Require(sample.live == owned && sample.peak > sample.live && sample.live && sample.attempts,
            "cold load separates construction peak from retained ownership before reuse");
    peak = sample.peak;
    retained = sample.live;
    attempts = sample.attempts;
  }
  Json Report() const
  {
    return {{"peak", peak}, {"retained", retained}, {"attempts", attempts}};
  }
};

inline Json CheckRigidModels(const std::filesystem::path &report)
{
  auto root = report;
  root += ".rigid-model";
  Require(std::filesystem::create_directory(root), "create isolated rigid model input");
  const auto directory = root.string();
  const std::string file = "rigid_model.json";
  const std::string aliasPath = "./rigid_model.json";
  const std::string id = "fixture_hinged_rigid_model_forelimb";
  const auto write = [&](float width)
  {
    std::ofstream output(root / file);
    output << Json{{"parts", Json::array({{{"id", id},
        {"texture", "fixture_external_texture_stem"}, {"size", {width, 1, 1}},
        {"pivot", {1, 2, 3}}, {"limb", "fixture_extended_limb_name"}}})}};
    Require(bool(output), "write rigid model input");
  };

  auto &cache = CreatureRigidModelCache::Instance();
  cache.Clear();
  Require(cache.InspectOwnedStorage().cpuBytes == 0, "rigid cache has no dormant table");
  write(2.f);

  size_t attempts = 0;
  ColdLoad rigidCold;
  VisualAssetStorage loaded;
  {
    observation::Scope observed;
    auto parts = cache.LoadParts(directory, file);
    attempts = observation::State.attempts;
    loaded = cache.InspectOwnedStorage();
    rigidCold.Capture(loaded.cpuBytes);
    Require(loaded.supported && loaded.live == 1 &&
                loaded.cpuBytes == observation::State.live && parts &&
                parts->size() == 1 && parts->front().Id == id &&
                parts->front().HasPivot && parts->front().sizeBlocks.x == 2.f,
            "rigid table, control and payload match independent live requests");
    auto alias = cache.LoadParts(directory, aliasPath);
    Require(alias == parts && observation::State.live == loaded.cpuBytes,
            "a lexical path alias shares the original immutable payload");
    cache.Clear();
    const auto detachedBytes = loaded.controlBytes + loaded.payloadBytes;
    Require(cache.InspectOwnedStorage().cpuBytes == 0 &&
                observation::State.live == detachedBytes,
            "clearing the cache leaves exactly the bytes held by external readers");
    parts.reset();
    Require(observation::State.live == detachedBytes &&
                alias->front().sizeBlocks.x == 2.f,
            "the earlier generation remains usable until its final reader lets go");
    alias.reset();
    Require(observation::State.live == 0 && observation::State.blocks == 0,
            "the last reader retires all detached rigid storage");
  }

  Require(attempts > 0, "cold rigid publication performs allocations");
  {
    observation::Scope refused(attempts - 1);
    bool failed = false;
    try { cache.LoadParts(directory, file); }
    catch (const std::bad_alloc &) { failed = true; }
    Require(failed && cache.InspectOwnedStorage().cpuBytes == 0 &&
                observation::State.live == 0 && observation::State.blocks == 0,
            "refused rigid publication leaves no cache entry or payload");
  }
  size_t overlapPeak{};
  {
    observation::Scope observed;
    auto reader = cache.LoadParts(directory, file);
    cache.Clear();
    const size_t detached = loaded.controlBytes + loaded.payloadBytes;
    Require(reader && observation::Snapshot().live == detached, "rigid reader survives invalidation");
    {
      std::lock_guard lock(observation::StateMutex);
      observation::State.fail_after = observation::State.attempts + attempts - 1;
    }
    bool refused = false;
    try { cache.LoadParts(directory, file); }
    catch (const std::bad_alloc &) { refused = true; }
    {
      std::lock_guard lock(observation::StateMutex);
      observation::State.fail_after = SIZE_MAX;
    }
    Require(refused && !cache.InspectOwnedStorage().cpuBytes &&
                observation::Snapshot().live == detached && reader->front().Id == id,
            "rigid refusal retains only earlier reader");
    auto retry = cache.LoadParts(directory, file);
    overlapPeak = observation::Snapshot().peak;
    Require(retry && retry != reader && observation::Snapshot().live == detached + loaded.cpuBytes &&
                overlapPeak == detached + rigidCold.peak,
            "rigid retry peak includes exactly one detached generation");
    reader.reset();
    Require(observation::Snapshot().live == loaded.cpuBytes, "rigid retry independently owned");
    cache.Clear();
    retry.reset();
    Require(!observation::Snapshot().live && !observation::Snapshot().blocks, "rigid overlap retired");
  }
  auto predecessor = cache.LoadParts(directory, file);
  Require(bool(predecessor), "refused rigid publication can be retried");
  write(5.f);
  cache.Clear();
  auto successor = cache.LoadParts(directory, file);
  Require(successor && predecessor != successor &&
              predecessor->front().sizeBlocks.x == 2.f &&
              successor->front().sizeBlocks.x == 5.f,
          "replacement publishes new parts while existing readers retain their earlier data");
  cache.Clear();
  return {{"status", "PASS"}, {"cold", rigidCold.Report()}, {"table_bytes", loaded.tableBytes},
          {"control_bytes", loaded.controlBytes}, {"payload_bytes", loaded.payloadBytes},
          {"publication_refusal_index", attempts - 1}, {"overlap_peak", overlapPeak},
          {"detached_bytes", loaded.controlBytes + loaded.payloadBytes}};
}

struct ParseWitness
{
  inline static size_t baseline{}, upper{}, requests{}, largest{};
  inline static bool valid{};
  static void Attempt(size_t bytes) noexcept
  {
    const auto live = observation::State.live;
    ++requests;
    if (live < baseline || bytes > upper || live - baseline > upper - bytes)
      valid = false;
    else
      largest = std::max(largest, live - baseline + bytes);
  }
  static void Window(const CatalogJsonSourceShape *shape) noexcept
  {
    if (!shape)
    {
      observation::BeforeAttempt = nullptr;
      return;
    }
    if (!observation::BeforeAttempt)
    {
      baseline = observation::State.live;
      valid &= !shape->bytes;
      observation::BeforeAttempt = Attempt;
    }
    upper = shape->requested_heap_upper;
    valid &= shape->kind == CatalogJsonKind::StatusEffects && shape->model_supported && !shape->overflow;
  }
};

inline Json CheckStatusCatalog(const std::filesystem::path &report)
{
  const auto cold = UStatusEffectCatalog::InspectPublishedStorage();
  Require(cold.supported && !cold.published && !cold.tableBytes && cold.inlineBytes > 0,
          "observing the cold status catalog does not initialize its table");
  {
    observation::Scope refused(0);
    bool failed = false;
    try { UStatusEffectCatalog::Get(); }
    catch (const std::bad_alloc &) { failed = true; }
    Require(failed && !UStatusEffectCatalog::InspectPublishedStorage().published && !observation::State.live,
            "refused first status-catalog construction leaves no published state");
  }
  const UStatusEffectCatalog *first = nullptr, *second = nullptr;
  std::thread one([&] { first = &UStatusEffectCatalog::Get(); });
  std::thread two([&] { second = &UStatusEffectCatalog::Get(); });
  one.join();
  two.join();
  const auto warm = UStatusEffectCatalog::InspectPublishedStorage();
  Require(first && first == second && first->Find("bleed") && first->Find("slow") && warm.published &&
              warm.builtinsReady && warm.filesAttempted && warm.inlineBytes == cold.inlineBytes,
          "independent first-use callers share one complete status catalog");

  auto root = report;
  // Preserve an interrupted run's inputs and keep later runs independent.
  root += ".status-catalog." + std::to_string(
      std::chrono::steady_clock::now().time_since_epoch().count());
  Require(std::filesystem::create_directory(root), "create isolated status-effect input folder");
  const std::string longer = "effect_catalog_fixture_owned_identifier";
  {
    std::ofstream(root / "override.json") << Json{{"id", "bleed"}, {"health_per_tick", -7.5f}};
    std::ofstream(root / "custom.json") << Json{{"id", longer}, {"stack", "stack"}, {"max_stacks", 3}, {"description", std::string(9000, 'x')}};
  }
  size_t tableBytes = 0, overlapPeak = 0;
  ColdLoad statusCold;
  StatusParseSource source;
  source.observe = ParseWitness::Window;
  Require(!observation::BeforeAttempt, "status parser owns an isolated observer");
  ParseWitness::valid = true;
  ParseWitness::requests = ParseWitness::largest = 0;
  const auto input = root.string();
  {
    const auto before = GetCatalogJsonSourceSnapshot();
    observation::Scope observed;
    {
      auto local = UStatusEffectCatalog::LoadFromDirectory(input, &source);
      const auto status = local.InspectOwnedStorage();
      statusCold.Capture(status.tableBytes);
      Require(!observation::BeforeAttempt && ParseWitness::valid && ParseWitness::requests &&
                  source.supported && source.files == 2 && source.windows == 4 && source.upper >= ParseWitness::largest,
              "every status parser allocation fits the active input window before publication");
      Require(status.supported && status.tableBytes == observation::State.live && status.definitions == 3 &&
                  local.Find("bleed") && local.Find("bleed")->HealthPerTick == -7.5f && local.Find("slow") &&
                  local.Find(longer) && local.Find(longer)->Stack == StatusStackPolicy::Stack,
              "status source equals live requests and preserves overrides and fallback definitions");
      auto replacement = *local.Find(longer);
      replacement.MaxStacks = 5;
      const auto original = local.Find(longer);
      observation::State.fail_after = observation::State.attempts;
      bool failed = false;
      try { local.Register(replacement); }
      catch (const std::bad_alloc &) { failed = true; }
      observation::State.fail_after = SIZE_MAX;
      Require(failed && local.Find(longer) == original && original->MaxStacks == 3,
              "refused definition copy preserves the live definition and address");
      local.Register(replacement);
      Require(local.Find(longer) == original && original->MaxStacks == 5, "same-key retry preserves borrowed definition address");
      tableBytes = status.tableBytes;
    }
    const auto after = GetCatalogJsonSourceSnapshot();
    const auto index = static_cast<size_t>(CatalogJsonKind::StatusEffects);
    Require(after.attempts[index] == before.attempts[index] + 2 && after.active == before.active &&
                !observation::State.live && !observation::State.blocks,
            "status parser records two actual files and all local source requests retire");
  }
  {
    observation::Scope observed;
    {
      auto firstTable = UStatusEffectCatalog::LoadFromDirectory(input);
      const auto *held = firstTable.Find(longer);
      Require(held && observation::Snapshot().live == tableBytes, "first local table retained");
      {
        auto secondTable = UStatusEffectCatalog::LoadFromDirectory(input);
        const auto *secondEntry = secondTable.Find(longer);
        overlapPeak = observation::Snapshot().peak;
        Require(secondEntry && secondEntry != held && secondTable.InspectOwnedStorage().tableBytes == tableBytes &&
                    observation::Snapshot().live == 2 * tableBytes && overlapPeak == tableBytes + statusCold.peak,
                "second local catalog construction includes earlier table once");
      }
      Require(firstTable.Find(longer) == held && held->MaxStacks == 3 && observation::Snapshot().live == tableBytes,
              "earlier definition remains valid after temporary table retires");
    }
    Require(!observation::Snapshot().live && !observation::Snapshot().blocks, "local tables retired");
  }
  {
    std::ofstream(root / "unreadable_definition.json") << "{\"id\": [";
  }
  const auto withMalformed = UStatusEffectCatalog::LoadFromDirectory(input);
  Require(withMalformed.InspectOwnedStorage().definitions == 3 && withMalformed.Find("slow"),
          "malformed content preserves the remaining effects and builtins");
  return {{"status", "PASS"}, {"cold", statusCold.Report()}, {"local_table_bytes", tableBytes},
          {"parser_windows", source.windows}, {"parser_upper", source.upper}, {"overlap_peak", overlapPeak},
          {"parser_peak", ParseWitness::largest}, {"parser_requests", ParseWitness::requests}, {"local_definitions", 3},
          {"cold_preserved", true}, {"cold_refusal_recovered", true}, {"shared_first_use", true},
          {"override_replacement_recovered", true}};
}

template<class Cache, class Loader>
inline std::pair<size_t, size_t> CheckWeakAsset(Cache &cache, ColdLoad &cold, const Loader &load)
{
  cache.Clear();
  const auto baseline = cache.InspectOwnedStorage();
  observation::Scope epoch;
  auto asset = load();
  cold.Capture(cache.InspectOwnedStorage().cpuBytes - baseline.cpuBytes);
  Require(bool(asset), "visual fixture loads the original model");
  Require(load().get() == asset.get(), "same visual key shares its live asset");
  const auto live = cache.InspectOwnedStorage();
  Require(live.supported && live.live == 1 && !live.expired && live.controlBytes && live.payloadBytes &&
              live.cpuBytes == baseline.cpuBytes + observation::State.live,
          "live weak model table, control and payload match independent allocation observations");
  asset.reset();
  const auto expired = cache.InspectOwnedStorage();
  Require(expired.supported && !expired.live && expired.expired == 1 && !expired.payloadBytes &&
              expired.controlBytes == live.controlBytes && expired.cpuBytes == baseline.cpuBytes + observation::State.live,
          "expired weak key retains only its node and original coallocation");
  cache.Clear();
  Require(!cache.InspectOwnedStorage().controlBytes && !observation::State.live && !observation::State.blocks,
          "clearing the weak cache retires the expired control allocation");
  return {live.payloadBytes, live.controlBytes};
}

inline void CheckRetiredGpuNames(const std::array<GLuint, 3> &names)
{
  Require(names[0] && names[1] && names[2] && !glIsVertexArray(names[0]) &&
              !glIsBuffer(names[1]) && !glIsBuffer(names[2]), "refused upload retires every provisional GL name");
}

struct RefuseSkinMapping
{
  PFNGLMAPBUFFERRANGEPROC map = __glewMapBufferRange;
  inline static PFNGLUNMAPBUFFERPROC unmap{};
  explicit RefuseSkinMapping(bool refuseMap)
  {
    unmap = __glewUnmapBuffer;
    if (refuseMap)
      __glewMapBufferRange = RefuseMap;
    else
      __glewUnmapBuffer = InvalidContents;
  }
  ~RefuseSkinMapping()
  {
    __glewMapBufferRange = map;
    __glewUnmapBuffer = unmap;
  }
  static void *GLAPIENTRY RefuseMap(GLenum, GLintptr, GLsizeiptr, GLbitfield) { return nullptr; }
  static GLboolean GLAPIENTRY InvalidContents(GLenum target)
  {
    unmap(target);
    return GL_FALSE;
  }
};

inline std::pair<size_t, size_t> CheckGpu()
{
  auto &cache = CreatureMeshGpuCache::Instance();
  cache.DestroyAll();
  BoneSkeletonCubeMeshCpu skeletal;
  skeletal.interleavedPosUv = {0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f};
  skeletal.indices = {0, 1, 2};
  GltfPrimitiveCpu skinned;
  skinned.mesh = skeletal;
  skinned.jointIndices = {1, 2, 3, 4, 5, 6, 7, 8, 9};
  skinned.jointWeights = {.5f, .25f, .125f, .125f, 1, 0, 0, 0, 1};
  const auto caller = ReadCallerState();
  {
    RefuseIndexUpload refused;
    Require(!cache.GetOrCreateSkeletalMeshVao(skeletal), "refuse skeletal index upload");
  }
  CheckRetiredGpuNames(RefuseIndexUpload::Observed);
  size_t count = 99;
  {
    RefuseIndexUpload refused;
    Require(!cache.GetOrCreateGltfSkinnedMeshVao(skinned, count) && !count, "refuse skinned index upload");
  }
  CheckRetiredGpuNames(RefuseIndexUpload::Observed);
  for (bool refuseMap : {true, false})
  {
    RefuseIndexUpload observe(false);
    RefuseSkinMapping refused(refuseMap);
    count = 99;
    Require(!cache.GetOrCreateGltfSkinnedMeshVao(skinned, count) && !count &&
                !cache.InspectOwnedStorage().skinned && ReadCallerState() == caller,
            "mapping refusal or invalid contents leave no published skinned mesh");
    CheckRetiredGpuNames(RefuseIndexUpload::Observed);
  }
  const auto baseline = cache.InspectOwnedStorage();
  Require(!baseline.skeletal && !baseline.skinned && ReadCallerState() == caller, "refused work leaves the GPU cache unpublished and restores bindings");
  {
    RefuseIndexUpload upload(false);
    observation::Scope refused(0);
    bool failed = false;
    try { cache.GetOrCreateSkeletalMeshVao(skeletal); }
    catch (const std::bad_alloc &) { failed = true; }
    Require(failed && !cache.InspectOwnedStorage().skeletal && !observation::State.live,
            "GPU upload is provisional until table allocation succeeds");
    CheckRetiredGpuNames(RefuseIndexUpload::Observed);
  }

  observation::Scope epoch;
  const auto normal = cache.GetOrCreateSkeletalMeshVao(skeletal);
  const auto animated = cache.GetOrCreateGltfSkinnedMeshVao(skinned, count);
  Require(normal && animated && count == 3 && ReadCallerState() == caller, "both GPU uploads retry without disturbing caller bindings");
  Require(normal == cache.GetOrCreateSkeletalMeshVao(skeletal) && animated == cache.GetOrCreateGltfSkinnedMeshVao(skinned, count),
          "the same completed GPU work reuses both cache entries");
  const auto live = cache.InspectOwnedStorage();
  GLint64 vertex = 0, index = 0;
  for (GLuint vao : {normal, animated})
  {
    glBindVertexArray(vao);
    GLint vbo = 0;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, GLuint(vbo));
    GLint64 component = 0;
    glGetBufferParameteri64v(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &component);
    if (vao == animated)
    {
      std::array<unsigned char, 120> expected{}, actual{};
      for (size_t i = 0; i < 3; ++i)
        std::memcpy(expected.data() + 40*i, skeletal.interleavedPosUv.data() + 5*i, 20);
      for (size_t i = 0; i < 9; ++i)
      {
        expected[40*(i/4) + 20 + i%4] = skinned.jointIndices[i];
        std::memcpy(expected.data() + 40*(i/4) + 24 + 4*(i%4), &skinned.jointWeights[i], 4);
      }
      glGetBufferSubData(GL_ARRAY_BUFFER, 0, actual.size(), actual.data());
      Require(component == 120 && actual == expected && glGetError() == GL_NO_ERROR,
              "mapped skin upload preserves each channel and zero fills missing components");
    }
    vertex += component;
    glGetBufferParameteri64v(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &component);
    index += component;
  }
  glBindVertexArray(GLuint(caller.vao));
  glBindBuffer(GL_ARRAY_BUFFER, GLuint(caller.array));
  Require(live.supported && live.skeletal == 1 && live.skinned == 1 && live.tableBytes == baseline.tableBytes + observation::State.live &&
              live.vertexBytes == size_t(vertex) && live.indexBytes == size_t(index) && vertex > 0 && index > 0,
          "GPU cache table and both buffer totals match independent allocation and driver queries");
  cache.DestroyAll();
  Require(!observation::State.live && !glIsVertexArray(normal) && !glIsVertexArray(animated) && ReadCallerState() == caller,
          "cache teardown retires published GPU objects and selected CPU allocations");
  return {live.vertexBytes, live.indexBytes};
}

inline Json CheckVisualSources()
{
  creature_item_icon_fixture::PlatformFixture platform;
  const auto root = IUPlatformPaths::Current().AssetRoot();
  const auto path = root / "models/items/bucket/model.gltf";
  const auto alternate = path.parent_path() / "." / path.filename();
  ClearItemSurfaceAssets();
  const auto baseline = InspectItemSurfaceAssetStorage();
  ColdLoad itemCold, gltfCold, boneCold;
  size_t itemPayload = 0, itemControl = 0, attempts = 0;
  {
    observation::Scope epoch;
    auto asset = FindItemSurfaceAsset(path, UItemDefinitionStorage::ContentRevision());
    attempts = observation::State.attempts;
    itemCold.Capture(InspectItemSurfaceAssetStorage().cpuBytes - baseline.cpuBytes);
    Require(asset && FindItemSurfaceAsset(alternate, UItemDefinitionStorage::ContentRevision()) == asset,
            "canonical item asset is shared by both path spellings");
    const auto live = InspectItemSurfaceAssetStorage();
    Require(live.supported && live.live == 1 && live.aliases == 2 && live.controlBytes && live.payloadBytes &&
                live.cpuBytes == baseline.cpuBytes + observation::State.live,
            "item asset payload and alias stores agree with independent allocation observation");
    ClearItemSurfaceAssets();
    Require(!InspectItemSurfaceAssetStorage().live && observation::State.live == live.controlBytes + live.payloadBytes,
            "clearing the item cache preserves a separately held publication");
    asset.reset();
    Require(!observation::State.live && !observation::State.blocks, "last detached item reference retires its payload");
    itemPayload = live.payloadBytes;
    itemControl = live.controlBytes;
  }
  {
    Require(attempts > 0, "record item publication allocation count");
    observation::Scope epoch(attempts - 1);
    bool failed = false;
    try { FindItemSurfaceAsset(path, UItemDefinitionStorage::ContentRevision()); }
    catch (const std::bad_alloc &) { failed = true; }
    const auto rejected = InspectItemSurfaceAssetStorage();
    Require(failed && !rejected.live && !rejected.aliases && !observation::State.live,
            "refused final alias request retires the unpublished item and its key");
  }
  auto &gltf = CreatureGltfCache::Instance();
  const auto gltfStorage = CheckWeakAsset(gltf, gltfCold, [&] { return gltf.LoadFromPath(path); });
  auto &bones = CreatureBoneSkeletonCache::Instance();
  const auto sourceDir = (root / "models/creatures/human").string();
  const auto boneStorage = CheckWeakAsset(bones, boneCold, [&] { return bones.Load("human", "geometry.geo.json", {}, sourceDir); });
  // Compare one uninterrupted allocation epoch with the separate cold
  // windows above. Cache invalidation does not release a draw holder.
  const auto owned = [&] {
    return InspectItemSurfaceAssetStorage().cpuBytes + gltf.InspectOwnedStorage().cpuBytes +
           bones.InspectOwnedStorage().cpuBytes;
  };
  const auto clear = [&] { ClearItemSurfaceAssets(); gltf.Clear(); bones.Clear(); };
  const size_t base = owned();
  const size_t retained = itemCold.retained + gltfCold.retained + boneCold.retained;
  const size_t window = std::max({itemCold.peak, itemCold.retained + gltfCold.peak,
                                 itemCold.retained + gltfCold.retained + boneCold.peak});
  const auto item = [&] { return FindItemSurfaceAsset(path, UItemDefinitionStorage::ContentRevision()); };
  const auto skeleton = [&] { return bones.Load("human", "geometry.geo.json", {}, sourceDir); };
  Json overlap = Json::array();
  for (bool releaseOldFirst : {true, false})
  {
    size_t detached{}, peak{};
    {
      observation::Scope epoch;
      auto oldItem = item();
      auto oldMesh = gltf.LoadFromPath(path);
      auto oldBones = skeleton();
      Require(oldItem && oldMesh && oldBones && owned() == base + retained &&
                  observation::Snapshot().live == retained && observation::Snapshot().peak == window,
              "combined visual construction matches isolated retained prefixes");
      clear();
      detached = observation::Snapshot().live;
      Require(owned() == base && detached == itemPayload + itemControl + gltfStorage.first +
                  gltfStorage.second + boneStorage.first + boneStorage.second,
              "cleared caches leave precisely the three detached payloads and controls");
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = observation::State.attempts + itemCold.attempts - 1;
      }
      bool refused = false;
      try { item(); }
      catch (const std::bad_alloc &) { refused = true; }
      {
        std::lock_guard lock(observation::StateMutex);
        observation::State.fail_after = SIZE_MAX;
      }
      Require(refused && observation::Snapshot().refusals && owned() == base &&
                  observation::Snapshot().live == detached,
              "replacement refusal preserves detached holders without a partial publication");
      auto newItem = item();
      auto newMesh = gltf.LoadFromPath(path);
      auto newBones = skeleton();
      peak = observation::Snapshot().peak;
      Require(newItem && newMesh && newBones && newItem != oldItem && newMesh != oldMesh &&
                  newBones != oldBones && owned() == base + retained &&
                  observation::Snapshot().live == detached + retained && peak == detached + window,
              "replacement peak includes the still-held generation exactly once");
      const auto releaseOld = [&] { oldItem.reset(); oldMesh.reset(); oldBones.reset(); };
      const auto releaseNew = [&] { clear(); newItem.reset(); newMesh.reset(); newBones.reset(); };
      if (releaseOldFirst)
      {
        releaseOld();
        Require(observation::Snapshot().live == retained, "replacement survives previous generation");
        releaseNew();
      }
      else
      {
        releaseNew();
        Require(observation::Snapshot().live == detached, "previous generation survives replacement");
        releaseOld();
      }
      Require(owned() == base && !observation::Snapshot().live && !observation::Snapshot().blocks,
              "both generations fully retire");
    }
    overlap.push_back({{"old_first", releaseOldFirst}, {"detached", detached}, {"retained", retained},
                       {"window", window}, {"peak", peak}, {"refusal_recovered", true}});
  }
  const auto buffers = CheckGpu();
  return {{"status", "PASS"}, {"cold", {{"item", itemCold.Report()}, {"gltf", gltfCold.Report()}, {"bones", boneCold.Report()}}},
          {"generation_overlap", overlap}, {"item_payload_bytes", itemPayload}, {"item_control_bytes", itemControl},
          {"gltf_payload_bytes", gltfStorage.first}, {"gltf_expired_control_bytes", gltfStorage.second},
          {"skeleton_payload_bytes", boneStorage.first}, {"skeleton_expired_control_bytes", boneStorage.second},
          {"skin_upload", {{"verified_bytes", 120}, {"map_refusal", true}, {"invalid_unmap", true}}},
          {"vertex_buffer_bytes", buffers.first}, {"index_buffer_bytes", buffers.second},
          {"alias_refusal_recovered", true}, {"detached_item_retired", true}, {"gpu_refusals_recovered", true}};
}

} // namespace cutum::shared_visual_source_fixture
