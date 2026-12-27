#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

size_t TestCpuMeshLifecycleHandoff(cutum::UBlockRegistry &registry,
                                         const cutum::UBlockDefinitionStorage *definitions,
                                         CpuMeshHandoff mode, size_t cutoff,
                                         bool baseline, bool evict_after_refusal)
{
  using namespace cutum;
  const glm::ivec3 first(0), second(2, 0, 0), pending_capture(4, 0, 0), ready_capture(6, 0, 0);
  const bool worker_owns_results = mode == CpuMeshHandoff::LeaseBeforeDelivery;
  const bool keep_first = mode == CpuMeshHandoff::CancelOutside || worker_owns_results;
  const bool applying = mode == CpuMeshHandoff::ApplySettings || mode == CpuMeshHandoff::ApplyCancel;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  for (const auto coord : {first, second, pending_capture, ready_capture})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshRebuildFocus(first, 8, 1);
  bool invoke_during_apply = applying;
  const auto request = [&]()
  {
    if (mode == CpuMeshHandoff::Settings || mode == CpuMeshHandoff::ApplySettings)
    {
      settings.AsyncMeshing = false;
      cache.SetRenderSettings(settings);
    }
    else if (keep_first)
      cache.CancelAsyncInFlightKeepDirty(first, 0);
    else
      cache.CancelAsyncInFlightKeepDirty();
  };
  cache.SetPrepareRenderLightFn(
      [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
          const SectionRenderLightSnapshot &light) -> std::shared_ptr<SectionRenderLightBinding>
      {
        auto binding = std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        if (std::exchange(invoke_during_apply, false))
          request();
        return binding;
      });
  for (const auto coord : {first, second})
  {
    cache.MarkDirtyPriority(coord);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1, "handoff fixture computes a complete field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(coord, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "handoff fixture installs the field certificate");
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    const auto revision = cache.GetChunkMeshRevision(coord);
    auto &demand = cache.GetRenderDemandStore();
    demand.NoteDemand(coord, revision, chunk->GetLightFieldRevision(), 0, 0, epoch, chunk->GetIncarnation());
    demand.NoteLightCalculationSettled(coord, epoch, chunk->GetIncarnation(),
                                       chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision);
    Expect(snapshot && ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
               cache, std::move(*snapshot), registry) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "real worker produces each CPU result");
  }
  for (const auto coord : {pending_capture, ready_capture})
  {
    const auto revision = cache.GetChunkMeshRevision(coord);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision).has_value(),
           "capture receipt fixture retains an actual immutable snapshot");
    ChunkMeshCaptureAdmissionTestAccess::RecordCaptureReceipt(cache, coord, revision, coord == ready_capture);
  }
  if (!applying && !worker_owns_results)
    ChunkMeshCaptureAdmissionTestAccess::ParkCompletedCpuBatch(cache);
  if (applying)
    cache.DrainAsyncMeshResults(world, registry, 2);
  if (baseline && applying)
  {
    Expect(cache.GetPublishCount(first) == 1 && cache.GetPublishCount(second) == 1,
           "original in-flight batch publishes both old results across the settings change");
    std::cout << "cpu_handoff_original callback_old_publications=2\n";
    return 0;
  }
  const auto retained_results = [&]()
  {
    return worker_owns_results
        ? ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache)
        : ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache);
  };
  const auto credits = UPipelineAdmission::Get().ResultPendingBytes();
  Expect(credits > 0 && cache.GetPublishCount(first) == 0 && cache.GetPublishCount(second) == 0 &&
             retained_results() == 2,
         "two exact CPU results are retained at the settings or cancellation boundary");
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(cutoff);
    try
    {
      if (!applying)
        request();
      cache.DrainAsyncMeshResults(world, registry, 0);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(threw && counts.refusals > 0 && cache.GetRenderSettings().AsyncMeshing &&
               ChunkMeshCaptureAdmissionTestAccess::ReturnedCpuBatchSize(cache) == 2,
           "original settings throws before transferring the held result");
    std::cout << "cpu_handoff_original settings_throws=1\n";
    return 0;
  }
  Expect(!threw, "configuration and cancellation defer an allocation refusal");
  if (cutoff != SIZE_MAX)
  {
    Expect(counts.refusals > 0 && cache.GetDirtyCount() == 0 &&
               retained_results() == 2 &&
               cache.HasPendingCaptureWork(pending_capture) && cache.HasPendingCaptureWork(ready_capture) &&
               UPipelineAdmission::Get().ResultPendingBytes() == credits,
           "each refusal preserves both CPU results, both capture receipts and their repair ownership");
    if (evict_after_refusal)
    {
      cache.RemoveChunk(second);
      cache.RemoveColumn(ready_capture, 0, 0);
      world.GetChunkManager().RemoveChunk(second);
      world.GetChunkManager().RemoveChunk(ready_capture);
      Expect(!cache.HasPendingCaptureWork(ready_capture) && retained_results() == 1,
             "eviction removes the old ready receipt and CPU result during a refused handoff");
    }
    cache.DrainAsyncMeshResults(world, registry, 0);
  }
  const auto expected_repairs = evict_after_refusal ? 2u : (keep_first ? 3u : 4u);
  Expect(cache.GetDirtyCount() == expected_repairs &&
             cache.IsChunkMeshDirty(second) == !evict_after_refusal &&
             cache.IsChunkMeshDirty(pending_capture) &&
             cache.IsChunkMeshDirty(ready_capture) == !evict_after_refusal &&
             !cache.HasPendingCaptureWork(pending_capture) && !cache.HasPendingCaptureWork(ready_capture) &&
             retained_results() == (keep_first ? 1u : 0u),
         "one repair per retired owner is admitted and the leased CPU result remains intact");
  if (keep_first)
  {
    Expect(!cache.IsChunkMeshDirty(first) && cache.HasInflightMeshBuild(first),
           "lease preserves the original first result");
    cache.DrainAsyncMeshResults(world, registry, 1);
    Expect(cache.GetPublishCount(first) == 1, "retained leased result publishes through the normal path");
  }
  Expect(UPipelineAdmission::Get().ResultPendingBytes() == 0, "retirement returns all result credits");
  if (cutoff == SIZE_MAX)
    std::cout << "cpu_handoff mode=" << static_cast<int>(mode)
              << " attempts=" << counts.attempts << " requested_peak=" << counts.peak << '\n';
  if (evict_after_refusal)
    std::cout << "cpu_handoff_eviction retired_cpu=1 retired_ready=1 queued_survivors=2\n";
  return counts.attempts;
}

void TestSynchronousMeshDeliveryRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const int mode : {0, 1, 2, 3})
  {
    const bool evict_before_publish = mode == 2;
    const bool evict_notice = mode == 3;
    const bool evict = evict_before_publish || evict_notice;
    bool refuse_notice = mode == 1 || evict_notice;
    size_t notice_refusals = 0;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1,
           "synchronous mesh fixture computes exact light");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        coord, *field.chunks[0].padded_light, true, true);
    Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "synchronous mesh fixture installs the light certificate");

    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    bool refuse = true;
    int binding_attempts = 0;
    std::optional<observation::Scope> observe;
    cache.SetPrepareRenderLightFn(
        [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
            const SectionRenderLightSnapshot &light)
            -> std::shared_ptr<SectionRenderLightBinding>
        {
          if (refuse)
          {
            ++binding_attempts;
            if (!observe)
              observe.emplace(0);
            return {};
          }
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    cache.SetMeshRebuildFocus(coord, 4, 1);
    int lit_notifications = 0;
    bool callback_owner_retired = true;
    cache.SetOnLitDrawableCommittedFn([&](glm::ivec3 target)
    {
      callback_owner_retired &= target == coord &&
          !cache.HasInflightMeshBuild(coord) && !cache.IsChunkMeshDirty(coord) &&
          cache.GetPublishCount(coord) == 1 &&
          bool(cache.GetPublishedRenderLightBinding(coord)) &&
          cache.IsPublishedMeshCurrentForInputs(coord, world);
      if (refuse_notice)
        RefuseMeshNoticeAllocation(notice_refusals);
      ++lit_notifications;
    });
    bool threw = false;
    int delivery_attempts = 0;
    size_t refusals = 0;
    const GreedyMeshVertex *first_vertices = nullptr;
    bool same_payload = true;
    try
    {
      cache.RebuildChunkImmediate(world, registry, coord);
      first_vertices = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
      for (++delivery_attempts; delivery_attempts < 4; ++delivery_attempts)
      {
        if (delivery_attempts == 2)
          cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
        else
          cache.DrainAsyncMeshResults(world, registry, 1);
        same_payload &= first_vertices == ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
      }
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    if (observe)
      refusals = observation::Snapshot().refusals;
    observe.reset();
    Expect(!threw, "synchronous mesh delivery must survive persistent allocation refusal");
    const auto revision = cache.GetChunkMeshRevision(coord);
    const auto storage = cache.InspectPublicationStorage({});
    Expect(binding_attempts > 0 && delivery_attempts == 4 && refusals >= 4 &&
               first_vertices && same_payload &&
               storage.synchronous_delivery && storage.synchronous_delivery_cpu.requested > 0 &&
               mesher.builds == 1 && cache.HasPendingAsyncMeshWork() &&
               cache.HasInflightMeshBuild(coord) && cache.GetPublishCount(coord) == 0,
           "synchronous mesh delivery keeps its original result for each retry");
    if (evict_before_publish)
    {
      cache.RemoveChunk(coord);
      world.GetChunkManager().RemoveChunk(coord);
      Expect(!cache.HasPendingAsyncMeshWork() && !cache.HasInflightMeshBuild(coord),
             "eviction retires the held synchronous mesh");
    }
    refuse = false;
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    if (refuse_notice)
    {
      for (int retry = 0; retry < 4; ++retry)
      {
        const auto held = cache.InspectPublicationStorage({});
        Expect(held.pending_publication_notices == 1 && !held.synchronous_delivery &&
                   held.synchronous_delivery_cpu.requested == 0 &&
                   !cache.HasInflightMeshBuild(coord) && callback_owner_retired &&
                   cache.GetPublishCount(coord) == 1 && mesher.builds == 1,
               "a refused synchronous notification belongs to the installed mesh after result retirement");
        cache.RebuildDirtyChunksWithStats(world, registry, 1, 0);
      }
      Expect(notice_refusals >= 5 && lit_notifications == 0,
             "persistent notification refusal preserves one pending completion event");
      if (evict_notice)
      {
        cache.RemoveChunk(coord);
        world.GetChunkManager().RemoveChunk(coord);
      }
      refuse_notice = false;
      cache.RebuildDirtyChunksWithStats(world, registry, 1, 0);
    }
    const auto retired = cache.InspectPublicationStorage({});
    Expect(cache.GetPublishCount(coord) == (evict ? 0u : 1u) &&
               tick.Completed == (evict_before_publish ? 0 : 1) &&
               (evict || (cache.GetChunkMeshRevision(coord) == revision &&
                          cache.GetGreedyVertexCount(coord) == 24 &&
                          ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == first_vertices)) &&
               mesher.builds == 1 && !cache.HasPendingAsyncMeshWork() &&
               !retired.synchronous_delivery && retired.synchronous_delivery_cpu.requested == 0 &&
               !cache.HasInflightMeshBuild(coord),
           "recovery publishes the original synchronous geometry without rebuilding");
    std::cout << "sync_mesh_delivery_callback mode=" << mode << " evict=" << evict
              << " notifications=" << lit_notifications
              << " notification_refusals=" << notice_refusals
              << " owner_retired=" << callback_owner_retired << '\n';
    Expect(lit_notifications == (evict ? 0 : 1) && callback_owner_retired,
           "synchronous publication callback observes the retired delivery owner and current draw");
    std::cout << "sync_mesh_delivery_refusal evict=" << evict
              << " attempts=" << delivery_attempts << " refusals=" << refusals
              << " builds=" << mesher.builds
              << " retained_cpu=" << storage.synchronous_delivery_cpu.requested << '\n';
  }
}

void TestSynchronousDirtyMeshProgress(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 blocked(0, 0, 0), missing_face(1, 0, 0);
  const glm::ivec3 first_mesh(0, 0, 4), remesh(4, 0, 0);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([&](glm::ivec3 coord) {
    return coord != missing_face;
  });
  for (const auto coord : {blocked, first_mesh, remesh})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);

  const auto install_light = [&](glm::ivec3 coord) {
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(field.inputs_complete && field.chunks.size() == 1 &&
               field.chunks.front().padded_light,
           "synchronous progress fixture computes a complete physical field");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(
        coord, *field.chunks.front().padded_light, true, true);
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    Expect(world.RecordLightCalculation(field, catalog) == 1 &&
               world.HasCompleteLightSamplingCalculation(coord, catalog),
           "synchronous progress fixture installs the matching field certificate");
  };
  install_light(first_mesh);
  install_light(remesh);

  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetPrepareRenderLightFn(
      [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
         const SectionRenderLightSnapshot &light) {
        return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
      });
  MeshScheduleBudget immediate;
  {
    MeshScheduleBudget::Scope observe(immediate);
    cache.RebuildChunkImmediate(world, registry, remesh);
  }
  Expect(immediate.visits[size_t(MeshScheduleBudget::Pass::Immediate)] == 1,
         "immediate rebuild reserves one direct callback sequence");
  Expect(cache.GetPublishCount(remesh) == 1 && mesher.BuildsFor(remesh) == 1,
         "synchronous progress fixture starts with a real drawable predecessor");
  world.SetBlock(remesh * CHUNK_SIZE + glm::ivec3(8), kStone);
  install_light(remesh);
  cache.MarkDirty(remesh);
  cache.MarkDirtyPriority(first_mesh);
  cache.MarkDirtyPriority(blocked);

  int32_t index = -1, size = 0;
  Expect(cache.GetDirtyQueueTrace(blocked, index, size) == 1 && index == 0 && size == 2 &&
             cache.GetDirtyQueueTrace(first_mesh, index, size) == 1 && index == 1 &&
             cache.GetDirtyQueueTrace(remesh, index, size) == 3 && index == 0 &&
             !world.GetChunkManager().GetChunk(missing_face) &&
             !world.IsKnownAbsentAirChunk(missing_face),
         "synchronous progress fixture places unknown geometry before both eligible lanes");

  for (int tick = 0; tick < 4; ++tick)
  {
    const auto builds_before = mesher.builds.load();
    MeshScheduleBudget phase;
    {
      MeshScheduleBudget::Scope observe(phase);
      cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    }
    if (!tick)
      Expect(ChunkMeshCaptureAdmissionTestAccess::HasStaleSyncView(cache),
             "one blocked sync visit did not build the first mesh vector");
    Expect(phase.valid && phase.visits[size_t(MeshScheduleBudget::Pass::Sync)] == 1 &&
               phase.visits[size_t(MeshScheduleBudget::Pass::Deferred)] == 1 &&
               phase.Upper()->rebuild == 1 && !phase.resident_scan,
           "one visit across both lanes including retained work");
    Expect(mesher.builds.load() - builds_before <= 1 &&
               cache.IsChunkMeshDirty(blocked) && cache.GetPublishCount(blocked) == 0 &&
               mesher.BuildsFor(blocked) == 0,
           "unknown head keeps its request without using an eligible build or publication");
  }
  std::cout << "sync_mesh_dirty_progress first_mesh=" << cache.GetPublishCount(first_mesh)
            << " remesh=" << cache.GetPublishCount(remesh)
            << " blocked=" << cache.GetPublishCount(blocked) << '\n';
  Expect(cache.GetPublishCount(first_mesh) == 1 && mesher.BuildsFor(first_mesh) == 1 &&
             cache.IsPublishedMeshCurrentForInputs(first_mesh, world) &&
             cache.GetPublishCount(remesh) == 2 && mesher.BuildsFor(remesh) == 2 &&
             cache.IsPublishedMeshCurrentForInputs(remesh, world),
         "bounded synchronous service reaches ready first mesh and remesh behind an unknown head");

  world.SetBlock(missing_face * CHUNK_SIZE + glm::ivec3(4), kStone);
  install_light(blocked);
  cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
  Expect(cache.GetPublishCount(blocked) == 1 && mesher.BuildsFor(blocked) == 1 &&
             cache.IsPublishedMeshCurrentForInputs(blocked, world) &&
             !cache.IsChunkMeshDirty(blocked),
         "installing the missing neighbor resumes the original synchronous request once");
}

void TestSynchronousMeshBuildRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions,
    std::optional<size_t> only_prefix)
{
  using namespace cutum;
  const auto exercise = [&](bool prior, bool scheduled, bool evict, size_t prefix,
                            bool measure = true) {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, -3);
    const auto install_light = [&]() {
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "synchronous build fixture computes exact light");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          coord, *field.chunks.front().padded_light, true, true);
      Expect(world.RecordLightCalculation(field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "synchronous build fixture installs the current light certificate");
    };
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &light) {
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
        });
    cache.SetMeshRebuildFocus(coord, 4, 1);
    // Set the physical capture policy before measuring the build itself.
    cache.DrainAsyncMeshResults(world, registry, 0);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    if (prior)
    {
      install_light();
      cache.RebuildChunkImmediate(world, registry, coord);
      Expect(cache.GetPublishCount(coord) == 1 && cache.GetGreedyVertexCount(coord) == 24,
             "synchronous build fixture publishes the original cube");
    }
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    install_light();
    cache.MarkDirtyPriority(coord);
    Expect(cache.IsChunkMeshDirty(coord), "fixture has admitted the exact rebuild");
    cache.RebuildDirtyChunksWithStats(world, registry, 0, 0);
    const auto *original = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
    const auto publish_before = cache.GetPublishCount(coord);
    const auto dirty_age = cache.GetDirtyQueueAgeFrames(coord);
    const auto attempt = [&]() {
      if (scheduled)
        cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
      else
        cache.RebuildChunkImmediate(world, registry, coord);
    };
    bool threw = false;
    int calls = 1;
    observation::Counts requests;
    try
    {
      std::optional<observation::Scope> allocation;
      if (measure)
        allocation.emplace(prefix);
      attempt();
      for (; evict && calls < 4 && cache.IsChunkMeshDirty(coord); ++calls)
        attempt();
      requests = observation::Snapshot();
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
      requests = observation::Snapshot();
      std::cerr << "sync_mesh_build_refusal prior=" << prior << " scheduled=" << scheduled
                << " evict=" << evict << " prefix=" << prefix << " call=" << calls
                << " attempts=" << requests.attempts << " refusals=" << requests.refusals
                << '\n';
    }
    Expect(!threw, "admitted synchronous mesh build must survive allocation refusal");
    const bool finished_geometry = cache.InspectPublicationStorage({}).synchronous_delivery;
    if (prefix == SIZE_MAX)
    {
      Expect(cache.GetPublishCount(coord) == publish_before + 1 &&
                 cache.GetGreedyVertexCount(coord) == 48 && !cache.IsChunkMeshDirty(coord),
             "synchronous build publishes the exact edited geometry");
      return requests;
    }
    Expect(requests.refusals > 0, "the selected production allocation was refused");
    if (finished_geometry)
    {
      // The completed-slot retry has its own focused control.
      requests.attempts = 0;
      return requests;
    }
    const auto expected_age = dirty_age + (scheduled ? (evict ? 4 : 1) : 0);
    Expect(cache.IsChunkMeshDirty(coord) && cache.GetDirtyCount() == 1 &&
               cache.GetDirtyQueueAgeFrames(coord) == expected_age &&
               cache.GetPublishCount(coord) == publish_before &&
               ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == original &&
               !cache.HasInflightMeshBuild(coord),
           "pre-completion refusal retains the exact Dirty owner and prior publication");
    if (evict)
    {
      Expect(requests.refusals >= 4, "four attempts keep the same queued rebuild");
      cache.RemoveChunk(coord);
      world.GetChunkManager().RemoveChunk(coord);
    }
    const auto recovery = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    Expect(!cache.IsChunkMeshDirty(coord) && !cache.HasPendingAsyncMeshWork() &&
               recovery.Completed == (evict ? 0 : 1) &&
               (evict ? cache.GetGreedyVertexCount(coord) == 0
                      : cache.GetPublishCount(coord) == publish_before + 1 &&
                            cache.GetGreedyVertexCount(coord) == 48),
           "the scheduler retires eviction or publishes the exact edited geometry once");
    return requests;
  };
  if (only_prefix)
  {
    exercise(false, false, false, *only_prefix);
    return;
  }
  exercise(false, false, false, SIZE_MAX, false);
  for (const auto [prior, scheduled] : {std::pair{false, false}, std::pair{true, false},
                                       std::pair{true, true}})
  {
    const auto ordinary = exercise(prior, scheduled, false, SIZE_MAX);
    size_t tested_prefixes = 0;
    for (; tested_prefixes < ordinary.attempts; ++tested_prefixes)
      if (exercise(prior, scheduled, false, tested_prefixes).attempts == 0)
        break;
    Expect(tested_prefixes > 0 && tested_prefixes < ordinary.attempts,
           "control crosses from incomplete build to completed delivery");
    exercise(prior, scheduled, true, tested_prefixes / 2);
    std::cout << "sync_mesh_build_refusal prior=" << prior << " scheduled=" << scheduled
              << " prefixes=" << tested_prefixes << " peak=" << ordinary.peak
              << " ordinary_requests=" << ordinary.attempts << '\n';
  }
}

void TestColdSynchronousMeshAdmissionRefusal(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const std::array<glm::ivec3, 4> coords{{{2, 0, -3}, {6, 0, -3}, {10, 0, -3}, {14, 0, -3}}};
  for (const auto coord : coords)
  {
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    RelightJobSpec spec;
    spec.min_world_y = world.GetVerticalProfile().MinY;
    spec.max_world_y = world.GetVerticalProfile().MaxY;
    const auto light = UChunkRelightSnapshot::CaptureSections(world, spec, {coord}).Compute(registry);
    Expect(light.inputs_complete && light.chunks.size() == 1,
           "cold admission fixture computes light for the resident section");
    world.GetChunkManager().ReplaceComputedSectionLightVolume(coord, *light.chunks.front().padded_light, true, true);
    Expect(world.RecordLightCalculation(light, registry.GetDefinitionsCatalogSnapshot()) == 1,
           "cold admission fixture installs the light certificate");
  }

  CountingPhysicalMesher mesher;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  const auto configure = [&](UChunkMeshCache &target, UBlockWorld &terrain) {
    target.SetRenderSettings(settings);
    target.SetMesherBackend(&mesher);
    target.SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
           const SectionRenderLightSnapshot &snapshot) {
          return std::make_shared<TestRenderLightBinding>(epoch, geometry, snapshot);
        });
    target.DrainAsyncMeshResults(terrain, registry, 0);
  };
  UChunkMeshCache cache;
  configure(cache, world);
  Expect(cache.GetDirtyCount() == 0 && !cache.HasPendingDirty(),
         "cold admission starts without a Dirty ticket");
  observation::Counts requests;
  {
    const observation::Scope allocation(0);
    for (const auto coord : coords)
      cache.RebuildChunkImmediate(world, registry, coord);
    cache.RebuildChunkImmediate(world, registry, coords.front());
    for (int retry = 0; retry < 4; ++retry)
      cache.DrainAsyncMeshResults(world, registry, 1);
    requests = observation::Snapshot();
  }
  Expect(requests.refusals >= 8 && requests.live == 0 && requests.peak == 0 &&
             cache.GetDirtyCount() == 0 && mesher.builds == 0,
         "resident fallback accepts four cold sections without heap backing");
  for (const auto coord : coords)
    Expect(cache.IsChunkMeshDirty(coord) && cache.GetPublishCount(coord) == 0,
           "each exact section remains pending during persistent refusal");

  cache.RemoveColumn(coords[2], 0, 0);
  const auto incarnation = world.GetChunkManager().GetChunk(coords[3])->GetIncarnation();
  world.GetChunkManager().RemoveChunk(coords[3]);
  world.SetBlock(coords[3] * CHUNK_SIZE + glm::ivec3(4), kStone);
  Expect(world.GetChunkManager().GetChunk(coords[3])->GetIncarnation() != incarnation &&
             !cache.IsChunkMeshDirty(coords[2]) && !cache.IsChunkMeshDirty(coords[3]),
         "cache eviction and resident recycling retire the corresponding pending admission");

  const auto first = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
  Expect(first.Completed == 1 && cache.GetPublishCount(coords[0]) == 1 &&
             cache.GetPublishCount(coords[1]) == 0 && cache.HasPendingDirty(),
         "the normal tick transfers and consumes only one admitted section per budget");
  const auto second = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
  Expect(second.Completed == 1 && !cache.HasPendingDirty() && mesher.builds == 2 &&
             cache.GetPublishCount(coords[0]) == 1 && cache.GetGreedyVertexCount(coords[0]) == 24 &&
             cache.GetPublishCount(coords[1]) == 1 && cache.GetGreedyVertexCount(coords[1]) == 24 &&
             cache.GetPublishCount(coords[2]) == 0 && cache.GetPublishCount(coords[3]) == 0,
         "each retained section publishes once and the two retired sections never build");

  // Either lifetime can end first. A borrowed link belongs to the live section
  // and neither the world nor the cache owns the other object.
  {
    UChunkMeshCache temporary;
    configure(temporary, world);
    {
      const observation::Scope allocation(0);
      temporary.RebuildChunkImmediate(world, registry, coords[0]);
    }
    Expect(temporary.HasPendingDirty(), "the temporary cache owns an exact pending link");
  }
  UChunkMeshCache surviving;
  {
    UBlockWorld temporary;
    temporary.SetBlock(coords[0] * CHUNK_SIZE + glm::ivec3(4), kStone);
    configure(surviving, temporary);
    {
      const observation::Scope allocation(0);
      surviving.RebuildChunkImmediate(temporary, registry, coords[0]);
    }
    Expect(surviving.HasPendingDirty(), "the temporary world owns the pending section");
  }
  Expect(!surviving.HasPendingDirty(), "world destruction unlinks its outstanding section");
  std::cout << "cold_sync_admission refused=" << requests.refusals
            << " requested_peak=" << requests.peak << " linked=4 published=" << mesher.builds
            << " retired=2 chunk_inline_bytes=" << sizeof(UChunk) << '\n';
}

void TestSynchronousBakedAndLegacyRefusal(
    cutum::UBlockRegistry &registry, bool baseline)
{
  using namespace cutum;
  const auto exercise = [&](bool legacy, size_t prefix) {
    UBlockWorld world;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.RebuildChunkImmediate(world, registry, coord);
    const auto *previous = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
    Expect(previous && cache.GetGreedyVertexCount(coord) == 24 && cache.GetPublishCount(coord) == 1,
           "baked fixture starts with a drawable prior mesh");
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    if (legacy)
    {
      settings.GreedyMeshing = false;
      cache.SetRenderSettings(settings);
    }
    cache.MarkDirtyPriority(coord);
    bool escaped = false;
    observation::Counts requests;
    {
      const observation::Scope observe(prefix);
      try
      {
        cache.RebuildChunkImmediate(world, registry, coord);
      }
      catch (const std::bad_alloc &)
      {
        escaped = true;
      }
      requests = observation::Snapshot();
    }
    const bool prior_intact =
        ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == previous &&
        cache.GetGreedyVertexCount(coord) == 24 && cache.GetPublishCount(coord) == 1;
    if (baseline)
      return std::tuple{requests, escaped, prior_intact};
    Expect(!escaped, "baked and legacy synchronous rebuilds survive allocation refusal");
    if (requests.refusals != 0)
    {
      Expect(prior_intact && cache.IsChunkMeshDirty(coord),
             "a refused baked or legacy commit preserves the prior drawable and exact retry");
      cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    }
    Expect(!cache.IsChunkMeshDirty(coord) &&
               (legacy ? !cache.HasGreedyMesh(coord) &&
                             ChunkMeshCaptureAdmissionTestAccess::LegacyInstanceCount(cache, coord) == 2
                       : cache.GetGreedyVertexCount(coord) == 48 && cache.GetPublishCount(coord) == 2),
           "the normal tick publishes the edited representation after recovery");
    return std::tuple{requests, escaped, prior_intact};
  };
  for (const bool legacy : {false, true})
  {
    const auto [ordinary, escaped, intact] = exercise(legacy, SIZE_MAX);
    Expect(!escaped && ordinary.attempts > 0, "ordinary synchronous build allocates backing");
    bool found_partial = false;
    for (size_t prefix = 0; prefix < ordinary.attempts; ++prefix)
    {
      const auto [requests, refused, old] = exercise(legacy, prefix);
      if (baseline && refused && !old)
      {
        std::cout << "sync_baked_legacy_baseline legacy=" << legacy << " prefix=" << prefix
                  << " refusals=" << requests.refusals << " prior_intact=0\n";
        found_partial = true;
        break;
      }
    }
    if (baseline)
      Expect(found_partial, "control must expose the original partial publication");
    else
      std::cout << "sync_baked_legacy_refusal legacy=" << legacy
                << " prefixes=" << ordinary.attempts << " requested_peak=" << ordinary.peak << '\n';
  }
}

void TestColdBakedAndLegacyAdmissionRefusal(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const bool legacy : {false, true})
  {
    UBlockWorld world;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.GreedyMeshing = !legacy;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    observation::Counts requests;
    {
      const observation::Scope allocation(0);
      cache.RebuildChunkImmediate(world, registry, coord);
      requests = observation::Snapshot();
    }
    Expect(requests.refusals > 0 && requests.peak == 0 && cache.IsChunkMeshDirty(coord) &&
               cache.GetDirtyCount() == 0 && !cache.HasGreedyMesh(coord) &&
               ChunkMeshCaptureAdmissionTestAccess::LegacyInstanceCount(cache, coord) == 0,
           "cold baked and legacy requests retain an exact resident admission without a partial mesh");
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 1, 1);
    Expect(tick.Completed == 1 && !cache.HasPendingDirty() &&
               (legacy ? ChunkMeshCaptureAdmissionTestAccess::LegacyInstanceCount(cache, coord) == 1
                       : cache.GetPublishCount(coord) == 1 && cache.GetGreedyVertexCount(coord) == 24),
           "normal scheduling publishes each cold representation once");
    std::cout << "sync_baked_legacy_cold legacy=" << legacy << " refusals=" << requests.refusals
              << " requested_peak=" << requests.peak << '\n';
  }
}

size_t TestCapturePolicyTransitionRefusal(cutum::UBlockRegistry &registry,
                                                bool toward_physical, size_t cutoff,
                                                bool baseline, bool with_worker)
{
  using namespace cutum;
  const auto old_mode = toward_physical ? LightingMode::Flat : LightingMode::Full;
  const auto new_mode = toward_physical ? LightingMode::Full : LightingMode::Flat;
  const glm::ivec3 pending(0), returned(2, 0, 0), dirty(4, 0, 0), worker(6, 0, 0);
  UBlockWorld world;
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(old_mode));
  for (const auto coord : {pending, returned, dirty, worker})
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  settings.Lighting = LightingMode::Full;
  cache.SetRenderSettings(settings);
  cache.SetPrepareRenderLightFn(
      [](uint64_t, const SectionGeometryRenderInputs &, const SectionRenderLightSnapshot &)
          -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
  const auto capture = ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
      cache, world, pending, cache.GetChunkMeshRevision(pending));
  auto &store = cache.GetCaptureStore();
  Expect(capture && store.Size() == 1, "transition starts with an old-policy capture");
  ChunkMeshCaptureAdmissionTestAccess::SeedCaptureTransition(cache, pending, returned, dirty);
  if (with_worker)
  {
    auto input = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, worker);
    Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
               cache, std::move(input), registry) &&
               ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache) == 1,
           "a real old-policy result is pending in the worker completion queue");
  }
  const auto generation = store.CapturePolicyGeneration();
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(new_mode));
  bool threw = false;
  observation::Counts counts;
  {
    const observation::Scope allocation(cutoff);
    try
    {
      cache.DrainAsyncMeshResults(world, registry, 0);
    }
    catch (const std::bad_alloc &)
    {
      threw = true;
    }
    counts = observation::Snapshot();
  }
  if (baseline)
  {
    Expect(threw && counts.refusals > 0 && store.Size() == 0 &&
               store.CapturePolicyGeneration() != generation &&
               ChunkMeshCaptureAdmissionTestAccess::RetainsCaptureTransition(cache, pending, returned, dirty),
           "baseline confirms policy and immutable capture changed before replacement admission");
    cache.DrainAsyncMeshResults(world, registry, 0);
    Expect(cache.GetDirtyCount() == 1,
           "baseline accepts a repeated request without admitting the stranded transition");
    std::cout << "capture_policy_transition_old_code policy_advanced=1 capture_lost=1 retry_missing=1\n";
    return counts.attempts;
  }
  if (cutoff != SIZE_MAX)
  {
    Expect(!threw && counts.refusals > 0 && store.Size() == 1 &&
               store.CapturePolicyGeneration() == generation &&
               ChunkMeshCaptureAdmissionTestAccess::RetainsCaptureTransition(cache, pending, returned, dirty),
           "allocation refusal preserves the capture generation and exact old owners");
    if (with_worker)
      Expect(ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache) == 1 &&
                 ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, worker, cache.GetChunkMeshRevision(worker)),
             "allocation refusal preserves the completed worker result and its active source");
    cache.DrainAsyncMeshResults(world, registry, 0);
  }
  Expect(!threw && store.CapturePolicyGeneration() != generation && store.Size() == 0 &&
             cache.GetPendingCaptureCount() == 0 && cache.GetDirtyCount() == (with_worker ? 4 : 3) &&
             cache.IsChunkMeshDirty(pending) && cache.IsChunkMeshDirty(returned) &&
             cache.IsChunkMeshDirty(dirty),
         "normal drain transfers each old owner to the new policy once");
  if (with_worker)
    Expect(ChunkMeshCaptureAdmissionTestAccess::TransitionWorkerResults(cache) == 0 &&
               cache.IsChunkMeshDirty(worker) && cache.GetPublishCount(worker) == 0,
           "transition retires the old worker result and keeps its replacement");
  cache.DrainAsyncMeshResults(world, registry, 0);
  Expect(cache.GetDirtyCount() == (with_worker ? 4 : 3), "same policy maintains a deduplicated backlog");
  if (cutoff == SIZE_MAX)
    std::cout << "capture_policy_storage toward_physical=" << toward_physical
              << " worker=" << with_worker << " requested_peak=" << counts.peak
              << " live_after=" << counts.live << '\n';
  return counts.attempts;
}

void TestSynchronousBakedFollowUpRefusal(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const bool evict : {false, true})
  {
    UBlockWorld world;
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    const glm::ivec3 coord(2, 0, -3);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    CountingPhysicalMesher mesher;
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.RebuildChunkImmediate(world, registry, coord);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    cache.MarkDirtyPriority(coord);
    int attempts = 0;
    int delivered = 0;
    bool refuse = true;
    std::optional<observation::Scope> allocation;
    cache.SetOnBoundaryOverlayPublishedFn([&](glm::ivec3 target, uint8_t) {
      Expect(target == coord && cache.GetPublishCount(coord) == 2 &&
                 cache.GetGreedyVertexCount(coord) == 48,
             "baked follow-up observes the complete replacement");
      ++attempts;
      if (refuse)
      {
        if (!allocation)
          allocation.emplace(0);
        ::operator delete(::operator new(67));
      }
      ++delivered;
    });
    cache.RebuildChunkImmediate(world, registry, coord);
    const auto *installed = ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord);
    for (int attempt = 1; attempt < 4; ++attempt)
      cache.DrainAsyncMeshResults(world, registry, 1);
    const auto requests = observation::Snapshot();
    allocation.reset();
    Expect(installed && requests.refusals == 4 && attempts == 4 && delivered == 0 &&
               cache.GetPublishCount(coord) == 2 && !cache.IsChunkMeshDirty(coord) &&
               cache.HasPendingAsyncMeshWork() && mesher.BuildsFor(coord) == 2,
           "persistent follow-up refusal keeps the installed mesh and no rebuild ticket");
    if (evict)
      cache.RemoveChunk(coord);
    refuse = false;
    cache.DrainAsyncMeshResults(world, registry, 1);
    Expect(!cache.HasPendingAsyncMeshWork() && mesher.BuildsFor(coord) == 2 &&
               delivered == (evict ? 0 : 1) &&
               (evict || (cache.GetPublishCount(coord) == 2 &&
                          ChunkMeshCaptureAdmissionTestAccess::SynchronousMeshVertices(cache, coord) == installed)),
           "recovery delivers the original notification once and eviction retires it");
    std::cout << "sync_baked_follow_up evict=" << evict << " refusals=" << requests.refusals
              << " delivered=" << delivered << " builds=" << mesher.BuildsFor(coord) << '\n';
  }
}

void TestGeometryLightQueueCapacity(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const auto result_credits_before =
      UPipelineAdmission::Get().ResultPendingBytes();
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetPrepareRenderLightFn(
      [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
         const SectionRenderLightSnapshot &light)
          -> std::shared_ptr<SectionRenderLightBinding>
      {
        return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
      });
  const auto schedule = [&](glm::ivec3 coord)
  {
    cache.SetMeshRebuildFocus(coord, 4, 1);
    cache.MarkDirtyPriority(coord);
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, coord, cache.GetChunkMeshRevision(coord))
               .has_value(),
           "bounded awaiting-field fixture captures actual source");
    Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0)
                       .Scheduled == 1 &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "bounded awaiting-field fixture completes actual mesh job");
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  };
  for (int n = 0; n < 33; ++n)
  {
    const glm::ivec3 coord(n * 3, 0, 0);
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(4), kStone);
    schedule(coord);
    if (cache.GetGeometryAwaitingLightCount() != std::min<size_t>(n + 1, 32))
    {
      std::cerr << "awaiting capacity n=" << n
                << " count=" << cache.GetGeometryAwaitingLightCount()
                << " bytes=" << cache.GetGeometryAwaitingLightBytes()
                << " builds=" << mesher.builds
                << " active=" << cache.HasInflightMeshBuild(coord)
                << " dirty=" << cache.IsChunkMeshDirty(coord) << '\n';
      UJobStageTrace::ForEachNewest(
          16,
          [](const JobStageSpan &span, void *)
          {
            std::cerr << "capacity lifecycle coord=" << span.cx << ','
                      << span.cy << ',' << span.cz << " job=" << span.job_id
                      << " stage=" << UJobStageTrace::StageName(span.stage)
                      << " terminal="
                      << UJobStageTrace::TerminalReasonName(
                             span.terminal_reason)
                      << '\n';
          },
          nullptr);
    }
    Expect(cache.GetGeometryAwaitingLightCount() ==
                   std::min<size_t>(n + 1, 32) &&
               cache.GetGeometryAwaitingLightBytes() <= 32u * 1024u * 1024u,
           "awaiting-field result count and retained payload stay bounded");
    Expect(cache.GetLastMeshSnapshotDeferStats().GeometryLightCapacityRefused == (n == 32),
           "only the refused 33rd mesh requests a streaming handoff");
  }
  const glm::ivec3 last(96, 0, 0);
  Expect(!cache.IsGeometryAwaitingLight(last) && cache.IsChunkMeshDirty(last),
         "full awaiting-field queue preserves the unadmitted geometry retry");
  cache.RemoveChunk({0, 0, 0});
  schedule(last);
  Expect(!cache.GetLastMeshSnapshotDeferStats().GeometryLightCapacityRefused,
         "a successful retry clears the previous capacity refusal");
  Expect(cache.IsGeometryAwaitingLight(last) &&
             cache.GetGeometryAwaitingLightCount() == 32,
         "eviction releases queue capacity for a waiting successor");
  {
    auto &store = cache.GetRenderDemandStore();
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    const auto *target = world.GetChunkManager().GetChunk(last);
    store.NoteDemand(last, cache.GetChunkMeshRevision(last),
                     target->GetLightFieldRevision(), 0, 1.0, epoch,
                     target->GetIncarnation());
    const auto drainRound = [&] {
      for (int i = 0; i < 32; ++i)
        Expect(!ChunkMeshCaptureAdmissionTestAccess::DrainAwaitingLight(cache, world, registry),
               "a light request cannot replace physical calculation proof");
    };
    cache.SetMeshRebuildFocus({0, 0, 0}, 4, 100);
    drainRound();
    Expect(!store.HasLightSampleDemand(last, epoch, 100),
           "out-of-focus retained geometry does not extend its light lease");
    cache.SetMeshRebuildFocus(last, 4, 101);
    drainRound();
    const auto leases = store.GetLightSampleQueueSize();
    Expect(store.HasLightSampleDemand(last, epoch, 109) &&
               !store.HasLightSampleDemand(last, epoch, 110),
           "current retained geometry requests a bounded light retry");
    cache.SetMeshRebuildFocus(last, 4, 102);
    drainRound();
    Expect(store.GetLightSampleQueueSize() == leases &&
               store.HasLightSampleDemand(last, epoch, 110) &&
               cache.GetGeometryAwaitingLightCount() == 32 &&
               !cache.GetPublishCount(last) && mesher.builds == 34,
           "light retry coalesces without duplicating or publishing geometry");
  }
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto field = UChunkRelightSnapshot::CaptureSections(world, spec, {last})
                         .Compute(registry);
  auto *chunk = world.GetChunkManager().GetChunk(last);
  Expect(field.inputs_complete && field.chunks.size() == 1,
         "last queued geometry obtains actual physical inputs");
  chunk->ReplaceComputedLightVolume(*field.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(
             field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "last queued geometry receives current physical proof");
  auto &demand = cache.GetRenderDemandStore();
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  demand.NoteDemand(last, cache.GetChunkMeshRevision(last),
                    chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                    chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(last, epoch, chunk->GetIncarnation(),
                                     chunk->GetLightFieldRevision(),
                                     chunk->GetBlockIdRevision());
  for (int tick = 0; tick < 8; ++tick)
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
  Expect(cache.GetPublishCount(last) == 1 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 31,
         "round-robin field admission cannot starve behind unready geometry");
  const auto notified =
      ChunkMeshCaptureAdmissionTestAccess::AwaitingLightBack(cache);
  const auto retained_bytes = cache.GetGeometryAwaitingLightBytes();
  Expect(cache.NotifyGeometryLightReady(notified),
         "an untrusted hint only addresses an existing retained result");
  cache.RebuildDirtyChunksWithStats(world, registry, 4, 0, false, 0);
  Expect(cache.GetPublishCount(notified) == 0 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 31 &&
             cache.GetGeometryAwaitingLightBytes() == retained_bytes,
         "a completion hint cannot publish without actual current field proof");
  const auto notified_field =
      UChunkRelightSnapshot::CaptureSections(world, spec, {notified})
          .Compute(registry);
  auto *notified_chunk = world.GetChunkManager().GetChunk(notified);
  Expect(notified_field.inputs_complete && notified_field.chunks.size() == 1,
         "completion hint fixture computes actual queued section field");
  notified_chunk->ReplaceComputedLightVolume(
      *notified_field.chunks[0].padded_light, true, true);
  Expect(world.RecordLightCalculation(
             notified_field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "completion hint fixture installs actual current provenance");
  demand.NoteDemand(notified, cache.GetChunkMeshRevision(notified),
                    notified_chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                    notified_chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(notified, epoch,
                                     notified_chunk->GetIncarnation(),
                                     notified_chunk->GetLightFieldRevision(),
                                     notified_chunk->GetBlockIdRevision());
  Expect(cache.NotifyGeometryLightReady(notified) &&
             cache.NotifyGeometryLightReady(notified),
         "field completion coalesces on one existing geometry owner");
  cache.RebuildDirtyChunksWithStats(world, registry, 4, 0, false, 0);
  Expect(cache.GetPublishCount(notified) == 1 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 30,
         "field completion services retained tail geometry in the next bounded "
         "drain");
  const auto fair =
      ChunkMeshCaptureAdmissionTestAccess::AwaitingLightBack(cache);
  const auto noisy =
      ChunkMeshCaptureAdmissionTestAccess::AwaitingLightFront(cache);
  Expect(fair != noisy, "fairness fixture has distinct actual retained owners");
  const auto fair_field =
      UChunkRelightSnapshot::CaptureSections(world, spec, {fair})
          .Compute(registry);
  auto *fair_chunk = world.GetChunkManager().GetChunk(fair);
  Expect(fair_field.inputs_complete && fair_field.chunks.size() == 1,
         "ordinary retained tail obtains actual physical light");
  fair_chunk->ReplaceComputedLightVolume(*fair_field.chunks[0].padded_light,
                                         true, true);
  Expect(world.RecordLightCalculation(
             fair_field, registry.GetDefinitionsCatalogSnapshot()) == 1,
         "ordinary retained tail installs current light proof");
  demand.NoteDemand(fair, cache.GetChunkMeshRevision(fair),
                    fair_chunk->GetLightFieldRevision(), 0, 1.0, epoch,
                    fair_chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(fair, epoch, fair_chunk->GetIncarnation(),
                                     fair_chunk->GetLightFieldRevision(),
                                     fair_chunk->GetBlockIdRevision());
  for (int tick = 0; tick < 64 && cache.GetPublishCount(fair) == 0; ++tick)
  {
    Expect(cache.NotifyGeometryLightReady(noisy),
           "repeated hint retains its existing owner");
    cache.RebuildDirtyChunksWithStats(world, registry, 1, 0, false, 0);
  }
  Expect(cache.GetPublishCount(fair) == 1 &&
             cache.GetPublishCount(noisy) == 0 && mesher.builds == 34 &&
             cache.GetGeometryAwaitingLightCount() == 29,
         "one-check drains preserve ordinary progress under repeated unready "
         "hints");
  cache.CancelAsyncMeshWork();
  Expect(cache.GetGeometryAwaitingLightCount() == 0 &&
             cache.GetGeometryAwaitingLightBytes() == 0 &&
             UPipelineAdmission::Get().ResultPendingBytes() ==
                 result_credits_before,
         "cancellation releases every retained result and capacity charge");
  Expect(!cache.NotifyGeometryLightReady(notified),
         "field completion cannot create a detached owner after cancellation");
}

} // namespace decor_mesh_test
