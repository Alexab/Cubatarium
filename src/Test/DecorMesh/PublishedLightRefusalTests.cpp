#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

void TestCertifiedGeometrySurvivesInflightLight(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool use_gpu)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int scenario = 0; scenario < 14; ++scenario)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(
        static_cast<uint64_t>(LightingMode::Full));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({14, 8, 14}, kStone);
    GatedPhysicalMesher mesher;
    SectionRenderLightBindings resources;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    cache.SetRepairGuardWorld(&world);
    int preparations = 0;
    bool reject_resource = scenario == 7;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          ++preparations;
          if (reject_resource)
            return {};
          std::shared_ptr<SectionRenderLightBinding> prepared =
              use_gpu ? resources.PrepareForWorld(epoch, geometry, light)
                      : std::make_shared<TestRenderLightBinding>(
                            epoch, geometry, light);
          if (scenario >= 12)
          {
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::PhysicalField);
            cache.GetCaptureStore().SetLightInputsPolicy(
                MeshLightInputs::Baked);
          }
          return scenario == 13 ? nullptr : prepared;
        });
    const auto calculate = [&](bool settle = true)
    {
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto result =
          UChunkRelightSnapshot::CaptureSections(world, spec, {root})
              .Compute(registry);
      Expect(result.inputs_complete && result.chunks.size() == 1,
             "inflight-light fixture computes actual current physical field");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          root, *result.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 result, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "inflight-light fixture installs actual calculation certificate");
      const auto *chunk = world.GetChunkManager().GetChunk(root);
      auto &demand = cache.GetRenderDemandStore();
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      demand.NoteDemand(root, cache.GetChunkMeshRevision(root),
                        chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                        chunk->GetIncarnation());
      if (settle)
        demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                           chunk->GetLightFieldRevision(),
                                           chunk->GetBlockIdRevision());
    };
    cache.MarkDirtyPriority(root);
    calculate();
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto old_light =
        world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
    Expect(
        ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                root, revision)
                .has_value() &&
            cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0)
                    .Scheduled == 1 &&
            mesher.WaitEntered() && mesher.captured_physical && old_light != 0,
        "actual worker pauses after building light-free geometry while current "
        "field exists");
    if (scenario == 1)
    {
      mesher.Release();
      Expect(
          cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
          "completed result remains queued before independent field changes");
    }
    if (scenario == 9)
      for (int x = -16; x < 32; ++x)
        for (int z = -16; z < 32; ++z)
          world.SetBlock({x, 63, z}, kStone);
    else
      world.SetBlock({16, 8, 16}, kFire);
    if (scenario == 3)
      world.SetBlock({13, 8, 14}, kStone);
    if (scenario == 6)
      world.SetBlock({16, 8, 14}, kStone);
    if (scenario != 2)
      calculate(scenario != 10);
    if (scenario == 4)
      cache.GetCaptureStore().BumpWorldEpoch();
    if (scenario == 5)
      cache.CancelAsyncMeshWork();
    if (scenario == 11)
    {
      cache.GetCaptureStore().SetLightInputsPolicy(
          MeshLightInputs::PhysicalField);
      cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    }
    if (scenario == 8)
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      cache.MarkDirtyPriority(
          root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    mesher.Release();
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) &&
               !mesher.timed_out,
           "actual worker resumes and returns the original immutable geometry");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (scenario >= 11)
    {
      Expect(cache.GetPublishCount(root) == 0 && mesher.builds == 1 &&
                 preparations == (scenario >= 12 ? 1 : 0) &&
                 cache.GetChunkMeshRevision(root) == revision,
             "policy generation change before apply or during preparation "
             "rejects original geometry");
      if (scenario == 11)
        Expect(!cache.HasInflightMeshBuild(root) &&
                   cache.IsChunkMeshDirty(root) &&
                   cache.GetGeometryAwaitingLightCount() == 0,
               "policy transition retires obsolete executable owner and "
               "requeues exact target");
      continue;
    }
    if (scenario == 3 || scenario == 4 || scenario == 5 || scenario == 6)
    {
      Expect(cache.GetPublishCount(root) == 0 && preparations == 0 &&
                 mesher.builds == 1,
             "edited cancelled or wrong-epoch geometry cannot use fresh field "
             "as publication proof");
      if (scenario == 3 || scenario == 6)
      {
        Expect(cache.IsChunkMeshDirty(root),
               "inflight geometry mutation preserves an actual rebuild "
               "obligation");
        const auto next_revision = cache.GetChunkMeshRevision(root);
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, next_revision)
                       .has_value() &&
                   cache.RebuildDirtyChunksWithStats(world, registry, 0, 1,
                                                     false, 0)
                           .Scheduled == 1 &&
                   cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "changed geometry is captured and computed by a replacement "
               "worker");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
        const auto replacement = cache.GetPublishedRenderLightBinding(root);
        Expect(mesher.builds == 2 && cache.GetPublishCount(root) == 1 &&
                   replacement &&
                   replacement->GeometryInputs().Matches(
                       world.CaptureGeometryRenderInputs(
                           root, registry.GetDefinitionsCatalogSnapshot())),
               "replacement publishes actual edited geometry rather than the "
               "discarded predecessor");
      }
      continue;
    }
    if (scenario == 2 || scenario == 7 || scenario == 10)
    {
      Expect(cache.GetGeometryAwaitingLightCount() == 1 &&
                 cache.HasInflightMeshBuild(root) &&
                 cache.GetPublishCount(root) == 0 && mesher.builds == 1,
             "certified captured geometry survives later unready field or "
             "resource pressure");
      if (scenario == 2)
      {
        Expect(preparations == 0, "unready current field cannot prepare an "
                                  "obsolete captured resource");
        calculate();
      }
      if (scenario == 10)
      {
        Expect(preparations == 0,
               "calculated field without current demand settlement retains "
               "geometry without resource preparation");
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        cache.GetRenderDemandStore().NoteLightCalculationSettled(
            root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      }
      reject_resource = false;
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
    }
    const auto current = world.CaptureRenderLightSnapshot(root);
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    if (cache.GetPublishCount(root) != 1)
      std::cerr << "inflight-light scenario=" << scenario << " gpu=" << use_gpu
                << '\n';
    Expect(current && binding && mesher.builds == 1 &&
               cache.GetPublishCount(root) == 1 &&
               cache.GetChunkMeshRevision(root) == revision &&
               binding->Matches(cache.GetCaptureStore().WorldEpoch(),
                                binding->GeometryInputs(), *current) &&
               cache.GetMeshedLightRevision(root) ==
                   world.GetChunkManager()
                       .GetChunk(root)
                       ->GetLightFieldRevision() &&
               ChunkMeshCaptureAdmissionTestAccess::PublishedOriginalLight(
                   cache, root) == 0,
           "inflight light-only changes publish original geometry once with "
           "current physical field");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    if (use_gpu)
      ProbeCertifiedBinding(resources, binding);
#endif
    for (int tick = 0; tick < 8; ++tick)
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
    Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
               !cache.HasPendingDirty(),
           "late-paired inflight geometry cannot acquire historical-light "
           "remesh debt");
  }
}

size_t TestPublishedLightRefreshLifecycle(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    std::optional<PublishedLightRefusalProbe> probe)
{
  using namespace cutum;
  if (!probe)
    TestNeighborBoundaryGeometryInputs(registry, definitions);
  const glm::ivec3 root(0);
  for (bool asynchronous : {false, true})
    for (int lifecycle = 0; lifecycle < (probe ? 1 : 19); ++lifecycle)
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(
          static_cast<uint64_t>(LightingMode::Full));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.SetBlock({14, 8, 14}, kStone);
      if (lifecycle == 18)
        world.SetBlock({8, 0, 31}, kStone);
      CountingPhysicalMesher mesher;
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = asynchronous;
      settings.FrustumCulling = false;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      cache.SetRepairGuardWorld(&world);
      cache.SetPrepareRenderLightFn(
          [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
             const SectionRenderLightSnapshot &light)
              -> std::shared_ptr<SectionRenderLightBinding>
          {
            auto binding = std::make_shared<TestRenderLightBinding>(
                epoch, geometry, light);
            binding->refreshable = true;
            return binding;
          });
      const auto calculate = [&]()
      {
        RelightJobSpec spec;
        spec.min_world_y = world.GetVerticalProfile().MinY;
        spec.max_world_y = world.GetVerticalProfile().MaxY;
        const auto field =
            UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                .Compute(registry);
        Expect(field.inputs_complete && field.chunks.size() == 1,
               "field-refresh fixture computes actual complete physical "
               "transport");
        world.GetChunkManager().ReplaceComputedSectionLightVolume(
            root, *field.chunks[0].padded_light, true, true);
        Expect(world.RecordLightCalculation(
                   field, registry.GetDefinitionsCatalogSnapshot()) == 1,
               "field-refresh fixture installs actual calculation certificate");
      };
      const auto build = [&]()
      {
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        auto &demand = cache.GetRenderDemandStore();
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        const auto revision = cache.GetChunkMeshRevision(root);
        demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0,
                          1.0, epoch, chunk->GetIncarnation());
        demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                           chunk->GetLightFieldRevision(),
                                           chunk->GetBlockIdRevision());
        if (asynchronous)
          Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                     cache, world, root, revision)
                     .has_value(),
                 "field-refresh fixture captures actual async geometry");
        const auto tick =
            cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(asynchronous
                   ? tick.Scheduled == 1 &&
                         cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5))
                   : tick.SyncRebuilt == 1,
               "field-refresh fixture builds actual geometry");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      };
      calculate();
      cache.MarkDirtyPriority(root);
      build();
      auto binding = std::dynamic_pointer_cast<TestRenderLightBinding>(
          cache.GetPublishedRenderLightBinding(root));
      const auto published = cache.GetPublishCount(root);
      const auto geometry_revision = cache.GetChunkMeshRevision(root);
      const auto old_light = cache.GetMeshedLightRevision(root);
      Expect(binding && published == 1 && mesher.builds == 1,
             "field-refresh fixture starts with one actual published geometry "
             "artifact");
      for (int hint = 0; hint < 4; ++hint)
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityWorldCoreRepair);
      Expect(!cache.HasInflightMeshBuild(root) && !cache.HasPendingDirty() &&
                 cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetPublishedLightRefreshCount() == 0 &&
                 mesher.builds == 1 && cache.GetPublishCount(root) == published,
             "current physical publication does not acquire a new work owner "
             "for repair hints");
      world.SetBlock(lifecycle == 18   ? glm::ivec3(8, 8, 18)
                     : lifecycle == 17 ? glm::ivec3(18, 8, 18)
                                       : glm::ivec3(16, 8, 16),
                     lifecycle == 17 ? kStone : kFire);
      if (probe && probe->admission)
      {
        ChunkMeshCaptureAdmissionTestAccess::SeedPublishedLightRepair(cache, root);
        bool accepted = false;
        observation::Counts counts;
        {
          const observation::Scope allocation(probe->cutoff);
          accepted = cache.RequestPublishedLightRefresh(world, registry, root);
          counts = observation::Snapshot();
        }
        const bool refused = probe->cutoff != SIZE_MAX;
        Expect(accepted != refused && (counts.refusals > 0) == refused,
               "published light admission reports complete registration");
        if (refused)
        {
          Expect(cache.IsChunkMeshDirty(root) && cache.GetDirtyCount() == 1 &&
                     !cache.IsPublishedLightRefreshPending(root),
                 "failed field admission preserves the prior Dirty owner");
          Expect(cache.RequestPublishedLightRefresh(world, registry, root),
                 "field admission can retry with capacity");
        }
        Expect(!cache.IsChunkMeshDirty(root) && cache.GetPublishedLightRefreshPendingCount() == 1,
               "one field request takes ownership after successful registration");
        calculate();
        cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        Expect(!cache.HasPendingDirty() && cache.GetPublishedLightRefreshCount() == 1 &&
                   cache.GetPublishCount(root) == published,
               "one field request refreshes the published artifact without rebuilding");
        if (!refused)
          std::cout << "published_light_admission attempts=" << counts.attempts
                    << " requested_peak=" << counts.peak << " live_after=" << counts.live << '\n';
        return counts.attempts;
      }
      cache.MarkDirtyPriority(
          root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      Expect(cache.IsPublishedLightRefreshPending(root) &&
                 cache.HasPendingDirty() && !cache.IsChunkMeshDirty(root) &&
                 mesher.builds == 1 &&
                 cache.GetMeshedLightRevision(root) == old_light,
             "unready field update owns work without capturing or rebuilding "
             "geometry");
      calculate();
      if (probe && probe->notification != PublishedLightNotification::None)
      {
        const auto current_light = cache.GetMeshedLightRevision(root);
        const auto new_light = world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
        Expect(current_light == old_light && new_light != old_light,
               "notification fixture has a distinct ready light field");
        int refreshes = 0;
        binding->on_refresh = [&]() { ++refreshes; };
        int attempts = 0;
        int delivered = 0;
        uint64_t delivered_light = 0;
        size_t refusals = 0;
        bool refuse = true;
        cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 coord)
        {
          Expect(coord == root && cache.GetPublishCount(root) == published &&
                     cache.GetMeshedLightRevision(root) != old_light,
                 "notification receives the installed field without publishing geometry");
          ++attempts;
          if (refuse)
          {
            const observation::Scope allocation(0);
            try
            {
              ::operator delete(::operator new(67));
            }
            catch (const std::bad_alloc &)
            {
              refusals += observation::Snapshot().refusals;
              throw;
            }
          }
          ++delivered;
          delivered_light = cache.GetMeshedLightRevision(root);
        });
        bool threw = false;
        try
        {
          for (int tick = 0; tick < 4; ++tick)
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        Expect(cache.GetPublishedLightRefreshCount() == 1 &&
                   cache.GetMeshedLightRevision(root) == new_light &&
                   cache.GetPublishedRenderLightBinding(root) == binding &&
                   cache.GetPublishCount(root) == published && mesher.builds == 1 &&
                   refreshes == 1 && delivered == 0 && !cache.IsChunkMeshDirty(root),
               "notification refusal preserves installed field and geometry");
        refuse = false;
        if (probe->baseline)
        {
          Expect(threw && attempts == 1 && refusals == 1 &&
                     !cache.IsPublishedLightRefreshPending(root),
                 "original field publication abandons the failed notification");
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          Expect(delivered == 0, "original drain has no notification to retry");
          std::cout << "published_light_notification_original threw=1 delivered=0 installed=1\n";
          return refusals;
        }
        Expect(!threw && attempts == 4 && refusals == 4 &&
                   cache.GetPublishedLightRefreshPendingCount() == 1,
               "one pending notification survives each refusal without rewriting the field");
        uint64_t expected_light = new_light;
        const bool evict = probe->notification == PublishedLightNotification::Evict;
        const bool supersede = probe->notification == PublishedLightNotification::Supersede;
        if (evict)
          cache.RemoveChunk(root);
        if (supersede)
        {
          world.SetBlock({16, 8, 16}, 0);
          calculate();
          expected_light = world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
          Expect(expected_light != new_light &&
                     cache.RequestPublishedLightRefresh(world, registry, root),
                 "a newer field coalesces into the same publication's ticket");
        }
        for (int tick = 0; tick < 3; ++tick)
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        Expect(!cache.HasPendingDirty() && mesher.builds == 1 &&
                   cache.GetPublishedLightRefreshCount() == (supersede ? 2u : 1u) &&
                   refreshes == (supersede ? 2 : 1) &&
                   delivered == (evict ? 0 : 1) &&
                   (evict || (delivered_light == expected_light &&
                              cache.GetPublishCount(root) == published &&
                              cache.GetPublishedRenderLightBinding(root) == binding)),
               "ordinary drain delivers the current field once or retires the evicted notice");
        binding->on_refresh = {};
        std::cout << "published_light_notification mode=" << int(probe->notification)
                  << " refusals=" << refusals << " refreshes=" << refreshes
                  << " delivered=" << delivered << " builds=" << mesher.builds << '\n';
        return refusals;
      }
      if (probe && probe->retirement != PublishedLightRetirement::None)
      {
        const auto mode = probe->retirement;
        const auto retire = [&]()
        {
          switch (mode)
          {
          case PublishedLightRetirement::CancelAll:
          case PublishedLightRetirement::FromRefreshCallback:
            cache.CancelAsyncInFlightKeepDirty();
            break;
          case PublishedLightRetirement::OutsideLease:
            cache.CancelAsyncInFlightKeepDirty({2, 0, 0}, 1);
            break;
          case PublishedLightRetirement::RemoveBinding:
            cache.SetPrepareRenderLightFn({});
            break;
          case PublishedLightRetirement::FlatSettings:
            settings.Lighting = LightingMode::Flat;
            cache.SetRenderSettings(settings);
            break;
          case PublishedLightRetirement::None:
            break;
          }
        };
        if (mode == PublishedLightRetirement::OutsideLease)
        {
          observation::Counts inside;
          {
            const observation::Scope allocation(0);
            cache.CancelAsyncInFlightKeepDirty(root, 0);
            inside = observation::Snapshot();
          }
          Expect(inside.attempts == 0 && cache.IsPublishedLightRefreshPending(root),
                 "keep-dirty cancellation does not touch the protected refresh");
        }
        bool threw = false;
        observation::Counts counts;
        std::optional<observation::Scope> allocation;
        if (mode == PublishedLightRetirement::FromRefreshCallback)
          binding->on_refresh = [&]()
          {
            allocation.emplace(probe->cutoff);
            retire();
          };
        else
          allocation.emplace(probe->cutoff);
        try
        {
          if (mode == PublishedLightRetirement::FromRefreshCallback)
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          else
            retire();
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        counts = observation::Snapshot();
        Expect(allocation.has_value(), "the retirement control reached its allocation window");
        allocation.reset();
        binding->on_refresh = {};
        if (probe->baseline)
        {
          Expect(threw && counts.refusals > 0 && !cache.IsPublishedLightRefreshPending(root) &&
                     !cache.HasPendingStaleLightRemesh(root) && !cache.IsChunkMeshDirty(root),
                 "original cancellation drops the refresh before its successor allocation");
          std::cout << "published_light_cancel_original refresh_lost=1 stale_debt_missing=1\n";
          return counts.attempts;
        }
        const bool refused = probe->cutoff != SIZE_MAX;
        Expect(!threw && (counts.refusals > 0) == refused &&
                   cache.GetPublishedLightRefreshCount() == 0 &&
                   cache.GetMeshedLightRevision(root) == old_light && cache.GetPublishCount(root) == published,
               "retirement does not publish the old queued field");
        if (refused)
        {
          Expect(cache.IsPublishedLightRefreshPending(root) &&
                     !cache.HasPendingStaleLightRemesh(root) &&
                     !cache.RequestPublishedLightRefresh(world, registry, root) &&
                     cache.GetPublishedLightRefreshPendingCount() == 1,
                 "a refused retirement keeps its one request and cannot be replaced by a fresh hint");
          if (probe->evict)
          {
            cache.RemoveChunk(root);
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
            Expect(!cache.HasPendingDirty() && !cache.HasPendingStaleLightRemesh(root),
                   "eviction retires the deferred handoff without recreating work");
            return counts.attempts;
          }
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        Expect(!cache.IsPublishedLightRefreshPending(root) && cache.HasPendingStaleLightRemesh(root) &&
                   cache.GetStaleLightRemeshBacklogN() == 1 && cache.GetPublishedLightRefreshCount() == 0,
               "normal drain transfers precisely one repair without republishing a cancelled field");
        cache.RemoveChunk(root);
        Expect(!cache.HasPendingStaleLightRemesh(root), "eviction also retires the admitted repair");
        if (!refused)
          std::cout << "published_light_cancel mode=" << static_cast<int>(mode)
                    << " attempts=" << counts.attempts << " requested_peak=" << counts.peak << '\n';
        return counts.attempts;
      }
      if (probe)
      {
        const auto change_geometry = [&]() { world.SetBlock({13, 8, 14}, kStone); };
        std::optional<observation::Scope> allocation;
        if (probe->after_refresh)
        {
          binding->on_refresh = [&]()
          {
            if (allocation)
              return;
            change_geometry();
            allocation.emplace(probe->cutoff);
          };
        }
        else
        {
          change_geometry();
          allocation.emplace(probe->cutoff);
        }
        bool threw = false;
        try
        {
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          if (probe->cutoff == 0 && !probe->baseline)
            for (int attempt = 0; attempt < 3; ++attempt)
              cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        catch (const std::bad_alloc &)
        {
          threw = true;
        }
        const auto counts = observation::Snapshot();
        Expect(allocation.has_value(), "fixture reached the stale light-to-mesh transfer");
        allocation.reset();
        binding->on_refresh = {};
        if (probe->baseline)
        {
          Expect(threw && counts.refusals > 0 && !cache.IsPublishedLightRefreshPending(root) &&
                     !cache.IsChunkMeshDirty(root) && cache.GetPublishCount(root) == published,
                 "original stale field drain loses the rebuild on the first allocation refusal");
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
          Expect(!cache.HasPendingDirty(), "a regular drain cannot recover the lost rebuild");
          std::cout << "published_light_original transfer_refusal=1 rebuild_lost=1\n";
          return counts.attempts;
        }
        const bool refused = probe->cutoff != SIZE_MAX;
        Expect(!threw && (counts.refusals > 0) == refused &&
                   cache.GetPublishCount(root) == published && mesher.builds == 1 &&
                   cache.GetMeshedLightRevision(root) == old_light,
               "stale field transfer preserves the current geometry and light metadata");
        if (refused)
        {
          Expect(cache.IsPublishedLightRefreshPending(root) && !cache.IsChunkMeshDirty(root) &&
                     cache.GetChunkMeshRevision(root) == geometry_revision &&
                     cache.GetPublishedLightRefreshPendingCount() == 1,
                 "refusal retains exactly one original refresh request before Dirty admission");
          if (probe->evict)
          {
            cache.RemoveChunk(root);
            cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
            Expect(!cache.HasPendingDirty() && cache.GetGreedyCacheSize() == 0,
                   "eviction retires a refused refresh before it can enqueue anything");
            return counts.attempts;
          }
          cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
        }
        Expect(!cache.IsPublishedLightRefreshPending(root) && cache.IsChunkMeshDirty(root) &&
                   cache.GetDirtyCount() == 1 && cache.GetChunkMeshRevision(root) == geometry_revision + 1,
               "ordinary drain hands the refresh to exactly one geometry rebuild");
        calculate();
        build();
        Expect(mesher.builds == 2 && cache.GetPublishCount(root) == published + 1 &&
                   !cache.HasPendingDirty() && cache.IsPublishedMeshCurrentForInputs(root, world),
               "normal scheduling publishes the updated geometry once");
        if (!refused)
          std::cout << "published_light_refusal after_refresh=" << probe->after_refresh
                    << " attempts=" << counts.attempts << " requested_peak=" << counts.peak << '\n';
        return counts.attempts;
      }
      if (lifecycle == 17)
        Expect(
            world.GetChunkManager().GetChunk(root)->GetLightFieldRevision() ==
                old_light,
            "proof-only refresh establishes calculation without changing field "
            "bytes or revision");
      switch (lifecycle)
      {
      case 1:
        cache.RemoveChunk(root);
        break;
      case 2:
        cache.RemoveColumn(root, 0, 0);
        break;
      case 3:
        cache.GetCaptureStore().BumpWorldEpoch();
        break;
      case 4:
        world.SetBlock({13, 8, 14}, kStone);
        cache.MarkDirtyPriority(root);
        break;
      case 5:
        world.GetChunkManager().RemoveChunk(root);
        world.SetBlock({14, 8, 14}, kStone);
        break;
      case 6:
        cache.CancelAsyncMeshWork();
        break;
      case 7:
        cache.CancelAsyncInFlightKeepDirty();
        break;
      case 8:
        cache.CancelInFlightOutsideHorizontalRadius({100, 0, 100}, 1);
        break;
      case 9:
        cache.SetPrepareRenderLightFn({});
        break;
      case 10:
        settings.Lighting = LightingMode::Flat;
        cache.SetRenderSettings(settings);
        break;
      case 11:
        binding->reject_refresh = true;
        for (int tick = 0; tick < 8; ++tick)
        {
          cache.MarkDirtyPriority(
              root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
          cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
          Expect(cache.GetPublishedLightRefreshPendingCount() == 1 &&
                     cache.GetMeshedLightRevision(root) == old_light &&
                     mesher.builds == 1 &&
                     cache.GetPublishCount(root) == published &&
                     !cache.IsChunkMeshDirty(root),
                 "unavailable field resource retains one fair retry without "
                 "remeshing");
          Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
                 "retained predecessor cannot certify an unavailable "
                 "replacement field");
        }
        binding->reject_refresh = false;
        break;
      case 12:
        binding->on_refresh = [&]() { cache.CancelAsyncMeshWork(); };
        break;
      case 13:
        binding->on_refresh = [&]() { world.SetBlock({13, 8, 14}, kStone); };
        break;
      case 14:
        binding->on_refresh = [&]()
        {
          cache.RemoveChunk(root);
          world.GetChunkManager().RemoveChunk(root);
          world.SetBlock({14, 8, 14}, kStone);
        };
        break;
      case 15:
        binding->on_refresh = [&]() { binding->live = false; };
        break;
      case 16:
        binding->on_refresh = [&]()
        {
          cache.CancelAsyncMeshWork();
          Expect(cache.RequestPublishedLightRefresh(world, registry, root),
                 "cancelled field callback can admit a new request for the "
                 "same publication");
        };
        break;
      default:
        break;
      }
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      if (lifecycle == 16)
      {
        Expect(
            cache.GetPublishedLightRefreshPendingCount() == 1 &&
                cache.GetPublishedLightRefreshCount() == 0 &&
                cache.GetMeshedLightRevision(root) == old_light,
            "cancelled stack owner cannot consume a replacement field request");
        binding->on_refresh = {};
        cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      }
      const bool updated = lifecycle == 0 || lifecycle == 11 ||
                           lifecycle == 16 || lifecycle == 17 ||
                           lifecycle == 18;
      if (cache.GetPublishedLightRefreshCount() != uint64_t(updated))
        std::cerr << "field-refresh lifecycle=" << lifecycle
                  << " async=" << asynchronous << '\n';
      Expect(cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetPublishedLightRefreshCount() == uint64_t(updated) &&
                 mesher.builds == 1,
             "field-refresh cancellation source identity and callback "
             "lifecycle are respected");
      if (lifecycle == 13 || lifecycle == 15)
        Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
               "changed geometry or dead binding cannot certify a physical "
               "publication after field refresh");
      if (lifecycle == 1 || lifecycle == 2 || lifecycle == 14)
      {
        Expect(cache.GetGreedyCacheSize() == 0 &&
                   cache.GetPublishCount(root) == 0,
               "eviction cannot republish a cancelled physical field");
        continue;
      }
      Expect(cache.GetPublishCount(root) == published,
             "field refresh never changes the geometry publication count");
      if (updated)
      {
        if (lifecycle == 0)
          Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
                 "light-only refresh leaves physical publication current "
                 "without rebuilding legacy baked-light stamps");
        const auto current = world.CaptureRenderLightSnapshot(root);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        Expect(
            current && binding == cache.GetPublishedRenderLightBinding(root) &&
                binding->Matches(cache.GetCaptureStore().WorldEpoch(),
                                 binding->GeometryInputs(), *current) &&
                cache.GetMeshedLightRevision(root) ==
                    chunk->GetLightFieldRevision() &&
                cache.GetChunkMeshRevision(root) == geometry_revision &&
                cache.GetRenderDemandStore().Find(root)->published_light_rev ==
                    chunk->GetLightFieldRevision(),
            "field refresh updates compatible resource and demand while "
            "preserving geometry identity");
      }
      else
        Expect(cache.GetMeshedLightRevision(root) == old_light,
               "cancelled or superseded field work cannot advance published "
               "light metadata");
      if (lifecycle == 4 || lifecycle == 5 || lifecycle == 13)
      {
        binding->on_refresh = {};
        Expect(cache.IsChunkMeshDirty(root),
               "actual geometry edit keeps a rebuild obligation");
        calculate();
        build();
        Expect(mesher.builds == 2 &&
                   cache.GetPublishCount(root) == published + 1,
               "actual changed geometry rebuilds and publishes after field "
               "work retires");
      }
    }
  return 0;
}

void TestPublishedLightRefreshFairness(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    bool allocation_refused)
{
  using namespace cutum;
  for (bool cancel_batch : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetRepairGuardWorld(&world);
    cache.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          auto binding =
              std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
          binding->refreshable = true;
          return binding;
        });
    const auto calculate = [&](glm::ivec3 coord)
    {
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field =
          UChunkRelightSnapshot::CaptureSections(world, spec, {coord})
              .Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "field fairness fixture computes actual complete field");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "field fairness fixture installs actual calculation proof");
    };
    std::array<glm::ivec3, 9> coords;
    for (size_t n = 0; n < coords.size(); ++n)
    {
      coords[n] = {static_cast<int>(n) * 4, 0, 0};
      world.SetBlock(coords[n] * CHUNK_SIZE + glm::ivec3(14, 8, 14), kStone);
      calculate(coords[n]);
      cache.MarkDirtyPriority(coords[n]);
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
      Expect(cache.GetPublishCount(coords[n]) == 1,
             "field fairness fixture publishes actual synchronous geometry");
    }
    for (const auto coord : coords)
    {
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(16, 8, 16), kFire);
      for (int duplicate = 0; duplicate < 8; ++duplicate)
        cache.MarkDirtyPriority(
            coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);
    }
    Expect(cache.GetPublishedLightRefreshPendingCount() == coords.size() &&
               cache.GetPublishedLightRefreshPendingCount() <=
                   cache.GetGreedyCacheSize() &&
               mesher.builds == coords.size(),
           "field queue deduplicates requests and stays bounded by resident "
           "published artifacts");
    const auto target = coords.back();
    const auto before = cache.GetMeshedLightRevision(target);
    calculate(target);
    auto binding = std::dynamic_pointer_cast<TestRenderLightBinding>(
        cache.GetPublishedRenderLightBinding(target));
    if (cancel_batch)
      binding->on_refresh = [&]() { cache.CancelAsyncMeshWork(); };
    if (allocation_refused)
    {
      observation::Counts counts;
      {
        const observation::Scope allocation(0);
        for (int round = 0; round < 2; ++round)
          cache.ConsumeGpuApplyBacklog(world, registry, 4, 0, 0);
        counts = observation::Snapshot();
      }
      Expect(cache.GetPublishedLightRefreshPendingCount() == coords.size() &&
                 cache.GetPublishedLightRefreshCount() == 0 && counts.peak == 0,
             "every ticket survives two bounded passes without allocation backing");
      cache.ConsumeGpuApplyBacklog(world, registry, 1, 0, 0);
      std::cout << "published_light_fairness cancel=" << cancel_batch
                << " validation_refusals=" << counts.refusals << " requested_peak=" << counts.peak
                << " ready_peer_first=1\n";
    }
    else
    {
      for (int round = 0; round < 3; ++round)
        cache.ConsumeGpuApplyBacklog(world, registry, 4, 0, 0);
    }
    Expect(mesher.builds == coords.size() && cache.GetPublishCount(target) == 1,
           "field queue pressure never schedules geometry work");
    if (cancel_batch)
      Expect(cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetPublishedLightRefreshCount() == 0 &&
                 cache.GetMeshedLightRevision(target) == before,
             "callback cancellation clears a multi-entry batch without "
             "consuming cancelled work");
    else
    {
      Expect(cache.GetPublishedLightRefreshCount() == 1 &&
                 cache.GetPublishedLightRefreshPendingCount() ==
                     coords.size() - 1 &&
                 cache.GetMeshedLightRevision(target) > before,
             "ready field behind eight unready peers publishes within three "
             "bounded rounds");
      for (size_t n = 0; n + 1 < coords.size(); ++n)
        cache.RemoveColumn(coords[n], 0, 0);
      Expect(cache.GetPublishedLightRefreshPendingCount() == 0 &&
                 cache.GetGreedyCacheSize() == 1,
             "column eviction releases every corresponding field queue ticket");
    }
  }
}

void TestGeometryWaitsForPhysicalLight(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool use_gpu,
    bool synchronous, bool deferred,
    bool extract_batches, bool delivery_refusal_only)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int lifecycle = delivery_refusal_only ? 16 : 0;
       lifecycle < (delivery_refusal_only ? 19 : 16); ++lifecycle)
  {
    const bool delivery_refusal = lifecycle >= 16;
    const bool evict_during_binding = lifecycle == 18;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(
        static_cast<uint64_t>(LightingMode::Full));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({4, 4, 4}, kStone);
    auto *chunk = world.GetChunkManager().GetChunk(root);
    SectionRenderLightBindings resources;
    CountingPhysicalMesher mesher;
    mesher.deferred = deferred;
    mesher.extract_batches = extract_batches;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = !synchronous;
    if (deferred)
      settings.GpuPackedMeshing = false;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    if (use_gpu)
      Expect(resources.BeginWorld(
                 cache.GetCaptureStore().WorldEpoch(),
                 world
                     .CaptureGeometryRenderInputs(
                         root, registry.GetDefinitionsCatalogSnapshot())
                     .world_geometry_identity,
                 4, 4u * SectionLightVolume::CellCount, 4),
             "awaiting-field GPU owner initializes");
    bool refuse = delivery_refusal && !evict_during_binding;
    std::optional<observation::Scope> refusal;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (refuse)
          {
            if (!refusal)
              refusal.emplace(0);
            return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
          }
          if (evict_during_binding)
            cache.RemoveChunk(root);
          if (use_gpu)
            return resources.Prepare(epoch, geometry, light);
          return std::make_shared<TestRenderLightBinding>(epoch, geometry,
                                                          light);
        });
    cache.MarkDirtyPriority(root);
    const auto geom = cache.GetChunkMeshRevision(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(root, geom, chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                      chunk->GetIncarnation());
    Expect(
        ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                root, geom)
            .has_value(),
        "awaiting-field fixture captures actual geometry before calculation");
    const auto initial =
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(synchronous
               ? initial.SyncRebuilt == 1
               : initial.Scheduled == 1 &&
                     cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "actual builder computes geometry before the physical field");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(mesher.builds == 1 && cache.HasInflightMeshBuild(root) &&
               !cache.IsChunkMeshDirty(root) &&
               !cache.HasDrawableGreedyMesh(root) &&
               cache.GetGeometryAwaitingLightCount() == 1 &&
               cache.GetGeometryAwaitingLightBytes() > 0,
           "completed geometry keeps one owner while awaiting physical light");
    for (int tick = 0; tick < 8; ++tick)
    {
      if (synchronous && tick == 1)
        cache.SetRenderSettings(settings);
      if (tick == 2)
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
      if (tick == 4)
        cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      if (tick == 6)
        cache.DrainAsyncMeshResults(world, registry, 8);
      const auto next =
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(next.Scheduled == 0 && mesher.builds == 1 &&
                 cache.GetChunkMeshRevision(root) == geom &&
                 cache.HasPendingDirty(),
             "waiting for field cannot resubmit geometry or lose durable work");
    }
    switch (lifecycle)
    {
    case 1:
      world.SetBlock({5, 4, 4}, kStone);
      cache.MarkDirtyPriority(root);
      break;
    case 2:
      cache.RemoveChunk(root);
      break;
    case 3:
      cache.RemoveColumn(root, 0, 0);
      break;
    case 4:
      cache.GetCaptureStore().BumpWorldEpoch();
      break;
    case 5:
      cache.CancelAsyncMeshWork();
      break;
    case 6:
      cache.CancelAsyncInFlightKeepDirty();
      break;
    case 7:
      cache.CancelInFlightOutsideHorizontalRadius({100, 0, 100}, 1);
      break;
    case 8:
      cache.SetPrepareRenderLightFn({});
      break;
    case 9:
      cache.MarkAllDirty();
      break;
    case 10:
      world.SetBlock({5, 4, 4}, kStone);
      break;
    case 11:
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      break;
    case 12:
      settings.AsyncMeshing = synchronous;
      cache.SetRenderSettings(settings);
      break;
    case 13:
      world.GetChunkManager().RemoveChunk(root);
      break;
    case 14:
    {
      const auto previous_incarnation = chunk->GetIncarnation();
      world.GetChunkManager().RemoveChunk(root);
      world.SetBlock({4, 4, 4}, kStone);
      chunk = world.GetChunkManager().GetChunk(root);
      Expect(chunk->GetIncarnation() != previous_incarnation,
             "same-coordinate reload has a distinct geometry incarnation");
      break;
    }
    default:
      break;
    }
    if (lifecycle == 15)
    {
      cache.GetCaptureStore().SetLightInputsPolicy(
          MeshLightInputs::PhysicalField);
      cache.GetCaptureStore().SetLightInputsPolicy(MeshLightInputs::Baked);
    }
    if (lifecycle == 11 || lifecycle == 12)
    {
      Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
                 cache.GetGeometryAwaitingLightBytes() == 0 &&
                 cache.IsChunkMeshDirty(root) &&
                 cache.GetPublishCount(root) == 0,
             "render policy change releases pending owner and preserves retry");
      continue;
    }
    if (lifecycle == 13)
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      Expect(
          cache.GetGeometryAwaitingLightCount() == 0 &&
              cache.GetGeometryAwaitingLightBytes() == 0 &&
              cache.GetPublishCount(root) == 0,
          "world eviction retires pending geometry without cache notification");
      continue;
    }
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field =
        UChunkRelightSnapshot::CaptureSections(world, spec, {root})
            .Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "awaiting-field fixture computes real physical output");
    chunk->ReplaceComputedLightVolume(*field.chunks[0].padded_light, true,
                                      true);
    Expect(world.RecordLightCalculation(
               field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "awaiting-field fixture installs actual calculation proof");
    demand.NoteDemand(root, geom, chunk->GetLightFieldRevision(), 0, 2.0, epoch,
                      chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(root, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(),
                                       chunk->GetBlockIdRevision());
    const GreedyMeshVertex *original = nullptr;
    if (delivery_refusal)
    {
      original = ChunkMeshCaptureAdmissionTestAccess::AwaitingLightVertices(cache, root);
      const auto original_credit = UPipelineAdmission::Get().ResultPendingBytes();
      const auto charge = cache.GetGeometryAwaitingLightBytes();
      if (evict_during_binding)
      {
        ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry);
        Expect(cache.GetPublishCount(root) == 0 && !cache.HasInflightMeshBuild(root) &&
                   cache.GetGeometryAwaitingLightCount() == 0 &&
                   cache.GetGeometryAwaitingLightBytes() == 0 &&
                   UPipelineAdmission::Get().ResultPendingBytes() < original_credit,
               "binding callback eviction retires the CPU node without publishing it");
        std::cout << "ready_field_cpu_reentrant_eviction retired=1\n";
        continue;
      }
      bool retained = true;
      bool threw = false;
      try
      {
        for (int attempt = 0; attempt < 4; ++attempt)
        {
          ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry);
          retained &= cache.GetGeometryAwaitingLightBytes() == charge &&
              UPipelineAdmission::Get().ResultPendingBytes() == original_credit &&
              ChunkMeshCaptureAdmissionTestAccess::AwaitingLightVertices(cache, root) == original;
        }
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      const auto refusals = refusal ? observation::Snapshot().refusals : 0;
      refusal.reset();
      Expect(!threw && original && retained && refusals >= 4 &&
                 cache.GetPublishCount(root) == 0 && mesher.builds == 1,
             "current CPU field handoff must retain geometry through persistent allocation refusal");
      std::cout << "ready_field_cpu_refusal evict=" << (lifecycle == 17)
                << " refusals=" << refusals << " charge=" << charge << '\n';
      refuse = false;
      if (lifecycle == 17)
      {
        cache.RemoveChunk(root);
        Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
                   cache.GetGeometryAwaitingLightBytes() == 0 &&
                   UPipelineAdmission::Get().ResultPendingBytes() < original_credit,
               "eviction releases the held CPU result and credit after field readiness");
        continue;
      }
    }
    if (synchronous)
      cache.DrainPendingGpuMeshes(world, registry, 8, 0);
    else
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    if (lifecycle && !delivery_refusal)
    {
      if (cache.GetGeometryAwaitingLightCount() != 0 ||
          cache.GetGeometryAwaitingLightBytes() != 0 ||
          cache.GetPublishCount(root) != 0)
        std::cerr << "awaiting-field lifecycle=" << lifecycle << '\n';
      Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
                 cache.GetGeometryAwaitingLightBytes() == 0 &&
                 cache.GetPublishCount(root) == 0 && mesher.builds == 1,
             "edit eviction cancellation or epoch change retires pending "
             "geometry");
      if (lifecycle == 1 || lifecycle == 10 || lifecycle == 14)
        Expect(cache.IsChunkMeshDirty(root) &&
                   cache.GetChunkMeshRevision(root) > geom,
               "actual geometry change advances the retry target after "
               "validation");
      continue;
    }
    const auto binding = cache.GetPublishedRenderLightBinding(root);
    const auto current = world.CaptureRenderLightSnapshot(root);
    Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
               cache.HasDrawableGreedyMesh(root) &&
               !cache.HasProvisionalLightPreview(root) && binding && current &&
               binding->Matches(epoch, binding->GeometryInputs(), *current) &&
               cache.GetMeshedLightRevision(root) ==
                   chunk->GetLightFieldRevision(),
           "computed field publishes retained actual geometry without a second "
           "build");
    if (delivery_refusal)
      Expect(ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, root) == original,
             "field recovery publishes the original CPU vertex backing");
    Expect(demand.Find(root)->published_geom_rev == geom &&
               demand.Find(root)->published_light_rev ==
                   chunk->GetLightFieldRevision(),
           "late-paired publication satisfies actual render-demand revisions");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
    if (use_gpu)
      ProbeCertifiedBinding(resources, binding);
#endif
    for (int tick = 0; tick < 8; ++tick)
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
                 !cache.HasPendingDirty(),
             "late physical pairing cannot dirty historical baked halo inputs");
    }
  }
}

void TestGeometryLightAdmissionRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(-3, 0, 2);
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  size_t refusals = 0;
  for (size_t prefix = 0; prefix != 16; ++prefix)
  {
    UChunkMeshCache cache;
    cache.SetRenderSettings(MakeFrustumMeshSettings());
    cache.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &light)
        { return std::make_shared<TestRenderLightBinding>(epoch, geometry, light); });
    cache.MarkDirtyPriority(coord);
    const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, coord);
    MeshBuildResult result;
    result.coord = coord;
    result.sourceRevision = snapshot.sourceRevision;
    result.sourceWorldEpoch = snapshot.sourceWorldEpoch;
    result.sourceCaptureGeneration = snapshot.sourceCaptureGeneration;
    result.lightInputs = snapshot.lightInputs;
    result.InputStamps = snapshot.inputStamps;
    result.InputStampsValid = snapshot.inputStampsValid;
    result.InputCatalog = registry.GetDefinitionsCatalogSnapshot();
    result.GeometryInputs = snapshot.GeometryRenderInputs(result.InputCatalog);
    result.batches.emplace_back();
    result.batches.front().vertices.reserve(8);
    result.crossCenters[kStone].reserve(4);
    const auto *vertices = result.batches.front().vertices.data();
    bool retained = false;
    bool threw = false;
    {
      const observation::Scope allocation(prefix);
      try
      {
        retained = ChunkMeshCaptureAdmissionTestAccess::RetainAwaitingLight(
            cache, world, registry, result);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
    }
    Expect(!threw, "awaiting-field admission must report allocation refusal to its caller");
    if (!retained)
    {
      ++refusals;
      Expect(observation::Snapshot().refusals > 0 &&
                 cache.GetGeometryAwaitingLightCount() == 0 &&
                 cache.GetGeometryAwaitingLightBytes() == 0 &&
                 !cache.HasInflightMeshBuild(coord) && cache.IsChunkMeshDirty(coord) &&
                 result.batches.front().vertices.data() == vertices,
             "allocation refusal keeps the dirty obligation and exact candidate");
      Expect(ChunkMeshCaptureAdmissionTestAccess::RetainAwaitingLight(cache, world, registry, result),
             "the original candidate can be admitted after capacity returns");
    }
    Expect(cache.IsGeometryAwaitingLight(coord) && cache.GetGeometryAwaitingLightBytes() > 0 &&
               ChunkMeshCaptureAdmissionTestAccess::AwaitingLightFront(cache) == coord &&
               !cache.IsChunkMeshDirty(coord),
           "admission installs the complete awaiting-field owner once");
    cache.RemoveChunk(coord);
    Expect(cache.GetGeometryAwaitingLightCount() == 0 && cache.GetGeometryAwaitingLightBytes() == 0,
           "eviction returns the awaiting-field owner and byte charge");
    if (retained)
    {
      Expect(refusals > 0, "the fixture reaches at least one refusal");
      std::cout << "awaiting_light_admission_refusal prefixes=" << refusals << '\n';
      return;
    }
  }
  Expect(false, "the awaiting-field admission succeeds within the allocation prefixes");
}

size_t TestOrphanFirstMeshRepair(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix,
    bool original, bool evict)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0);
  world.SetBlock({8, 8, 8}, kStone);
  UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
  cache.RequestRemeshAfterApply(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(prefix);
    try
    {
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (original)
  {
    Expect(threw && counts.refusals > 0 && !cache.IsRemeshAfterApplyPending(coord) &&
               !cache.IsChunkMeshDirty(coord),
           "original sweep loses the only first-mesh repair request");
    std::cout << "orphan_first_mesh_repair_original threw=1 pending=0 dirty=0\n";
    return counts.attempts;
  }
  Expect(!threw && cache.GetChunkMeshRevision(coord) == revision &&
             (counts.refusals != 0) == (prefix != SIZE_MAX) &&
             (cache.IsRemeshAfterApplyPending(coord) != cache.IsChunkMeshDirty(coord)),
         "a single owner retains the first-mesh repair across backlog admission");
  if (evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
  }
  cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
  Expect(!cache.IsRemeshAfterApplyPending(coord) &&
             cache.IsChunkMeshDirty(coord) == !evict &&
             cache.GetChunkMeshRevision(coord) == revision,
         "ordinary tick transfers the repair unless its section is evicted");
  if (prefix == SIZE_MAX)
    std::cout << "orphan_first_mesh_repair prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

size_t TestSoftDeferHoldAdmission(size_t prefix, bool original)
{
  cutum::UChunkMeshCache cache;
  const glm::ivec3 coord(12, 0, 0);
  std::vector<glm::ivec3> notices;
  int callback_attempts = 0;
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3 target)
  {
    ++callback_attempts;
    notices.push_back(target);
  });

  bool threw = false;
  observation::Counts counts;
  {
    observation::Scope allocate(prefix);
    try
    {
      cache.HoldSoftDeferFirstMesh(coord);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (original)
  {
    Expect(threw && counts.refusals == 1 && callback_attempts == 1 &&
               cache.IsSoftDeferHeld(coord) && notices.empty(),
           "original hold exposes membership after the first notice fails");
    cache.HoldSoftDeferFirstMesh(coord);
    Expect(callback_attempts == 1 && notices.empty(),
           "original repeated hold skips the missing notice");
    std::cout << "soft_defer_hold_original threw=1 held=1 first_mesh_notice=0 retry_notice=0\n";
    return counts.attempts;
  }
  const bool refused = prefix != SIZE_MAX;
  Expect(!threw && (counts.refusals > 0) == refused &&
             cache.IsSoftDeferHeld(coord) != refused &&
             notices.size() == (refused ? 0 : 1) &&
             cache.GetSoftDeferHeldAge(coord) == 0,
         "hold membership is published only after its initial notice succeeds");
  cache.HoldSoftDeferFirstMesh(coord);
  cache.HoldSoftDeferFirstMesh(coord);
  Expect(cache.IsSoftDeferHeld(coord) && notices.size() == 1 && notices.front() == coord,
         "ordinary retry publishes precisely one accepted hold notice");
  if (!refused)
    std::cout << "soft_defer_hold prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

void TestSoftDeferHoldTick(cutum::UBlockRegistry &registry,
                                const cutum::UBlockDefinitionStorage *definitions,
                                bool evict)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(20, 0, -3);
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.Lighting = LightingMode::Flat;
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(glm::ivec3(0), 4, 1);
  cache.SetEnterLitQuiesce(true);
  MeshWorkAdmission paused;
  paused.enforce_schedule_lanes = true;
  cache.SetMeshWorkAdmission(paused);

  bool defer_lighting = true;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target) { return defer_lighting && target == coord; });
  std::vector<glm::ivec3> notices;
  bool refuse_notice = true;
  int refusals = 0;
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3 target)
  {
    if (refuse_notice)
    {
      observation::Scope allocate(0);
      try
      {
        // Force the same allocation even after the first delivery grows capacity.
        notices.reserve(notices.capacity() + 1);
      }
      catch (const std::bad_alloc &)
      {
        refusals += static_cast<int>(observation::Snapshot().refusals);
        throw;
      }
    }
    notices.push_back(target);
  });
  cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto tick = [&] { cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0); };
  tick();
  tick();
  Expect(refusals >= 2 && cache.IsChunkMeshDirty(coord) && !cache.IsSoftDeferHeld(coord) &&
             cache.GetChunkMeshRevision(coord) == revision && notices.empty(),
         "ordinary prune preserves the exact first-mesh request through repeated refusal");
  refuse_notice = false;
  tick();
  Expect(!cache.IsChunkMeshDirty(coord) && cache.IsSoftDeferHeld(coord) && notices.size() == 1,
         "ordinary prune transfers the request once notification succeeds");
  refuse_notice = true;
  const int before_refresh = refusals;
  tick();
  Expect(refusals == before_refresh + 1 && cache.IsSoftDeferHeld(coord) &&
             !cache.IsChunkMeshDirty(coord) && cache.GetSoftDeferHeldAge(coord) == 0,
         "refused refresh preserves the hold without advancing its age");
  if (evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
    tick();
    Expect(!cache.IsSoftDeferHeld(coord) && !cache.IsChunkMeshDirty(coord) &&
               cache.GetSoftDeferHeldAgeMax() == 0 && refusals == before_refresh + 1,
           "eviction retires the hold and its notification retry");
    return;
  }
  refuse_notice = false;
  defer_lighting = false;
  notices.reserve(3);
  {
    observation::Scope allocate(0);
    ChunkMeshCaptureAdmissionTestAccess::RequeueSoftDefer(cache);
    Expect(observation::Snapshot().refusals == 1,
           "the reopened light gate reaches the refused Dirty allocation");
  }
  Expect(cache.IsSoftDeferHeld(coord) && !cache.IsChunkMeshDirty(coord) &&
             cache.GetChunkMeshRevision(coord) == revision,
         "the original hold survives refusal preparing the Dirty admission");
  tick();
  Expect(!cache.IsSoftDeferHeld(coord) && cache.IsChunkMeshDirty(coord) && notices.size() == 3,
         "the normal tick returns the held section to Dirty when lighting opens");
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  cache.SetEnterLitQuiesce(false);
  cache.SetMeshRebuildFocus(coord, 4, 2);
  cache.SetMeshWorkAdmission({});
  const auto recovered_revision = cache.GetChunkMeshRevision(coord);
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(coord, recovered_revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    epoch, chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, recovered_revision)
             .has_value() &&
             cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "the restored request schedules one real first mesh");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1 &&
             mesher.builds == 1,
         "the original retained request delivers a drawable after lighting settles");
  std::cout << "soft_defer_hold_tick refusals=" << refusals << " delivered=" << notices.size() << '\n';
}

void TestSoftDeferHoldCapacity()
{
  cutum::UChunkMeshCache cache;
  int notices = 0;
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3) { ++notices; });
  for (int x = 0; x < 384; ++x)
    Expect(cache.HoldSoftDeferFirstMesh({x, 0, 0}), "hold admission succeeds below capacity");
  const glm::ivec3 next(384, 0, 0);
  Expect(!cache.HoldSoftDeferFirstMesh(next) && cache.GetSoftDeferHeldCount() == 384 &&
             !cache.IsSoftDeferHeld(next) && notices == 384,
         "full hold queue refuses the new owner without dropping or notifying an existing owner");
  cache.RemoveChunk({0, 0, 0});
  Expect(cache.HoldSoftDeferFirstMesh(next) && cache.IsSoftDeferHeld(next) &&
             cache.GetSoftDeferHeldCount() == 384 && notices == 385,
         "eviction frees one place for the previously refused hold");
  std::cout << "soft_defer_hold_capacity=384 next_after_eviction=1\n";
}

void TestSoftDeferReturnedResult(cutum::UBlockWorld &world,
                                      cutum::UBlockRegistry &registry,
                                      cutum::UChunkMeshCache &cache,
                                      glm::ivec3 coord, SoftDeferResultProbe probe)
{
  using cutum::ChunkMeshCaptureAdmissionTestAccess;
  bool refuse = true;
  int refusals = 0;
  std::vector<glm::ivec3> notices;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target) { return target == coord; });
  cache.SetOnSoftDeferHeldFn([&](glm::ivec3 target)
  {
    if (target != coord)
      return;
    if (refuse)
    {
      observation::Scope allocate(0);
      try
      {
        notices.push_back(target);
      }
      catch (const std::bad_alloc &)
      {
        refusals += static_cast<int>(observation::Snapshot().refusals);
        throw;
      }
      return;
    }
    notices.push_back(target);
  });
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto drain = [&] { cache.DrainAsyncMeshResults(world, registry, 8); };
  if (probe == SoftDeferResultProbe::Capacity)
  {
    for (int x = 1; x <= 384; ++x)
      Expect(cache.HoldSoftDeferFirstMesh(coord + glm::ivec3(x, 0, 0)),
             "populate the hold set before draining an independent result");
    drain();
    Expect(ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 0 &&
               !cache.HasInflightMeshBuild(coord) &&
               !cache.IsSoftDeferHeld(coord) && cache.IsChunkMeshDirty(coord) &&
               cache.GetSoftDeferHeldCount() == 384 && cache.HasDrawableGreedyMesh(coord) &&
               cache.GetPublishCount(coord) == 1 && notices.empty() && refusals == 0,
           "full hold admission passes the ready result back to Dirty and unblocks delivery");
    std::cout << "soft_defer_returned_capacity dirty=1 held=384\n";
    return;
  }
  drain();
  drain();
  Expect(refusals == 2 && ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 1 &&
             ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision) &&
             !cache.IsChunkMeshDirty(coord) &&
             !cache.IsSoftDeferHeld(coord) && cache.GetChunkMeshRevision(coord) == revision &&
             cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1,
         "the rejected empty completion keeps its active identity and drawable predecessor");
  if (probe == SoftDeferResultProbe::Evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
    drain();
    Expect(ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 0 &&
               !cache.HasInflightMeshBuild(coord) &&
               !cache.IsSoftDeferHeld(coord) && notices.empty() && refusals == 2,
           "unload retires the refused ready result without delivering its notice");
    return;
  }
  refuse = false;
  drain();
  Expect(ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 0 &&
             !cache.HasInflightMeshBuild(coord) &&
             !cache.IsSoftDeferHeld(coord) && cache.IsChunkMeshDirty(coord) &&
             cache.HasDrawableGreedyMesh(coord) &&
             cache.GetPublishCount(coord) == 1 && notices.size() == 1,
         "successful notice and underfeet admission transfer the result to Dirty with the prior draw");
  std::cout << "soft_defer_returned_result refusals=" << refusals << " delivered=" << notices.size() << '\n';
}

size_t TestEnterRejectedCpuMeshRepair(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix,
    bool original, bool with_follow_up, bool evict,
    SoftDeferResultProbe soft_defer)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0), voxel(8);
  world.SetBlock(voxel, kStone);
  UFlatLightingPipeline flat;
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  const auto prepare = [&]
  {
    flat.FillAllLoadedChunks(world);
    const auto revision = cache.GetChunkMeshRevision(coord);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                      epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision)
               .has_value(),
           "enter-gated fixture captures the current inputs");
  };
  const auto schedule = [&]
  {
    prepare();
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) &&
               cache.GetMeshCompletedSize() == 1,
           "enter-gated fixture finishes a real CPU build");
  };
  cache.MarkDirtyPriority(coord);
  schedule();
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.HasDrawableGreedyMesh(coord) && cache.GetPublishCount(coord) == 1,
         "enter-gated fixture keeps a drawable predecessor");

  world.SetBlock(voxel, BLOCK_AIR);
  cache.MarkDirtyPriority(coord);
  schedule();
  if (soft_defer != SoftDeferResultProbe::None)
  {
    TestSoftDeferReturnedResult(world, registry, cache, coord, soft_defer);
    Expect(mesher.builds == 2, "the retained async result needs no replacement build");
    return 0;
  }
  MeshWorkAdmission paused_schedule;
  paused_schedule.enforce_schedule_lanes = true;
  paused_schedule.max_schedule = 0;
  cache.SetMeshWorkAdmission(paused_schedule);
  cache.SetEnterLitQuiesce(true);
  if (with_follow_up)
    cache.RequestRemeshAfterApply(coord);
  std::optional<observation::Scope> allocation;
  int visits = 0;
  cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target)
  {
    Expect(target == coord, "allocation control reaches the gated mesh");
    if (++visits == 1)
      allocation.emplace(prefix);
    return true;
  });
  bool threw = false;
  try
  {
    cache.DrainAsyncMeshResults(world, registry, 8);
  }
  catch (const std::bad_alloc &)
  {
    threw = true;
  }
  const auto counts = observation::Snapshot();
  allocation.reset();
  Expect(visits > 0 && cache.HasDrawableGreedyMesh(coord) &&
             cache.GetPublishCount(coord) == 1 && mesher.builds == 2,
         "the gate keeps the real published predecessor");
  if (original)
  {
    Expect(threw && counts.refusals && !cache.IsRemeshAfterApplyPending(coord) &&
               !cache.IsChunkMeshDirty(coord) && !cache.HasInflightMeshBuild(coord) &&
               !ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache),
           "original gate loses both the completion and the pending repair");
    std::cout << "enter_cpu_repair_original threw=1 retained_completion=0 pending=0 dirty=0\n";
    return counts.attempts;
  }
  Expect(!threw && (counts.refusals != 0) == (prefix != SIZE_MAX) &&
             (cache.IsRemeshAfterApplyPending(coord) ||
              (cache.HasInflightMeshBuild(coord) &&
               ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 1)),
         "either the original completion or the parked request owns the rejected repair");
  cache.SetDeferMeshUntilLitFn([](glm::ivec3) { return true; });
  if (evict)
  {
    cache.RemoveChunk(coord);
    world.GetChunkManager().RemoveChunk(coord);
  }
  cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  if (cache.IsRemeshAfterApplyPending(coord) == evict || cache.HasInflightMeshBuild(coord) ||
      cache.IsChunkMeshDirty(coord) ||
      ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache))
    std::cerr << "enter repair retry prefix=" << prefix << " follow_up=" << with_follow_up
              << " evict=" << evict << " dirty=" << cache.IsChunkMeshDirty(coord)
              << " active=" << cache.HasInflightMeshBuild(coord)
              << " pending=" << cache.IsRemeshAfterApplyPending(coord)
              << " returned=" << ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache)
              << '\n';
  Expect(cache.IsRemeshAfterApplyPending(coord) == !evict && !cache.HasInflightMeshBuild(coord) &&
             !cache.IsChunkMeshDirty(coord) &&
             !ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache),
         "normal drain parks the repair or retires the evicted work");
  if (!evict)
  {
    cache.SetMeshWorkAdmission({});
    for (int tick = 0; tick < 3; ++tick)
      Expect(cache.RebuildDirtyChunksWithStats(world, registry, 8, 8, false, 0).Scheduled == 0 &&
                 cache.GetPublishCount(coord) == 1 && cache.IsRemeshAfterApplyPending(coord) &&
                 mesher.builds == 2,
             "the gate preserves the previous image without rebuilding the same empty result");
    cache.SetMeshWorkAdmission(paused_schedule);
    // The observer cannot start another epoch while a successfully counted
    // node is still live. The cases with unobserved backing cover reopening.
    if (counts.live == 0)
    {
      cache.SetDeferMeshUntilLitFn([&](glm::ivec3 target)
      {
        Expect(target == coord, "the reopening control reaches the parked section");
        if (!allocation)
          allocation.emplace(0);
        return false;
      });
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      const auto reopening = observation::Snapshot();
      allocation.reset();
      Expect(reopening.refusals == 1 && cache.IsRemeshAfterApplyPending(coord) &&
                 !cache.IsChunkMeshDirty(coord) && cache.GetPublishCount(coord) == 1,
             "refused admission after the gate opens keeps the parked repair");
      if (prefix == SIZE_MAX)
        std::cout << "enter_cpu_repair_reopening refusals=" << reopening.refusals << '\n';
    }
    cache.SetDeferMeshUntilLitFn({});
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    Expect(cache.IsChunkMeshDirty(coord) && !cache.IsRemeshAfterApplyPending(coord),
           "opening the light gate transfers repair ownership without new ingress");
    cache.SetEnterLitQuiesce(false);
    cache.SetMeshWorkAdmission({});
    schedule();
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPublishCount(coord) == 2 && mesher.builds == 3 &&
               !cache.HasDrawableGreedyMesh(coord) && !cache.HasPendingDirty() &&
               cache.IsPublishedMeshCurrentForInputs(coord, world),
           "normal scheduling publishes one current empty replacement");
  }
  if (prefix == SIZE_MAX)
    std::cout << "enter_cpu_repair follow_up=" << with_follow_up
              << " prefixes=" << counts.attempts << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

size_t TestPublishedMeshRepairRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, size_t prefix, bool original)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 coord(0);
  world.SetBlock({8, 8, 8}, kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.MarkDirtyPriority(coord);
  const auto old_revision = cache.GetChunkMeshRevision(coord);
  const auto *chunk = world.GetChunkManager().GetChunk(coord);
  auto &demand = cache.GetRenderDemandStore();
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  demand.NoteDemand(coord, old_revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    epoch, chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, old_revision) &&
             cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "follow-up fixture starts with a completed actual mesh");
  cache.RequestRemeshAfterApply(coord);
  std::optional<observation::Scope> allocation;
  int notifications = 0;
  cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 target)
  {
    Expect(target == coord && cache.GetPublishCount(coord) == 1,
           "allocation control starts after the completed mesh is installed");
    ++notifications;
    allocation.emplace(prefix);
  });
  bool threw = false;
  try
  {
    cache.DrainAsyncMeshResults(world, registry, 8);
  }
  catch (const std::bad_alloc &)
  {
    threw = true;
  }
  const auto counts = observation::Snapshot();
  allocation.reset();
  cache.SetOnLitDrawableCommittedFn({});
  Expect(notifications == 1 && cache.GetPublishCount(coord) == 1 && mesher.builds == 1,
         "the follow-up does not change the installed predecessor");
  if (original)
  {
    Expect(threw && counts.refusals == 1 && !cache.IsRemeshAfterApplyPending(coord) &&
               !cache.IsChunkMeshDirty(coord),
           "original repair drops its request before admitting the replacement");
    std::cout << "mesh_repair_original threw=1 remesh_after_apply=0 dirty=0\n";
    return counts.attempts;
  }
  Expect(!threw && (counts.refusals > 0) == (prefix != SIZE_MAX) &&
             (cache.IsRemeshAfterApplyPending(coord) || cache.IsChunkMeshDirty(coord)),
         "repair remains owned by the publication or the Dirty queue");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(!cache.IsRemeshAfterApplyPending(coord) && cache.IsChunkMeshDirty(coord),
         "normal drain transfers the original follow-up once");
  // A content change gives the retained request real replacement work. The
  // fixture world is detached from edit callbacks, so only that request owns it.
  world.SetBlock({9, 8, 8}, kStone);
  flat.FillAllLoadedChunks(world);
  Expect(!cache.IsPublishedMeshCurrentForInputs(coord, world),
         "the retained request has different geometry to replace");
  const auto next_revision = cache.GetChunkMeshRevision(coord);
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, next_revision)
             .has_value(),
         "follow-up capture is available in the same test band as the first capture");
  int scheduled = 0;
  for (int tick = 0; tick < 4 && !scheduled; ++tick)
    scheduled = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0).Scheduled;
  if (scheduled != 1)
  {
    const auto &defer = cache.GetLastMeshSnapshotDeferStats();
    std::cerr << "mesh repair schedule prefix=" << prefix << " next_revision=" << next_revision
              << " dirty=" << cache.IsChunkMeshDirty(coord) << " scheduled=" << scheduled
              << " skip=" << cache.GetLastMeshDirtyScheduleSkipN()
              << " snapshot_skips=" << cache.GetLastMeshDirtyScheduleSkipSnapshotN()
              << " band=" << defer.MissingCaptureBand << " refresh=" << defer.RefreshCountBudget
              << " current=" << cache.IsPublishedMeshCurrentForInputs(coord, world) << '\n';
  }
  Expect(scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "ordinary scheduler builds the retained follow-up");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(!cache.HasPendingDirty() && cache.GetPublishCount(coord) == 2 &&
             mesher.builds == 2 && cache.IsPublishedMeshCurrentForInputs(coord, world),
         "follow-up produces exactly one current replacement");
  if (prefix == SIZE_MAX)
    std::cout << "mesh_repair_allocation prefixes=" << counts.attempts
              << " peak=" << counts.peak << '\n';
  return counts.attempts;
}

void TestReturnedMeshAdmissionRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    MeshPublicationProbe publication,
    bool boundary)
{
  using namespace cutum;
  for (const bool evict : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 first(-3, 0, 2), second(2, 0, 2);
    for (const auto coord : {first, second})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    bool refuse = true;
    int refusal_visits = 0;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (refuse && geometry.coord == first)
          {
            ++refusal_visits;
            const std::lock_guard lock(observation::StateMutex);
            observation::State.fail_after = observation::State.attempts;
            return {};
          }
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    for (const auto coord : {first, second})
    {
      cache.SetMeshRebuildFocus(coord, 4, 1);
      cache.MarkDirtyPriority(coord);
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "returned mesh fixture computes exact light");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "returned mesh fixture installs the light certificate");
      const auto *chunk = world.GetChunkManager().GetChunk(coord);
      const auto revision = cache.GetChunkMeshRevision(coord);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      auto &demand = cache.GetRenderDemandStore();
      demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 0.0,
                        epoch, chunk->GetIncarnation());
      demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                         chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision);
      Expect(snapshot && ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
                 cache, std::move(*snapshot), registry) &&
                 cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "returned mesh fixture completes both real worker jobs in order");
    }
    if (publication != MeshPublicationProbe::None)
    {
      refuse = false;
      bool refuse_coverage = true;
      size_t attempts = 0;
      size_t refusals = 0;
      int first_coverage = 0;
      int second_coverage = 0;
      int first_lit = 0;
      int second_lit = 0;
      int first_boundary = 0;
      int second_boundary = 0;
      const auto attempt = [&]()
      {
        ++attempts;
        if (refuse_coverage)
          RefuseMeshNoticeAllocation(refusals);
      };
      if (boundary)
        cache.SetOnBoundaryOverlayPublishedFn([&](glm::ivec3 coord, uint8_t mask)
        {
          Expect(mask == 0 && cache.GetPublishCount(coord) == 1,
                 "boundary callback sees the published section and its original mask");
          if (coord == first)
          {
            attempt();
            ++first_boundary;
          }
          else
          {
            Expect(coord == second, "boundary notification has a fixture coordinate");
            ++second_boundary;
          }
        });
      cache.SetOnFirstDrawableCoverageFn([&](glm::ivec3 coord)
      {
        Expect(cache.GetPublishCount(coord) == 1 &&
                   cache.GetGreedyVertexCount(coord) == 24,
               "coverage notification sees the installed mesh");
        if (coord == first)
        {
          if (!boundary)
            attempt();
          else
            Expect(first_boundary == 1, "coverage follows the delivered boundary");
          ++first_coverage;
        }
        else
        {
          Expect(coord == second, "coverage notification has a fixture coordinate");
          Expect(!boundary || second_boundary == 1, "peer coverage follows its boundary");
          ++second_coverage;
        }
      });
      cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 coord)
      {
        if (coord == first)
          ++first_lit;
        else
          ++second_lit;
      });
      bool threw = false;
      try
      {
        for (int tick = 0; tick < 4; ++tick)
          cache.DrainAsyncMeshResults(world, registry, 8);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      if (publication == MeshPublicationProbe::Baseline)
      {
        Expect(threw && attempts == 1 && refusals == 1 &&
                   cache.GetPublishCount(first) == 1 && cache.GetPublishCount(second) == 0,
               "original callback refusal unwinds the completed CPU batch");
        refuse_coverage = false;
        cache.DrainAsyncMeshResults(world, registry, 8);
        Expect(first_coverage == 0 && first_lit == 0 && cache.GetPublishCount(second) == 0,
               "original drain cannot recover either delivery");
        std::cout << (boundary ? "mesh_boundary_original" : "mesh_publication_original")
                  << " cpu_throw=1 installed=1 following_lost=1\n";
        return;
      }
      const auto held = cache.InspectPublicationStorage({});
      Expect(!threw && attempts == 4 && refusals == attempts &&
                 held.pending_publication_notices == 1 && held.embedded_notice_bytes > 0 &&
                 cache.GetPublishCount(first) == 1 && cache.GetPublishCount(second) == 1 &&
                 first_coverage == 0 && first_lit == 0 && second_coverage == 1 && second_lit == 1 &&
                 (!boundary || (first_boundary == 0 && second_boundary == 1)) &&
                 mesher.builds == 2 && cache.HasPendingAsyncMeshWork(),
             "the refused notice yields to the next completed mesh without rebuilding either");
      const bool evict_notice = publication == MeshPublicationProbe::Eviction;
      if (evict_notice)
      {
        cache.RemoveChunk(first);
        const auto remaining = cache.InspectPublicationStorage({});
        Expect(remaining.pending_publication_notices == 0 &&
                   remaining.embedded_notice_bytes * 2 == held.embedded_notice_bytes,
               "eviction detaches the node and returns its resident backing");
      }
      refuse_coverage = false;
      for (int tick = 0; tick < 3; ++tick)
        cache.DrainAsyncMeshResults(world, registry, 8);
      Expect(!cache.HasPendingAsyncMeshWork() && mesher.builds == 2 &&
                 cache.GetPublishCount(first) == (evict_notice ? 0u : 1u) &&
                 cache.GetPublishCount(second) == 1 &&
                 first_coverage == (evict_notice ? 0 : 1) &&
                 (!boundary || (first_boundary == first_coverage && second_boundary == 1)) &&
                 first_lit == first_coverage && second_coverage == 1 && second_lit == 1,
             "recovery delivers the ordered notices once and eviction retires them");
      std::cout << (boundary ? "mesh_cpu_boundary" : "mesh_cpu_publication")
                << " evict=" << evict_notice << " refusals=" << refusals
                << " publications=" << cache.GetPublishCount(first) + cache.GetPublishCount(second)
                << " coverage=" << first_coverage + second_coverage
                << " resident_notice_bytes=" << held.embedded_notice_bytes << '\n';
      return;
    }
    const auto original = cache.GetChunkMeshRevision(first);
    const auto credits = UPipelineAdmission::Get().ResultPendingBytes();
    bool threw = false;
    int delivery_attempts = 0;
    size_t refusals = 0;
    {
      const observation::Scope observe;
      try
      {
        for (; delivery_attempts < 4; ++delivery_attempts)
          cache.DrainAsyncMeshResults(world, registry, 8);
      }
      catch (const std::bad_alloc &)
      {
        threw = true;
      }
      refusals = observation::Snapshot().refusals;
    }
    Expect(!threw, "returned mesh apply must retain its result through persistent allocation refusal");
    Expect(refusal_visits > 0 && delivery_attempts == 4 && refusals >= 4 &&
               cache.HasPendingAsyncMeshWork() &&
               cache.GetGeometryAwaitingLightCount() == 0 &&
               cache.HasInflightMeshBuild(first) && cache.HasInflightMeshBuild(second) &&
               cache.GetPublishCount(first) == 0 && cache.GetPublishCount(second) == 0 &&
               UPipelineAdmission::Get().ResultPendingBytes() == credits && mesher.builds == 2,
           "refused head and following completion retain their original result credits");
    if (evict)
    {
      cache.RemoveChunk(first);
      world.GetChunkManager().RemoveChunk(first);
      Expect(!cache.HasInflightMeshBuild(first) && UPipelineAdmission::Get().ResultPendingBytes() < credits,
             "eviction retires the held head and refunds its result credit immediately");
    }
    refuse = false;
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.GetPublishCount(first) == (evict ? 0u : 1u) &&
               cache.GetPublishCount(second) == 1 &&
               (evict || cache.GetChunkMeshRevision(first) == original) && mesher.builds == 2 &&
               !cache.HasInflightMeshBuild(first) && !cache.HasInflightMeshBuild(second) &&
               !cache.HasPendingAsyncMeshWork(),
           "recovery publishes the original current completions without rebuilding");
    std::cout << "returned_mesh_refusal evict=" << evict << " attempts=" << delivery_attempts
              << " refusals=" << refusals << " builds=" << mesher.builds << '\n';
  }
}

} // namespace decor_mesh_test
