#pragma once

#include "Test/LightOnlyCatalogCutoverFixture.h"
#include "Test/OrdinaryNewObservation.h"
#include "World/Lighting/SceneLightRefresh.h"

namespace cutum::block_emission_world_retry_fixture
{
using namespace light_only_catalog_cutover_fixture;

struct Scene
{
  explicit Scene(const fs::path &scratch, LightingMode mode)
      : Core(BaseTextures, Textures, nullptr, nullptr, World, nullptr, nullptr)
  {
    auto placeholder = std::make_shared<UPlaceholderTextureCache>(scratch, 16, glm::vec3(1.f));
    LightOnlyCatalogCutoverFixtureAccess::ConfigureCore(Core, Definitions, Merge, placeholder);
    Merge->Rebuild({}, placeholder, 16);
    BlockDefinition stone;
    stone.Name = "s5_cutover_receiver";
    stone.Physics = BlockPhysicsProfile::Solid();
    auto emitter = stone;
    emitter.Name = "s5_cutover_emitter";
    emitter.Lighting.Emission = 14;
    Merge->RegisterRuntimeBlock(stone, {});
    Merge->RegisterRuntimeBlock(emitter, {});
    const auto flush = Merge->FlushRuntimeOverlay();
    Require(flush.PatchedDescriptors.size() == 2 && flush.RemovedBlockIds.empty(),
            "retry fixture owns the real committed same-ID runtime overlay");
    Merge->PopulateBlockDefinitionStorage(*Definitions);
    Receiver = Merge->ResolveName(stone.Name);
    Source = Merge->ResolveName(emitter.Name);
    Require(Receiver != BLOCK_AIR && Source != BLOCK_AIR && Source != Receiver,
            "retry fixture resolves the ordinary material and emitter IDs");

    World->SetStreamingEnabled(false);
    auto &blocks = World->GetBlockWorld();
    blocks.SetVerticalProfile({0, 31, 0});
    blocks.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int x = -16; x <= 31; ++x)
      for (int z = -16; z <= 31; ++z)
        blocks.SetBlock({x, 15, z}, Receiver);
    for (const auto cell : Receivers)
      blocks.SetBlock(cell, Receiver);
    blocks.SetBlock(Emitter, Source);
    for (int x = -1; x <= 1; ++x)
      for (int z = -1; z <= 1; ++z)
        Targets.push_back({x, 0, z});
    auto settings = RenderSettings::Default();
    settings.Lighting = mode;
    settings.LightingModeExplicit = true;
    settings.AsyncMeshing = false;
    settings.GpuPackedMeshing = false;
    settings.GreedyMeshing = settings.FaceQuads = true;
    World->SetRenderSettings(settings);
    Require(World->RequiresLightingLitGate() == (mode == LightingMode::Full),
            "the actual world lighting pipeline is the requested Full or Flat mode");
  }

  UBlockWorld &Blocks() { return World->GetBlockWorld(); }
  UBlockRegistry &Registry() { return World->GetBlockRegistry(); }
  UWorldMeshService &Mesh() { return World->GetMeshService(); }

  BlockEmissionPublication LowerEmission()
  {
    const auto old = Definitions->GetCatalogSnapshot();
    const auto result = Core.SetRuntimeBlockEmission(Source, 6);
    Require(result.Status == BlockEmissionPublicationStatus::Published && result.Id == Source &&
                result.PreviousCatalog == old && result.CurrentCatalog == Definitions->GetCatalogSnapshot() &&
                result.CurrentCatalog != old && SameGeometryCatalog(result.CurrentCatalog, old) &&
                result.PreviousEmission == 14 && result.Emission == 6 && Registry().GetLightEmission(Source) == 6 &&
                Blocks().GetBlock(Emitter) == Source && World->HasPendingBlockEmissionRefresh(),
            "real typed publication installs new authority and the durable retry owner before service");
    return result;
  }

  std::shared_ptr<UTextureBaseStorage> BaseTextures{std::make_shared<UTextureBaseStorage>()};
  std::shared_ptr<UTextureCubeStorage> Textures{std::make_shared<UTextureCubeStorage>(BaseTextures)};
  std::shared_ptr<UBlockDefinitionStorage> Definitions{std::make_shared<UBlockDefinitionStorage>()};
  std::shared_ptr<UBlockMergeRegistry> Merge{std::make_shared<UBlockMergeRegistry>()};
  std::shared_ptr<UWorld> World{std::make_shared<UWorld>(Textures, nullptr)};
  UCore Core;
  std::vector<glm::ivec3> Targets;
  BlockId Source{}, Receiver{};
};

inline void RequireRefusal(const observation::Counts &counts)
{
  Require(counts.attempts > 0 && counts.refusals == counts.attempts && !counts.live && !counts.blocks,
          "the measured ordinary allocation refused at its first attempt with no retained observer blocks");
}

inline void FullRetry(const fs::path &scratch, Json &row)
{
  Scene scene(scratch, LightingMode::Full);
  auto &blocks = scene.Blocks();
  auto &mesh = scene.Mesh();
  auto &cache = mesh.GetCache();
  // Install the real production callback to select PhysicalField with an
  // otherwise idle cache. The retry of a field with no published geometry
  // must not invoke this callback or manufacture a geometry publication.
  auto bindings = std::make_shared<SectionRenderLightBindings>();
  const std::weak_ptr<SectionRenderLightBindings> owner(bindings);
  int prepares{};
  cache.SetPrepareRenderLightFn([owner, &prepares](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                                                    const SectionRenderLightSnapshot &light)
      -> std::shared_ptr<SectionRenderLightBinding>
  {
    ++prepares;
    const auto live = owner.lock();
    return live ? live->PrepareForWorld(epoch, geometry, light) : nullptr;
  });
  mesh.RebuildDirtyChunksWithStats(blocks, scene.Registry(), 16, 16);
  Require(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField &&
              !cache.HasPendingDirty() && !cache.HasDrawableGreedyMesh(Section) && prepares == 0,
          "Full refusal starts with an idle actual PhysicalField cache and no geometry callback");

  const auto oldCatalog = scene.Definitions->GetCatalogSnapshot();
  RelightJobSpec spec;
  spec.min_world_y = 0;
  spec.max_world_y = 31;
  const auto initial = UChunkRelightSnapshot::CaptureSections(blocks, spec, scene.Targets).Compute(scene.Registry());
  Require(initial.inputs_complete && initial.chunks.size() == scene.Targets.size(),
          "the original fixed roof sections have actual complete solver inputs");
  for (const auto &output : initial.chunks)
    Require(InstallComputedLight(blocks, output, true, true), "real cold light is installed");
  Require(blocks.RecordLightCalculation(initial, oldCatalog) == scene.Targets.size(), "real cold certificates are recorded");
  const glm::ivec3 sampleCell = Receivers.front() + glm::ivec3(0, 1, 0);
  const auto oldSample = blocks.SampleSceneLight(sampleCell);
  Require(oldSample.state == SceneLightState::Computed && oldSample.packed == (13 << 4),
          "the exact authored roofed AIR sample starts with computed block13");

  const auto publication = scene.LowerEmission();
  const auto active = publication.CurrentCatalog;
  const auto checkPending = [&]
  {
    Require(scene.World->HasPendingBlockEmissionRefresh() && scene.Definitions->GetCatalogSnapshot() == active &&
                scene.Registry().GetDefinitionsCatalogSnapshot() == active && scene.Registry().GetLightEmission(scene.Source) == 6 &&
                !blocks.HasCompleteLightSamplingCalculation(Section, active) && !blocks.SampleSceneLight(sampleCell).IsReady() &&
                !cache.HasPendingDirty() && prepares == 0,
            "a failed service attempt retains the exact committed catalog, pending owner and stale old field");
  };
  checkPending();

  GeometryWorkObservation work;
  const UGeometryWorkObservationScope observe(work);
  bool drained{}, replacementRefused{};
  observation::Counts drainAllocation, registryAllocation;
  {
    observation::Scope allocation(0);
    drained = scene.World->DrainPendingBlockEmissionRefresh();
    drainAllocation = observation::Snapshot();
  }
  Require(!drained, "allocated production service refuses without clearing its durable owner");
  RequireRefusal(drainAllocation);
  checkPending();
  {
    observation::Scope allocation(0);
    try { scene.World->RefreshBlockRegistry(); }
    catch (const std::bad_alloc &) { replacementRefused = true; }
    registryAllocation = observation::Snapshot();
  }
  Require(replacementRefused, "the ordinary broader registry refresh actually refuses before replacement");
  RequireRefusal(registryAllocation);
  checkPending();

  const auto settled = Settle(*scene.World);
  const auto current = blocks.SampleSceneLight(sampleCell);
  for (const auto coord : scene.Targets)
    Require(blocks.HasCompleteLightSamplingCalculation(coord, active),
            "ordinary retry actually recomputes and records every authored resident section");
  const auto field = blocks.CaptureRenderLightSnapshot(Section);
  Require(field && field->LightCatalog() == active && field->Volume() && current.state == SceneLightState::Computed &&
              current.packed == (5 << 4) && current.field_incarnation == oldSample.field_incarnation &&
              current.field_revision > oldSample.field_revision && !scene.World->HasPendingBlockEmissionRefresh() &&
              !cache.HasPendingDirty() && !cache.HasDrawableGreedyMesh(Section) && prepares == 0,
          "ordinary retry installs new certified block5 and retires only the executable light obligation");
  const auto counts = Counters(work.Snapshot());
  Require(std::all_of(counts.begin(), counts.end(), [](const Json &count) { return count == 0; }),
          "PhysicalField retry did not perform any observed geometry work");
  row = {{"status", "PASS"}, {"packed_before", *oldSample.packed}, {"packed_after", *current.packed},
         {"field_incarnation", current.field_incarnation}, {"revisions", {oldSample.field_revision, current.field_revision}},
         {"resident_certificates", scene.Targets.size()}, {"same_committed_catalog_after_refusals", true},
         {"pending_preserved_after_refusals", true}, {"drain_refusals", drainAllocation.refusals},
         {"registry_refusals", registryAllocation.refusals}, {"geometry_work", counts},
         {"settle", settled}, {"render_prepare_calls", prepares}};
}

inline void FlatSuccessor(const fs::path &scratch, Json &row)
{
  Scene scene(scratch, LightingMode::Flat);
  auto &mesh = scene.Mesh();
  auto &cache = mesh.GetCache();
  mesh.RebuildAll(scene.Blocks(), scene.Registry());
  Settle(*scene.World);
  Require(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::Baked && !cache.HasPendingDirty(),
          "Flat regression starts with an actually quiescent Baked geometry cache");
  std::vector<uint32_t> predecessor;
  for (const auto coord : scene.Targets)
  {
    Require(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) > 0,
            "every fixed Flat section has a real predecessor geometry publication");
    predecessor.push_back(cache.GetPublishCount(coord));
  }

  scene.LowerEmission();
  std::vector<size_t> pendingCounts;
  for (size_t i = 0; i < scene.Targets.size(); i += SceneLightRefresh::DefaultMaxAttempts)
  {
    const auto admitted = std::min(scene.Targets.size(), i + SceneLightRefresh::DefaultMaxAttempts);
    const bool last = admitted == scene.Targets.size();
    Require(scene.World->DrainPendingBlockEmissionRefresh() == last &&
                scene.World->HasPendingBlockEmissionRefresh() == !last && cache.GetDirtyCount() == admitted,
            "Flat admits the bounded resident successor work before retiring the scalar publication owner");
    pendingCounts.push_back(cache.GetDirtyCount());
  }
  for (size_t i = 0; i < scene.Targets.size(); ++i)
    Require(cache.HasDrawableGreedyMesh(scene.Targets[i]) && cache.GetPublishCount(scene.Targets[i]) == predecessor[i],
            "admission retains the drawable predecessors until ordinary mesh publication runs");

  GeometryWorkObservation work;
  const UGeometryWorkObservationScope observe(work);
  const auto settled = Settle(*scene.World);
  std::vector<uint32_t> successor;
  for (size_t i = 0; i < scene.Targets.size(); ++i)
  {
    const auto coord = scene.Targets[i];
    Require(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) > predecessor[i],
            "the ordinary Flat CPU cache builds and publishes each admitted resident successor");
    successor.push_back(cache.GetPublishCount(coord));
  }
  const auto counts = work.Snapshot();
  Require(counts.CpuMeshBuilds >= scene.Targets.size() && counts.GpuGeometryDispatches == 0 && !cache.HasPendingDirty(),
          "Flat fallback retires all dirty work through real ordinary CPU construction");
  row = {{"status", "PASS"}, {"dirty_counts_before_owner_retirement", pendingCounts},
         {"predecessor_publications", predecessor}, {"successor_publications", successor},
         {"geometry_work", Counters(counts)}, {"settle", settled}};
}

inline void Run(const fs::path &root, const fs::path &reportPath, Json &report)
{
  (void)root;
  auto &result = report["block_emission_world_retry"];
  result = {{"status", "FAIL"}, {"scope", "Actual world allocation refusal/retry and bounded Flat dirty fallback. No GL draw."}};
  FullRetry(reportPath.parent_path() / "full-retry-placeholder", result["full"]);
  FlatSuccessor(reportPath.parent_path() / "flat-retry-placeholder", result["flat"]);
  result["status"] = "PASS";
}

} // namespace cutum::block_emission_world_retry_fixture
