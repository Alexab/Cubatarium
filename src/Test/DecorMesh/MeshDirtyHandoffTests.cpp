#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

void
TestOverflowRetryWithNoDirtyAdmission(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetBlock({1, 2, 3}, kStone);
  UChunk &chunk = *world.GetChunkManager().GetChunk({0, 0, 0});
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        chunk.SetLightLocal({x, y, z}, 15, 0);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  cache.SetRenderSettings(settings);
  cache.RebuildAll(world, registry);
  const auto old_vertices = cache.GetGreedyVertexCount();
  Expect(old_vertices > 0, "retry fixture must have a visible predecessor");
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  world.SetBlock({6, 2, 3}, kStone);
  cache.MarkDirty({0, 0, 0});
  UPipelineAdmission::Get().SetResultCap(0);
  const auto scheduled =
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1);
  Expect(scheduled.Scheduled == 1, "schedule the remesh that will overflow");
  Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "overflow worker finishes");
  Expect(cache.GetMeshCompletedSize() == 0,
         "result budget rejection must exercise overflow");
  MeshWorkAdmission admission;
  admission.dirty_admit_budget = 0;
  cache.SetMeshWorkAdmission(admission);
  // Recovery of existing demand is not admission of a new edit. No new event
  // will arrive to repair a lit predecessor if overflow is silently forgotten.
  cache.RebuildDirtyChunksWithStats(world, registry, 0, 0);
  Expect(cache.GetDirtyCount() > 0 || cache.HasPendingAsyncMeshWork(),
         "overflow retry survives zero dirty admission with a visible "
         "predecessor");
  Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
         "retry worker finishes");
  UPipelineAdmission::Get().SetResultCap(128 * 1024 * 1024);
  for (int tick = 0; tick < 12; ++tick)
  {
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 8);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "retry converges");
  }
  Expect(cache.GetGreedyVertexCount() > old_vertices,
         "replacement eventually publishes");
  Expect(!cache.HasPendingDirty(), "retry leaves no orphan demand");
}

// A returning world can have a long queue of outer slices waiting on
// neighbors. A lower slice in the presentation ring still needs its first
// mesh, even when it misses the forward and rear reservations.
void TestEnterFirstMeshProgress(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Full));
  const glm::ivec3 target(4, -4, 3);
  world.SetBlock(target * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetKnownOpenSkyAbsentQuery([target](glm::ivec3 key) {
    return std::abs(key.x - target.x) + std::abs(key.y - target.y) +
               std::abs(key.z - target.z) == 1;
  });
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.Lighting = LightingMode::Full;
  cache.SetPrepareRenderLightFn([](uint64_t, const SectionGeometryRenderInputs &,
                                   const SectionRenderLightSnapshot &)
      -> std::shared_ptr<SectionRenderLightBinding> { return nullptr; });
  cache.SetRenderSettings(settings);
  cache.DrainPendingGpuMeshes(world, registry, 0, 0);
  cache.SetRenderDistanceChunks(4);
  cache.SetMeshRebuildFocus({0, 4, 0}, 5, 1);
  cache.SetMeshVerticalPriority(4, false);
  cache.SetMeshForwardBias(1.0f, {1, 0});
  cache.SetEnterGpuQuiesceDrain(true);
  cache.SetMeshSnapshotBudgetMs(1000);
  cache.SetMeshEmergeTotalBudgetMs(1000);
  MeshWorkAdmission admission;
  admission.enforce_schedule_lanes = true;
  admission.max_schedule = 16;
  admission.first_mesh_schedule = 16;
  admission.remesh_schedule = 1;
  cache.SetMeshWorkAdmission(admission);
  cache.MarkDirtyPriority(target);
  for (int z = -5; z <= 5; ++z)
    for (int x = -5; x <= 5; ++x)
      if (std::max(std::abs(x), std::abs(z)) == 5)
        for (int y = -2; y <= 5; ++y)
        {
          const glm::ivec3 key(x, y, z);
          world.SetBlock(key * CHUNK_SIZE + glm::ivec3(8), kStone);
          if (key == glm::ivec3(-5, 0, 0))
            cache.MarkDirty(key);
          else
            cache.MarkDirtyPriority(key);
        }
  Expect(cache.GetLiveDirtyFirstMeshCount() > UChunkDirtySet::OrderingVisits,
         "entry fixture has a large first-mesh queue");
  Expect(cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::PhysicalField,
         "entry fixture has a large physical first-mesh queue");
  const auto witness = ChunkMeshSnapshot::Capture(world, target, 1, nullptr, nullptr,
                                                  MeshLightInputs::PhysicalField);
  Expect(witness.boundaryOverlay.missingNeighborFaces == 0,
         "entry target has all geometry inputs");
  for (int tick = 0; tick < 32; ++tick)
  {
    auto stats = cache.RebuildDirtyChunksWithStats(world, registry, 8, 16, false, 0);
    if (cache.WasScheduledThisFrame(target))
    {
      Expect(stats.Scheduled == 1, "unresolved outer faces remain deferred");
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "entry worker completed");
      return;
    }
  }
  int32_t index = -1, size = 0;
  auto kind = cache.GetDirtyQueueTrace(target, index, size);
  std::cerr << "entry lane=" << int(kind) << " index=" << index << " size=" << size
            << " missing_neighbor=" << cache.GetLastMeshSnapshotDeferStats().MissingNeighborFaces
            << " first=" << cache.GetLastScheduleLaneFmN() << " remesh=" << cache.GetLastScheduleLaneRemeshN() << std::endl;
  Expect(false, "entry must schedule the ready bottom slice behind unresolved outer faces");
}

int TestMeshDispatchBound(cutum::UBlockRegistry &registry)
{
  TestEnterFirstMeshProgress(registry);
  using namespace cutum;
  UBlockWorld world;
  const auto farKey = [](int i) { return glm::ivec3(20 + i % 17, 0, i / 17); };
  const auto nearKey = [](int i) { return glm::ivec3(i % 9 - 4, 0, i / 9 - 4); };
  const std::array<glm::ivec3, 3> targets{{{6,0,1},{6,0,2},{6,0,3}}};
  const auto load = [&](glm::ivec3 key) {
    world.SetBlock(key * CHUNK_SIZE + glm::ivec3(1,2,3), kStone);
    auto &chunk = *world.GetChunkManager().GetChunk(key);
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
          chunk.SetLightLocal({x,y,z}, 15, 0);
  };
  for (int i = 0; i < 257; ++i) load(farKey(i));
  for (int i = 0; i < 72; ++i) load(nearKey(i));
  for (auto key : targets) load(key);
  bool passed = true;
  for (bool first : {true, false})
  {
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    cache.SetRenderSettings(settings);
    if (!first)
    {
      cache.RebuildAll(world, registry);
      for (auto key : targets)
        Expect(cache.HasDrawableGreedyMesh(key), "published remesh predecessor");
    }
    settings.AsyncMeshing = true;
    cache.SetRenderSettings(settings);
    cache.SetMeshRebuildFocus({0,0,0}, 6);
    const auto admit = [&](glm::ivec3 key) {
      if (first)
        cache.MarkDirtyPriority(key);
      else
      {
        cache.MarkDirty(key);
        Expect(cache.PrioritizeVisibleLightRepairRemesh(key), "priority repair admitted");
      }
    };
    for (int i = 0; i < 128; ++i) admit(farKey(i));
    for (auto key : targets) admit(key);
    for (int i = 128; i < 257; ++i) admit(farKey(i));
    Expect(cache.GetDirtyCount() == 260, "initial dispatch owners");
    std::array<int,3> service{};
    const int limit = first ? 18 : 36;
    for (int tick = 1; tick <= limit; ++tick)
    {
      admit(nearKey(2*tick-2));
      admit(nearKey(2*tick-1));
      const auto stats = cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "CPU worker completion");
      int hits = 0;
      for (size_t j = 0; j < targets.size(); ++j)
        if (cache.WasScheduledThisFrame(targets[j]))
        {
          ++hits;
          if (!service[j]) service[j] = tick;
        }
      const auto backing = cache.GetDirtyStorageSourceSnapshot();
      const auto &unified = backing.cells[static_cast<size_t>(ChunkDirtyStorageCell::UnifiedQueue)];
      passed &= unified.elements == 0;
      std::cerr << "D04 first=" << first << " tick=" << tick
                << " issued=" << stats.Scheduled << " hits=" << hits
                << " completed=" << cache.GetMeshCompletedSize()
                << " unified=" << unified.elements << " dirty=" << cache.GetDirtyCount() << " fm=" << cache.GetLiveDirtyFirstMeshCount()
                << std::endl;
      passed &= stats.Scheduled == 1 && hits <= 1 && cache.GetMeshCompletedSize() == 1 &&
                cache.GetDirtyCount() > UChunkDirtySet::OrderingVisits &&
                (first ? cache.GetLiveDirtyFirstMeshCount() == static_cast<int>(cache.GetDirtyCount())
                       : cache.GetLiveDirtyFirstMeshCount() == 0);
    }
    std::cerr << "D04 first=" << first << " service=" << service[0] << ","
              << service[1] << "," << service[2] << " limit=" << limit << std::endl;
    for (int tick : service)
      passed &= tick > 0 && tick <= limit;
  }
  return passed ? 0 : 3;
}

int TestGhostPruneBound()
{
  using namespace cutum;
  UBlockWorld world;
  for (int i = 0; i < 257; ++i)
    world.GetChunkManager().EnsureChunk({i, 0, 0});
  for (int i = 0; i < 512; ++i)
    world.GetChunkManager().EnsureChunk({1000 + i, 0, 0});
  for (const int cap : {24, 64})
  {
    for (int mode = 0; mode < 4; ++mode)
    {
      UChunkMeshCache cache;
      for (int i = 0; i < 257; ++i)
      {
        const glm::ivec3 key(i, 0, 0);
        if (mode == 0 || mode == 2 || (mode == 3 && i % 2))
          cache.MarkDirty(key);
        if (mode == 1 || mode == 2 || (mode == 3 && !(i % 2)))
          cache.RequestRemeshAfterApply(key);
      }
      const auto count = cache.GetDirtyCount();
      const auto after = cache.GetRemeshAfterApplyCount();
      int visits = -1;
      Expect(cache.PruneGhostDirty(world, 0, &visits) == 0 && visits == 0, "zero budget");
      Expect(cache.PruneGhostDirty(world, cap, &visits) == 0 && visits == cap,
             "all live checks consume budget");
      Expect(cache.GetDirtyCount() == count && cache.GetRemeshAfterApplyCount() == after,
             "both pending owners retained");
      const auto state = cache.GetDirtyStorageSourceSnapshot();
      const auto &view = state.cells[static_cast<size_t>(ChunkDirtyStorageCell::UnifiedQueue)];
      Expect(view.elements == 0 && (!count || !state.unified_current), "no unified copy");
      std::cerr << "D03 cap=" << cap << " mode=" << mode << " examined=" << visits
                << " unified=" << view.elements << " removed=0" << std::endl;
      Expect(cache.PruneGhostDirty(world, 514, &visits) == 0 && visits == 257,
             "overlapping owners consume only one visit");
      UBlockWorld absent;
      int calls = 0, removed = 0;
      while (removed < 257 && calls < (257 + cap - 1) / cap)
      {
        const int n = cache.PruneGhostDirty(absent, cap, &visits);
        Expect(n == visits && visits <= cap, "each absent coordinate retired once");
        removed += n;
        ++calls;
      }
      Expect(removed == 257 && !cache.GetDirtyCount() && !cache.GetRemeshAfterApplyCount(),
             "all absent work drains within first traversal");
    }
    UChunkMeshCache mixed;
    for (int i = 0; i < 256; ++i)
      mixed.MarkDirty({i, 0, 0});
    mixed.RequestRemeshAfterApply({999, 0, 0});
    const auto initial = ChunkMeshCaptureAdmissionTestAccess::AfterBuckets(mixed);
    for (int i = 0; i < 256; ++i)
    {
      for (int j = 0; j < 2; ++j)
      {
        const glm::ivec3 fresh(1000 + 2*i + j, 0, 0);
        mixed.MarkDirty(fresh);
        mixed.RequestRemeshAfterApply(fresh);
      }
      const glm::ivec3 anchor(255, 0, 0);
      mixed.ClearDirtyAndRemeshAfterApply(anchor);
      mixed.MarkDirty(anchor);
      mixed.RequestRemeshAfterApply(anchor);
      int visits = -1;
      mixed.PruneGhostDirty(world, cap, &visits);
      Expect(visits == cap, "live arrivals and anchor churn respect budget");
      if (i + 1 == (257 + cap - 1) / cap)
        Expect(!mixed.IsRemeshAfterApplyPending({999, 0, 0}), "oldest RAA not starved");
    }
    Expect(ChunkMeshCaptureAdmissionTestAccess::AfterBuckets(mixed) > initial &&
           mixed.GetDirtyCount() == 768 && mixed.GetRemeshAfterApplyCount() == 513,
           "natural rehash retains all live owners");
    UBlockWorld empty;
    int total = 0;
    for (int tick = 0; tick < (768 + cap - 1) / cap; ++tick)
      total += mixed.PruneGhostDirty(empty, cap);
    Expect(total == 768 && !mixed.GetDirtyCount() && !mixed.GetRemeshAfterApplyCount(),
           "post-churn population drains in one bounded traversal");
    mixed.MarkDirty({7, 0, 0});
    mixed.RequestRemeshAfterApply({7, 0, 0});
    mixed.MarkAllDirty();
    Expect(!mixed.GetDirtyCount() && !mixed.GetRemeshAfterApplyCount(), "reset clears both orders");
    mixed.MarkDirty({7, 0, 0});
    mixed.RequestRemeshAfterApply({7, 0, 0});
    Expect(mixed.PruneGhostDirty(empty, cap) == 1, "same key in successor epoch");
  }
  return 0;
}

std::size_t TestMeshDirtyHandoff(cutum::UBlockRegistry &registry,
                                        bool emerge, std::size_t refusal,
                                        std::size_t handoff_requests)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  UBlockWorld world;
  const glm::ivec3 coord(0, 0, 0);
  world.SetBlock({1, 2, 3}, kStone);
  UChunk &chunk = *world.GetChunkManager().GetChunk(coord);
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        chunk.SetLightLocal({x, y, z}, 15, 0);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  cache.SetRenderSettings(settings);
  cache.RebuildAll(world, registry);
  const auto old_vertices = cache.GetGreedyVertexCount();
  Expect(old_vertices > 0, "retry handoff fixture publishes its predecessor");
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  world.SetBlock({6, 2, 3}, kStone);
  cache.MarkDirty(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  UPipelineAdmission::Get().SetResultCap(0);
  Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 1).Scheduled == 1 &&
             cache.WaitForAsyncMeshIdleFor(5s) && cache.GetMeshCompletedSize() == 0 &&
             cache.GetDirtyCount() == 0 && cache.HasPendingAsyncMeshWork() &&
             ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision),
         "real worker leaves one exact retry behind the visible predecessor");
  UPipelineAdmission::Get().SetResultCap(128 * 1024 * 1024);
  MeshWorkAdmission admission;
  admission.dirty_admit_budget = 0;
  cache.SetMeshWorkAdmission(admission);
  const auto consume = [&] {
    if (emerge)
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    else
      cache.DrainAsyncMeshResults(world, registry, 0);
  };
  std::optional<observation::Scope> allocation;
  cache.SetChunkResidentFn([&](glm::ivec3 queried) {
    if (queried == coord && !allocation && cache.GetDirtyCount() == 0 &&
        ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision))
      allocation.emplace(refusal);
    return true;
  });
  bool threw = false;
  try { consume(); }
  catch (const std::bad_alloc &) { threw = true; }
  const auto measured = observation::Snapshot();
  const bool armed = allocation.has_value();
  allocation.reset();
  cache.SetChunkResidentFn({});
  const bool failed = refusal != SIZE_MAX;
  const bool handoff_failed = failed && refusal < handoff_requests;
  const bool pending = cache.HasPendingAsyncMeshWork();
  const bool source = ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision);
  std::cout << "mesh_dirty_handoff emerge=" << emerge << " failed=" << failed
            << " armed=" << armed << " attempts=" << measured.attempts
            << " refusals=" << measured.refusals << " threw=" << threw
            << " retry=" << pending << " source=" << source
            << " dirty=" << cache.GetDirtyCount() << std::endl;
  Expect(armed && !threw && (measured.refusals != 0) == failed &&
             pending == handoff_failed && source == handoff_failed &&
             cache.GetDirtyCount() == (handoff_failed ? 0u : 1u) &&
             cache.GetChunkMeshRevision(coord) == revision && cache.GetGreedyVertexCount() == old_vertices,
         "allocation refusal preserves the retry and source revision until the Dirty ticket exists");
  if (handoff_failed)
    consume();
  Expect(cache.GetDirtyCount() == 1 && !cache.HasPendingAsyncMeshWork(),
         "retry admission commits exactly one Dirty ticket");
  for (int tick = 0; tick < 12; ++tick)
  {
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 8);
    Expect(cache.WaitForAsyncMeshIdleFor(5s), "retry handoff successor reaches idle");
  }
  Expect(cache.GetGreedyVertexCount() > old_vertices && !cache.HasPendingDirty(),
         "retry handoff publishes the current mesh and releases its ticket");
  std::cout << "mesh_dirty_handoff_successor emerge=" << emerge << " failed=" << failed << " PASS\n";
  return measured.attempts;
}

std::size_t TestStaleMeshDirtyHandoff(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool emerge,
    std::size_t refusal, std::size_t handoff_requests)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  UBlockWorld world;
  const glm::ivec3 coord(-2, -3, -4);
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(1, 2, 3), kStone);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  const auto &chunk = *world.GetChunkManager().GetChunk(coord);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  cache.SetMeshRebuildFocus(coord, 4, 1);
  cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(coord);
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(coord, revision, chunk.GetLightFieldRevision(),
                    0, 1.0, epoch, chunk.GetIncarnation());
  demand.NoteLightCalculationSettled(coord, epoch, chunk.GetIncarnation(),
                                    chunk.GetLightFieldRevision(), chunk.GetBlockIdRevision());
  const auto schedule = [&] {
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world, coord, revision).has_value(),
           "stale mesh fixture captures actual current inputs");
    return cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0).Scheduled;
  };
  Expect(schedule() == 1 && cache.WaitForAsyncMeshIdleFor(5s) && cache.GetMeshCompletedSize() == 1,
         "real first mesh reaches the completed queue");
  ChunkMeshCaptureAdmissionTestAccess::AdvanceDeliveryEpoch(cache);
  cache.DrainAsyncMeshResults(world, registry, 1);
  Expect(cache.GetMeshCompletedSize() == 0 && cache.GetMeshDiscardedLateEpochCount() == 1 &&
             cache.InspectAsyncMeshStorage().discarded_count == 1 &&
             cache.HasPendingAsyncMeshWork() &&
             cache.GetDirtyCount() == 0 && cache.GetGreedyVertexCount() == 0,
         "stale first mesh retains one retry without publishing geometry");
  const bool captured_under_refusal = [&] {
    observation::Scope allocation(0);
    return ChunkMeshCaptureAdmissionTestAccess::SnapshotHasDiscardedRetry(cache);
  }();
  Expect(!captured_under_refusal && cache.InspectAsyncMeshStorage().discarded_count == 1,
         "receipt snapshot failure preserves the stale retry");

  MeshWorkAdmission admission;
  admission.dirty_admit_budget = 0;
  cache.SetMeshWorkAdmission(admission);
  const auto consume = [&] {
    if (emerge)
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
    else
      cache.DrainAsyncMeshResults(world, registry, 0);
  };
  std::optional<observation::Scope> allocation;
  cache.SetChunkResidentFn([&](glm::ivec3 queried) {
    if (queried == coord && !allocation && cache.GetDirtyCount() == 0 &&
        ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision))
      allocation.emplace(refusal);
    return true;
  });
  bool threw = false;
  try { consume(); }
  catch (const std::bad_alloc &) { threw = true; }
  const auto measured = observation::Snapshot();
  const bool armed = allocation.has_value();
  allocation.reset();
  cache.SetChunkResidentFn({});
  const bool refused = refusal != SIZE_MAX;
  const bool handoff_failed = refused && refusal < handoff_requests;
  const auto retries = cache.InspectAsyncMeshStorage().discarded_count;
  const bool source = ChunkMeshCaptureAdmissionTestAccess::TracksSource(cache, coord, revision);
  std::cout << "stale_mesh_dirty_handoff emerge=" << emerge << " armed=" << armed
            << " attempts=" << measured.attempts
            << " refusals=" << measured.refusals << " threw=" << threw << " retries=" << retries
            << " source=" << source << " dirty=" << cache.GetDirtyCount() << std::endl;
  Expect(armed && !threw && (measured.refusals != 0) == refused &&
             retries == (handoff_failed ? 1u : 0u) && source == handoff_failed &&
             cache.HasPendingAsyncMeshWork() == handoff_failed &&
             cache.GetChunkMeshRevision(coord) == revision &&
             cache.GetDirtyCount() == (handoff_failed ? 0u : 1u),
         "stale first mesh remains owned through refusal until exactly one Dirty ticket commits");
  if (handoff_failed)
    consume();
  Expect(cache.GetDirtyCount() == 1 && !cache.HasPendingAsyncMeshWork(),
         "stale retry transfers to one current Dirty owner");
  cache.SetMeshWorkAdmission(MeshWorkAdmission{});
  Expect(schedule() == 1 && cache.WaitForAsyncMeshIdleFor(5s),
         "stale mesh successor uses the actual worker");
  cache.DrainAsyncMeshResults(world, registry, 8);
  Expect(cache.GetPublishCount(coord) == 1 && cache.GetGreedyVertexCount() > 0 &&
             cache.IsPublishedMeshCurrentForInputs(coord, world) && !cache.HasPendingDirty(),
         "stale mesh retry publishes its current successor and retires");
  return measured.attempts;
}

void TestDirtyLaneAllocationRefusal()
{
  using namespace cutum;
  const glm::ivec3 coord(-2, -3, -4), neighbor(-2, -2, -4);
  for (const int transition : {0, 1, 2, 3})
  {
    const bool priority_lane = transition == 0 || transition == 2;
    const bool had_ticket = transition >= 2;
    const bool had_ray_remesh = transition == 1 || transition == 2;
    std::size_t failures = 0;
    for (; failures < 16; ++failures)
    {
      UChunkDirtySet dirty;
      dirty.MarkDirty(neighbor);
      if (transition == 2)
        dirty.MarkDirty(coord);
      if (transition == 3)
      {
        dirty.MarkDirtyPriority(coord);
        Expect(dirty.PrioritizeScreenRayFirstMesh(coord), "pin existing first mesh for demotion");
      }
      if (had_ray_remesh)
        Expect(dirty.PrioritizeScreenRayRemesh(coord), "pin existing or deferred remesh");
      dirty.AdvanceScheduleFrame();
      dirty.AdvanceScheduleFrame();
      const auto enter = [&] {
        if (priority_lane)
          dirty.MarkDirtyPriority(coord);
        else
          dirty.MarkDirty(coord, transition == 3);
      };
      bool refused = false;
      {
        observation::Scope allocation(failures);
        try { enter(); }
        catch (const std::bad_alloc &) { refused = true; }
      }
      if (refused)
      {
        Expect(dirty.GetCount() == (had_ticket ? 2u : 1u) &&
                   dirty.Contains(coord) == had_ticket &&
                   dirty.IsFirstMesh(coord) == (transition == 3) &&
                   dirty.IsScreenRayFirstMesh(coord) == (transition == 3) &&
                   dirty.IsScreenRayRemesh(coord) == had_ray_remesh &&
                   dirty.GetEnqueueAgeFrames(coord) == (had_ticket ? 2u : 0u) &&
                   dirty.CountWithinHorizontalRadius(coord, 0) == (had_ticket ? 2 : 1),
               "failed dirty lane insert preserves age, column count and repair pins");
        enter();
      }
      Expect(dirty.GetCount() == 2 && dirty.Contains(coord) && dirty.Contains(neighbor) &&
                 dirty.IsFirstMesh(coord) == priority_lane &&
                 dirty.CountWithinHorizontalRadius(coord, 0) == 2 &&
                 dirty.IsScreenRayRemesh(coord) == (transition == 1) &&
                 !dirty.IsScreenRayFirstMesh(coord) &&
                 dirty.GetEnqueueAgeFrames(coord) == (transition == 2 ? 2u : 0u),
             "retry commits the exact lane and age once");
      if (!refused)
        break;
    }
    Expect(failures > 0 && failures < 16, "observe each dirty lane allocation prefix");
    std::cout << "dirty_lane_allocation transition=" << transition << " refusals=" << failures
              << " exact=1 PASS\n";
  }
}

void TestOccludedMeshDependencyRepair(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  const glm::ivec3 center(0, -3, 0);
  // A solid section with six known, opaque face neighbors publishes a valid
  // zero-quad result. Opening a neighbor later must make its wall visible.
  for (int x = -1; x <= CHUNK_SIZE; ++x)
    for (int y = -49; y <= -32; ++y)
      for (int z = -1; z <= CHUNK_SIZE; ++z)
        world.SetBlock({x, y, z}, kStone);
  UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.MarkDirty(center);
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  Expect(cache.HasGreedyMesh(center) && !cache.HasDrawableGreedyMesh(center),
         "enclosed section publishes intentional zero-quad geometry");
  Expect(!cache.HasActiveBoundaryOverlay(center),
         "zero-quad regression must not rely on overlay debt");
  const glm::ivec3 opening(16, -40, 8);
  world.SetBlock(opening, BLOCK_AIR);
  cache.QueueMeshDependencyInvalidations(
      world, {UChunkManager::WorldToChunk(opening)}, "neighbor_geometry_edit");
  Expect(cache.HasPendingMeshDependencyInvalidation(center),
         "bulk dependency changes retain zero-quad section repair");
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  Expect(cache.HasDrawableGreedyMesh(center),
         "neighbor opening reveals previously occluded section wall");
  world.SetBlock(opening, kStone);
  cache.QueueMeshDependencyInvalidation(center);
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  Expect(!cache.HasDrawableGreedyMesh(center),
         "closing neighbor restores intentional zero-quad geometry");
  cache.QueueMeshDependencyInvalidation(center);
  Expect(cache.HasPendingMeshDependencyInvalidation(center),
         "single dependency entry point also retains zero-quad repair");
}

void TestPublicationRefreshesDrawRefs(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetBlock({4, 4, 4}, kStone);
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.RebuildAll(world, registry);
  const Frustum frustum{};
  const glm::mat4 view_projection(1.0f);
  const glm::vec3 eye(4.0f, 4.0f, 8.0f);
  cache.UpdateVisibleInstances(frustum, view_projection, eye);
  Expect(!cache.GetGreedyOpaqueCutoutRefs().empty(),
         "publication fixture must have a preceding live draw list");
  // A newly published material changes the draw ranges even when the same
  // section and GPU slot remain resident. There must be no timer during which
  // old ranges can be used with the replacement payload.
  world.SetBlock({6, 4, 4}, kFire);
  cache.MarkDirty({0, 0, 0});
  cache.RebuildDirtyChunksWithStats(world, registry, 100, 100);
  cache.UpdateVisibleInstances(frustum, view_projection, eye);
  Expect(CountGreedyVerticesForBlock(cache, cache.GetGreedyTransparentRefs(),
                                     kFire) > 0,
         "replacement publication immediately refreshes material draw refs");
}

void
TestScreenRayFirstPublication(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions,
                              int initial_lane)
{
  using namespace cutum;
  const glm::ivec3 root(-5, -3, 3);
  const glm::ivec3 focus(-3, -3, 3);
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(
      static_cast<uint64_t>(LightingMode::Full));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  world.SetBlock(root * CHUNK_SIZE + glm::ivec3(8), kStone);
  std::vector<glm::ivec3> unrelated;
  for (int x = -4; x <= -2; ++x)
    for (int z = 2; z <= 4; ++z)
      for (int y = -3; y <= 8; ++y)
      {
        const glm::ivec3 coord(x, y, z);
        unrelated.push_back(coord);
        world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
      }
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  RelightJobSpec spec;
  spec.min_world_y = world.GetVerticalProfile().MinY;
  spec.max_world_y = world.GetVerticalProfile().MaxY;
  const auto calculation =
      UChunkRelightSnapshot::CaptureSections(world, spec, {root})
          .Compute(registry);
  Expect(calculation.inputs_complete && calculation.chunks.size() == 1,
         "first-publication ray fixture computes actual physical light");
  auto *chunk = world.GetChunkManager().GetChunk(root);
  chunk->ReplaceComputedLightVolume(*calculation.chunks[0].padded_light, true,
                                    true);
  Expect(world.RecordLightCalculation(calculation, catalog) == 1,
         "first-publication ray fixture installs current field proof");
  CountingPhysicalMesher mesher;
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = true;
  settings.FrustumCulling = false;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshSnapshotBudgetMs(1000);
  cache.SetMeshEmergeTotalBudgetMs(1000);
  MeshWorkAdmission admission;
  admission.enforce_schedule_lanes = true;
  admission.max_schedule = 1;
  admission.first_mesh_schedule = 1;
  admission.remesh_schedule = 0;
  cache.SetMeshWorkAdmission(admission);
  cache.SetPrepareRenderLightFn(
      [](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
         const SectionRenderLightSnapshot &light)
          -> std::shared_ptr<SectionRenderLightBinding>
      {
        return std::make_shared<TestRenderLightBinding>(epoch, geometry, light);
      });
  if (initial_lane == 0)
    cache.MarkDirtyPriority(root);
  else
  {
    cache.MarkDirty(root);
    if (initial_lane == 2)
      Expect(cache.PrioritizeVisibleLightRepairRemesh(root),
             "first-publication fixture starts with priority remesh ownership");
  }
  // Streaming can enqueue this slice before the camera focus reaches it.
  cache.SetMeshRebuildFocus(focus, 4, 1);
  int32_t queue_index = -1, queue_size = 0;
  Expect(cache.GetDirtyQueueTrace(root, queue_index, queue_size) ==
             (initial_lane == 0 ? 1 : (initial_lane == 1 ? 3 : 2)),
         "first-publication fixture retains its actual pre-focus queue class");
  for (const auto coord : unrelated)
    cache.MarkDirtyPriority(coord);
  const auto revision = cache.GetChunkMeshRevision(root);
  const auto dirty_count = cache.GetDirtyCount();
  auto &demand = cache.GetRenderDemandStore();
  demand.NoteDemand(root, revision, chunk->GetLightFieldRevision(), 0, 1.0,
                    cache.GetCaptureStore().WorldEpoch(),
                    chunk->GetIncarnation());
  demand.NoteLightCalculationSettled(
      root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
      chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
  auto paused_admission = admission;
  paused_admission.max_schedule = 0;
  paused_admission.first_mesh_schedule = 0;
  cache.SetMeshWorkAdmission(paused_admission);
  Expect(cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0)
                     .Scheduled == 0 &&
             !cache.HasInflightMeshBuild(root),
         "zero FirstMesh quota leaves the existing queued witness unstarted");
  cache.SetMeshWorkAdmission(admission);
  const auto queue_age = cache.GetDirtyQueueAgeFrames(root);
  Expect(queue_age > 0, "ray witness fixture has a nonzero existing queue age");
  Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(cache, world,
                                                                 root, revision)
             .has_value(),
         "first-publication ray fixture captures actual current geometry");
  Expect(!cache.HasDrawableGreedyMesh(root) &&
             !cache.HasInflightMeshBuild(root),
         "first-publication ray witness has only an existing dirty owner");
  Expect(cache.PrioritizeScreenRayRepair(root),
         "screen-ray first-publication witness promotes its existing queued "
         "slice");
  Expect(cache.PrioritizeScreenRayRepair(root) &&
             cache.GetDirtyCount() == dirty_count &&
             cache.GetChunkMeshRevision(root) == revision &&
             cache.GetDirtyQueueAgeFrames(root) == queue_age &&
             cache.GetDirtyQueueTrace(root, queue_index, queue_size) == 1,
         "ray classification and duplicate hints preserve one owner, revision "
         "and age");
  const auto tick =
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
  Expect(tick.Scheduled == 1 && cache.HasInflightMeshBuild(root),
         "one bounded FirstMesh slot serves the exact ray slice before "
         "unrelated debt");
  for (int i = 0; i < 2000 && cache.GetPublishCount(root) == 0; ++i)
  {
    cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  Expect(mesher.builds == 1 && cache.GetPublishCount(root) == 1 &&
             cache.HasDrawableGreedyMesh(root) &&
             cache.GetPublishedRenderLightBinding(root) &&
             cache.GetMeshPublishRevs(root).geom_rev == revision,
         "ray-prioritized first publication uses one actual worker and current "
         "physical field");
  cache.RemoveChunk(root);
  Expect(!cache.HasScreenRayRepairPin(root) &&
             !cache.PrioritizeScreenRayRepair(root),
         "evicted first-publication witness cannot create a detached repair "
         "owner");
}

std::size_t TestMeshWorkerOverflow(
    cutum::UBlockRegistry &registry, const cutum::UBlockDefinitionStorage *definitions,
    std::size_t refusal, bool bounded, bool test_delivery)
{
  using namespace cutum;
  using namespace std::chrono_literals;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 older(2, 0, 0), incoming(3, 0, 0);
  world.SetBlock(older * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetBlock(incoming * CHUNK_SIZE + glm::ivec3(8), kStone);
  GatedPhysicalMesher mesher;
  mesher.Release();
  auto &credits = UPipelineAdmission::Get();
  const auto baseline_bytes = credits.ResultPendingBytes();
  std::optional<observation::Scope> allocation;
  UAsyncMeshBuilder builder(1);
  builder.SetMesher(&mesher);
  builder.SetCompletedCapacity(bounded ? 1 : 0);
  const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
    return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
        nullptr, nullptr, MeshLightInputs::PhysicalField), registry) && builder.WaitIdleFor(5s);
  };
  Expect(submit(older, 821) && builder.GetCompletedSize() == 1, "initial physical mesh ready");
  const auto one_result_bytes = credits.ResultPendingBytes();
  Expect(one_result_bytes > baseline_bytes, "ready mesh owns result credit");
  mesher.after_build = [&] {
    std::set_terminate([] {
      std::fputs("mesh_worker_overflow unexpected termination during allocation refusal\n", stderr);
      std::_Exit(18);
    });
    allocation.emplace(refusal);
  };
  Expect(submit(incoming, 822), "incoming mesh worker reaches idle");
  const auto measured = observation::Snapshot();
  Expect(allocation.has_value(), "incoming mesh allocation interval was armed");
  allocation.reset();
  mesher.after_build = {};
  std::cout << "mesh_worker_allocation_window requests=" << measured.attempts
            << " refusals=" << measured.refusals << std::endl;
  const bool failed = refusal != SIZE_MAX;
  const bool both = !bounded && !failed;
  const auto retained_coord = failed ? older : incoming;
  const auto retry_coord = failed ? incoming : older;
  Expect((measured.refusals != 0) == failed && builder.GetCompletedSize() == (both ? 2u : 1u) &&
             ((both && credits.ResultPendingBytes() > one_result_bytes) ||
              (!both && credits.ResultPendingBytes() == one_result_bytes)),
         "mesh publication preserves ready values and exact result credits");
  const auto retirement = builder.GetCompletedDiscardedOverflow();
  Expect(retirement == (bounded && !failed ? 1u : 0u), "only physical eviction is counted as overflow");
  {
    const auto ready = builder.DrainCompleted(2);
    Expect(ready.size() == (both ? 2u : 1u) && ready.back().coord == retained_coord &&
             ready.back().sourceRevision == (failed ? 821u : 822u) && !ready.back().batches.empty() &&
             (!both || (ready.front().coord == older && ready.front().sourceRevision == 821 &&
                        !ready.front().batches.empty())),
           "ready mesh contents survive publication or refusal in FIFO order");
  }
  Expect(credits.ResultPendingBytes() == baseline_bytes &&
             (!test_delivery || both || !observation::Snapshot().live),
         "delivered and retired meshes release their result backing and credits");
  // The measured worker phase can leave a new retry table node on older builds.
  // Test retrieval refusal on the current representation after ready values retire.
  if (test_delivery && !both)
  {
    bool retained = false;
    {
      observation::Scope fail(0);
      retained = builder.TakeOverflowCoords().empty() && builder.HasPendingWork();
    }
    Expect(retained, "refused retry delivery preserves the exact pending owner");
  }
  const auto retry = builder.TakeOverflowCoords();
  Expect((both ? retry.empty() : retry.size() == 1 && retry.front() == retry_coord) &&
             !builder.HasPendingWork(), "worker leaves one exact retry obligation");
  if (!both)
  {
    Expect(submit(retry.front(), 823), "retry reaches actual mesh worker");
    const auto successor = builder.DrainCompleted(1);
    Expect(successor.size() == 1 && successor.front().coord == retry_coord &&
               successor.front().sourceRevision == 823 && !successor.front().batches.empty(),
           "retry produces current physical geometry");
  }
  Expect(credits.ResultPendingBytes() == baseline_bytes && builder.TakeOverflowCoords().empty(),
         "retry and its credit retire exactly once");
  std::cout << "mesh_worker_overflow bounded=" << bounded << " failed=" << failed
            << " attempts=" << measured.attempts << " refusals=" << measured.refusals
            << " credit_restored=1 exact=1 PASS\n";
  return measured.attempts;
}

void TestCacheMeshRemovalLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool replaceBeforeDrain)
{
  using namespace cutum;
  bool retired_all = true;
  bool published_all = true;
  for (const bool column : {true, false})
    for (const bool completed : {false, true})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 root(0);
      world.SetBlock({8, 8, 8}, kStone);
      GatedPhysicalMesher mesher;
      if (completed) mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      const auto schedule = [&]() {
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, revision).has_value(),
               "cache eviction fixture captures exact target");
        const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(root),
               "cache eviction fixture owns exact actual worker");
      };
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(mesher.WaitEntered(), "cache eviction worker reaches gate");
      if (completed)
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "cache eviction completed job awaits apply");
      if (column) cache.RemoveColumn(root, 0, 0);
      else cache.RemoveChunk(root);
      const bool owner_retired = !cache.HasCpuMeshBuildInFlight(root);
      uint64_t successor = 0;
      if (replaceBeforeDrain)
      {
        const auto first = world.GetChunkManager().GetChunk(root)->GetIncarnation();
        world.GetChunkManager().RemoveChunk(root);
        world.SetBlock({12,8,8},kStone);
        Expect(world.GetChunkManager().GetChunk(root)->GetIncarnation() != first,
               "CPU replacement changes incarnation");
        cache.MarkDirtyPriority(root);
        successor = cache.GetChunkMeshRevision(root);
      }
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "cache eviction releases actual worker");
      cache.DrainAsyncMeshResults(world, registry, 8);
      cache.DrainAsyncMeshResults(world, registry, 8);
      if (replaceBeforeDrain)
      {
        Expect(owner_retired && cache.IsChunkMeshDirty(root) && !cache.HasInflightMeshBuild(root) &&
                   cache.GetPublishCount(root) == 0 && cache.GetChunkMeshRevision(root) == successor,
               "late result preserves successor demand");
        schedule();
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "CPU replacement worker");
        cache.DrainAsyncMeshResults(world, registry, 8);
        const bool current = cache.IsPublishedMeshCurrentForInputs(root,world) &&
            cache.GetPublishCount(root) == 1 && cache.GetChunkMeshRevision(root) == successor &&
            !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root);
        std::cout << "cpu_replacement column=" << column << " completed=" << completed
                  << " current=" << current << std::endl;
        Expect(current,"CPU replacement publishes once");
        continue;
      }
      const bool clean = owner_retired && !cache.IsChunkMeshDirty(root) &&
          !cache.HasInflightMeshBuild(root) && !cache.HasDrawableGreedyMesh(root);
      retired_all = retired_all && clean;
      std::cout << "cache_mesh_removal column=" << column << " completed=" << completed
                << " owner_retired=" << owner_retired << " clean=" << clean << '\n';
      world.SetBlock({12, 8, 8}, kStone);
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "fresh cache demand completes actual worker after eviction");
      cache.DrainAsyncMeshResults(world, registry, 8);
      std::cout << "cache_remove_successor drawable=" << cache.HasDrawableGreedyMesh(root)
                << " current=" << cache.IsPublishedMeshCurrentForInputs(root, world)
                << " publications=" << cache.GetPublishCount(root)
                << " dirty=" << cache.IsChunkMeshDirty(root)
                << " active=" << cache.HasInflightMeshBuild(root)
                << " stale=" << cache.GetMeshApplyStaleCount()
                << " stale_rev=" << cache.GetMeshApplyStaleRevCount()
                << " no_active=" << cache.GetMeshApplyDropNoActiveCount() << '\n';
      published_all = published_all && cache.HasDrawableGreedyMesh(root) &&
                      cache.IsPublishedMeshCurrentForInputs(root, world);
    }
  Expect(retired_all, "cache removal retires exact CPU work without resurrecting dirty demand");
  Expect(published_all, "fresh cache demand after eviction publishes current geometry");
}

void TestCacheMeshCancellationLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool retired_all = true;
  bool published_all = true;
  for (const bool keep_dirty : {false, true})
    for (const bool completed : {false, true})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 root(0);
      world.SetBlock({8, 8, 8}, kStone);
      GatedPhysicalMesher mesher;
      if (completed) mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMesherBackend(&mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      const auto schedule = [&]() {
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, revision).has_value(),
               "cache eviction fixture captures exact target");
        const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(root),
               "cache eviction fixture owns exact actual worker");
      };
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(mesher.WaitEntered(), "cache eviction worker reaches gate");
      if (completed)
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "cache eviction completed job awaits apply");
      if (keep_dirty) cache.CancelAsyncInFlightKeepDirty();
      else cache.CancelAsyncMeshWork();
      // Advance a real cache tick so old ScheduledThisFrame cannot hide a late retry.
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      const bool owner_retired = !cache.HasCpuMeshBuildInFlight(root);
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "cache eviction releases actual worker");
      cache.DrainAsyncMeshResults(world, registry, 8);
      cache.DrainAsyncMeshResults(world, registry, 8);
      const bool clean = owner_retired && cache.IsChunkMeshDirty(root) == keep_dirty &&
          !cache.HasInflightMeshBuild(root) && !cache.HasDrawableGreedyMesh(root);
      retired_all = retired_all && clean;
      std::cout << "cache_mesh_cancellation keep_dirty=" << keep_dirty << " completed=" << completed
                << " owner_retired=" << owner_retired << " clean=" << clean << '\n';
      if (!keep_dirty)
      {
        world.SetBlock({12, 8, 8}, kStone);
        cache.MarkDirtyPriority(root);
      } // KeepDirty successor must consume returned debt without new ingress.
      schedule();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "fresh cache demand completes actual worker after eviction");
      cache.DrainAsyncMeshResults(world, registry, 8);
      std::cout << "cache_cancel_successor drawable=" << cache.HasDrawableGreedyMesh(root)
                << " current=" << cache.IsPublishedMeshCurrentForInputs(root, world)
                << " publications=" << cache.GetPublishCount(root)
                << " dirty=" << cache.IsChunkMeshDirty(root)
                << " active=" << cache.HasInflightMeshBuild(root)
                << " stale=" << cache.GetMeshApplyStaleCount()
                << " stale_rev=" << cache.GetMeshApplyStaleRevCount()
                << " no_active=" << cache.GetMeshApplyDropNoActiveCount() << '\n';
      published_all = published_all && cache.HasDrawableGreedyMesh(root) &&
                      cache.IsPublishedMeshCurrentForInputs(root, world);
    }
  Expect(retired_all, "cache cancellation preserves only the explicitly transferred dirty obligation");
  Expect(published_all, "cache cancellation successor publishes current geometry without invented debt");
}

bool TestSameFrameDirtyCoalescing(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool all = true;
  for (int mode = 0; mode < 5; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({8, 8, 8}, kStone);
    const glm::ivec3 root(0);
    GatedPhysicalMesher mesher;
    if (mode != 3) mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetRepairGuardWorld(&world);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    const auto schedule = [&](int budget = 1) {
      UFlatLightingPipeline flat;
      flat.FillAllLoadedChunks(world);
      const auto *chunk = world.GetChunkManager().GetChunk(root);
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
          0, 1.0, epoch, chunk->GetIncarnation());
      cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
          chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                 cache, world, root, revision).has_value(), "coalescing fixture captures current inputs");
      return cache.RebuildDirtyChunksWithStats(world, registry, 0, budget, false, 0).Scheduled;
    };
    cache.MarkDirtyPriority(root);
    Expect(schedule() == 1 && mesher.WaitEntered(), "coalescing first job reaches actual worker");
    const auto initial_request = cache.GetChunkMeshRevision(root);
    if (mode != 3)
    {
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "coalescing predecessor computes");
      cache.DrainAsyncMeshResults(world, registry, 8);
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world), "coalescing predecessor actually publishes current inputs");
    }
    world.SetBlock({12, 8, 8}, kStone);
    for (int hint = 0; hint < 6; ++hint)
    {
      if (mode == 0 || (mode == 2 && hint % 2 == 0)) cache.MarkDirty(root);
      else cache.MarkDirtyPriority(root);
    }
    if (mode == 3)
    {
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "active coalescing predecessor retires behind barrier");
      cache.DrainAsyncMeshResults(world, registry, 8);
    }
    const bool retained = cache.IsChunkMeshDirty(root) && !cache.HasCpuMeshBuildInFlight(root) &&
        !cache.HasInflightMeshBuild(root) && cache.GetDirtyCount() == 1;
    const bool revision_ok = cache.GetChunkMeshRevision(root) == initial_request + (mode == 3 ? 0 : 1);
    bool zero_retained = true;
    if (mode == 4)
    {
      MeshWorkAdmission zero;
      zero.enforce_schedule_lanes = true;
      zero.first_mesh_schedule = 1;
      zero.remesh_schedule = 0;
      cache.SetMeshWorkAdmission(zero);
      for (int tick = 0; tick < 2; ++tick)
      {
        const auto admitted = schedule();
        zero_retained = zero_retained && admitted == 0 && mesher.builds == 1 &&
            (cache.IsChunkMeshDirty(root) || cache.IsRemeshDeferred(root)) &&
            cache.GetChunkMeshRevision(root) == initial_request + 1;
      }
      cache.SetMeshWorkAdmission(MeshWorkAdmission{});
      std::cout << "baked_zero_quota retained=" << zero_retained << '\n';
    }
    auto retry_scheduled = schedule();
    const bool budget_retained = retry_scheduled == 1 || cache.IsChunkMeshDirty(root) ||
                                 cache.IsRemeshDeferred(root);
    if (retry_scheduled == 0 && budget_retained)
      retry_scheduled = schedule(8); // Lift admission only; do not create new dirty demand.
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "coalesced current successor computes");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const bool current = retry_scheduled == 1 && cache.IsPublishedMeshCurrentForInputs(root, world) &&
        mesher.builds == 2 && cache.GetPublishCount(root) == (mode == 3 ? 1u : 2u);
    std::cout << "same_frame_publish mode=" << mode << " scheduled=" << retry_scheduled
              << " inputs_current=" << cache.IsPublishedMeshCurrentForInputs(root, world)
              << " builds=" << mesher.builds << " publications=" << cache.GetPublishCount(root)
              << " dirty=" << cache.IsChunkMeshDirty(root) << '\n';
    const auto publications = cache.GetPublishCount(root);
    for (int hint = 0; hint < 6; ++hint)
      cache.MarkDirtyPriority(root, MeshRevisionBumpReason::PriorityWorldCoreRepair);
    const bool no_op = !cache.IsChunkMeshDirty(root) && !cache.HasInflightMeshBuild(root) &&
        cache.GetPublishCount(root) == publications && mesher.builds == 2;
    std::cout << "same_frame_dirty mode=" << mode << " retained=" << retained
              << " revision=" << revision_ok << " budget_retained=" << budget_retained << " current=" << current << " no_op=" << no_op << '\n';
    all = all && retained && revision_ok && zero_retained && budget_retained && current && no_op;
  }
  return all;
}

bool TestDeferredRemeshRetirement(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool all = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetBlock({8, 8, 8}, kStone);
    const glm::ivec3 root(0);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetRepairGuardWorld(&world);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    const auto schedule = [&]() {
      UFlatLightingPipeline flat;
      flat.FillAllLoadedChunks(world);
      const auto *chunk = world.GetChunkManager().GetChunk(root);
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto epoch = cache.GetCaptureStore().WorldEpoch();
      cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
          0, 1.0, epoch, chunk->GetIncarnation());
      cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
          chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                 cache, world, root, revision).has_value(), "deferred fixture captures actual current inputs");
      const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 8, false, 0);
      Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "deferred fixture computes exactly one actual job");
      cache.DrainAsyncMeshResults(world, registry, 8);
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
             "deferred fixture publishes actual current geometry");
    };
    cache.MarkDirtyPriority(root);
    schedule();
    world.SetBlock({12, 8, 8}, kStone);
    cache.MarkDirty(root);
    const auto request = cache.GetChunkMeshRevision(root);
    // Exact existing producer transfer, isolated from quota-selection policy.
    for (int duplicate = 0; duplicate < 6; ++duplicate)
      ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, root);
    Expect(cache.GetRemeshDeferredCount() == 1 && cache.IsRemeshDeferred(root) &&
               !cache.IsChunkMeshDirty(root) && cache.GetChunkMeshRevision(root) == request,
           "deferred transfer coalesces one exact existing obligation");
    if (mode == 1) cache.RemoveChunk(root);
    if (mode == 2) cache.RemoveColumn(root, 0, 0);
    if (mode == 3) cache.MarkAllDirty();
    if (mode == 1 || mode == 2) world.GetChunkManager().RemoveChunk(root);
    const bool cleared = mode == 0 || cache.GetRemeshDeferredCount() == 0;
    cache.BeginHoleQueryFrame({1, 0, 0});
    const bool outcome = cleared && !cache.IsRemeshDeferred(root) &&
        cache.IsChunkMeshDirty(root) == (mode == 0);
    std::cout << "deferred_remesh mode=" << mode << " cleared=" << cleared
              << " outcome=" << outcome << '\n';
    all = all && outcome;
    if (!outcome) continue; // Preserve failed retirement evidence; never repair it with fresh ingress.
    if (mode != 0)
    {
      world.SetBlock({8, 8, 8}, kStone);
      cache.MarkDirtyPriority(root);
    }
    schedule(); // mode0 consumes the returned existing request, without MarkDirty.
    all = all && mesher.builds == 2 && cache.GetRemeshDeferredCount() == 0 &&
        (mode != 0 || cache.GetChunkMeshRevision(root) == request);
  }
  return all;
}

bool TestDeferredRemeshCapacity(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions, bool rotate)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  std::vector<glm::ivec3> coords;
  for (int i = 0; i < 257; ++i)
  {
    coords.emplace_back(i * 2, 0, 0);
    world.SetBlock(coords.back() * CHUNK_SIZE + glm::ivec3(8), kStone);
  }
  GatedPhysicalMesher mesher;
  mesher.Release();
  UChunkMeshCache cache;
  auto settings = MakeFrustumMeshSettings();
  settings.AsyncMeshing = false;
  settings.FrustumCulling = false;
  settings.Lighting = LightingMode::Flat;
  cache.SetRenderSettings(settings);
  UFlatLightingPipeline flat;
  flat.FillAllLoadedChunks(world);
  for (const auto coord : coords)
  {
    cache.RebuildChunkImmediate(world, registry, coord);
    Expect(cache.HasDrawableGreedyMesh(coord), "deferred capacity fixture publishes real predecessor");
    world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(12, 8, 8), kStone);
    cache.MarkDirty(coord);
  }
  for (const auto coord : coords)
    ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coord);
  for (int duplicate = 0; duplicate < 6; ++duplicate)
    ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coords.back());
  unsigned owned = 0;
  for (const auto coord : coords)
    owned += cache.IsChunkMeshDirty(coord) || cache.IsRemeshDeferred(coord);
  const bool preserved = cache.GetRemeshDeferredCount() <= 256 && owned == 257;
  std::cout << "deferred_capacity parked=" << cache.GetRemeshDeferredCount()
            << " owned=" << owned << " preserved=" << preserved << '\n';
  if (!preserved) return false; // Never rescue an evicted obligation with new ingress.
  std::vector<uint64_t> revisions;
  std::vector<glm::ivec3> targets;
  if (rotate)
  {
    for (const auto coord : coords)
      revisions.push_back(cache.GetChunkMeshRevision(coord));
    const auto verify = [&](size_t parked) {
      Expect(cache.GetRemeshDeferredCount() == static_cast<int>(parked) &&
                 cache.GetDirtyCount() == coords.size() - parked,
             "bounded remesh ownership counts");
      for (size_t i = 0; i < coords.size(); ++i)
        Expect(cache.IsChunkMeshDirty(coords[i]) != cache.IsRemeshDeferred(coords[i]) &&
                   cache.GetChunkMeshRevision(coords[i]) == revisions[i],
               "exactly one original owner under pressure");
    };
    verify(256);
    cache.BeginHoleQueryFrame({-2, 0, 0});
    verify(192);
    // Give the refused tail the first available slot. Rotate the next
    // 63 obligations through the wrap point without manufacturing demand.
    for (int repeat = 0; repeat < 6; ++repeat)
      ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coords.back());
    verify(193);
    Expect(cache.IsRemeshDeferred(coords.back()), "previously refused tail admitted");
    for (int i = 1; i < 64; ++i)
      ChunkMeshCaptureAdmissionTestAccess::ParkExistingRemesh(cache, coords[i]);
    verify(256);
    int turns = 0;
    for (int left = 256; left > 0; )
    {
      cache.BeginHoleQueryFrame({++turns, 0, 0});
      left -= std::max(1, left / 4);
      verify(left);
    }
    std::cout << "pressure_wrap tail=1 exclusive=257 turns=" << turns
              << " returned=" << cache.GetDirtyCount() << std::endl;
    targets = coords;
  }
  else
  {
    targets = {coords.front(), coords.back()};
    // Explicitly retire the middle requests; isolate head and the over-cap tail
    // for actual execution without unrelated scheduler fairness assumptions.
    for (std::size_t i = 1; i + 1 < coords.size(); ++i)
    {
      cache.RemoveColumn(coords[i], 0, 0);
      world.GetChunkManager().RemoveChunk(coords[i]);
    }
  }
  settings.AsyncMeshing = true;
  cache.SetRenderSettings(settings);
  cache.SetMesherBackend(&mesher);
  cache.SetMeshScheduleMaxHorizontalDist(0);
  cache.SetMeshScheduleOverflowPerFrame(0);
  MeshWorkAdmission admission;
  admission.enforce_schedule_lanes = true;
  admission.first_mesh_schedule = 0;
  admission.remesh_schedule = 1;
  cache.SetMeshWorkAdmission(admission);
  cache.BeginHoleQueryFrame({1, 0, 0});
  if (rotate) flat.FillAllLoadedChunks(world);
  size_t completed = 0;
  for (const auto coord : targets)
  {
    const auto request = cache.GetChunkMeshRevision(coord);
    Expect(cache.IsChunkMeshDirty(coord), "capacity request remains executable without new MarkDirty");
    cache.SetMeshRebuildFocus(coord, 1, rotate ? completed + 2 : 2);
    if (!rotate) flat.FillAllLoadedChunks(world);
    const auto *chunk = world.GetChunkManager().GetChunk(coord);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(coord, request, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(coord, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, coord, request).has_value(), "capacity edge captures actual current geometry");
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(coord) &&
               cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
           "capacity edge owns exact actual current worker");
    cache.DrainAsyncMeshResults(world, registry, 8);
    Expect(cache.IsPublishedMeshCurrentForInputs(coord, world) &&
               cache.GetChunkMeshRevision(coord) == request && cache.GetPublishCount(coord) == 2,
           "capacity head and tail publish current inputs without replacing their request");
    ++completed;
  }
  const bool complete = mesher.builds == targets.size() && cache.GetRemeshDeferredCount() == 0 &&
      !cache.HasPendingDirty();
  if (rotate)
  {
    for (size_t i = 0; i < coords.size(); ++i)
      Expect(cache.GetChunkMeshRevision(coords[i]) == revisions[i] &&
                 cache.GetPublishCount(coords[i]) == 2 &&
                 cache.IsPublishedMeshCurrentForInputs(coords[i], world) &&
                 !cache.IsRemeshAfterApplyPending(coords[i]) &&
                 !cache.HasInflightMeshBuild(coords[i]),
             "all returned sections current without a successor request");
    const bool settled = complete && !cache.HasPendingAsyncMeshWork() && !mesher.timed_out;
    std::cout << "pressure_publish completed=" << completed << " builds=" << mesher.builds
              << " dirty=" << cache.GetDirtyCount() << " settled=" << settled << std::endl;
    return settled;
  }
  std::cout << "deferred_capacity edge_publications=" << mesher.builds << " complete=" << complete << '\n';
  return complete;
}

bool TestRetryReceiptAndRealRaa(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool all = true;
  for (const bool main_tick : {false, true})
    for (const bool genuine_edit : {false, true})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.SetBlock({8, 8, 8}, kStone);
      const glm::ivec3 root(0);
      GatedPhysicalMesher rejected_mesher, current_mesher;
      rejected_mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetRepairGuardWorld(&world);
      cache.SetMesherBackend(&rejected_mesher);
      cache.SetMeshRebuildFocus(root, 4, 1);
      const auto capture = [&]() {
        UFlatLightingPipeline flat;
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        return ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
      };
      cache.MarkDirtyPriority(root);
      auto input = capture();
      Expect(cache.GetCaptureStore().TryCommit(root, input.sourceRevision,
                 cache.GetCaptureStore().WorldEpoch(), input, nullptr), "retry fixture commits valid captured input");
      UPipelineAdmission::Get().SetResultCap(0);
      const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
      Expect(tick.Scheduled == 1 && cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "old actual CPU job creates result-rejection receipt");
      UPipelineAdmission::Get().SetResultCap(128 * 1024 * 1024);
      Expect(cache.GetMeshCompletedSize() == 0 && !cache.HasCpuMeshBuildInFlight(root),
             "failed old result has no executable CPU owner before reissue");
      world.SetBlock({12, 8, 8}, kStone);
      cache.InvalidateInFlightMeshBuild(root);
      cache.SetMesherBackend(&current_mesher);
      Expect(ChunkMeshCaptureAdmissionTestAccess::AdmitCpuThenAdvanceReceiptFrame(
                 cache, capture(), registry) && current_mesher.WaitEntered(),
             "newer actual CPU job owns target before old receipt consumption");
      const auto current_request = cache.GetInflightSourceRevision(root);
      if (main_tick) cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      else cache.DrainAsyncMeshResults(world, registry, 0);
      const bool coalesced = cache.HasCpuMeshBuildInFlight(root) &&
          cache.GetInflightSourceRevision(root) == current_request &&
          !cache.IsChunkMeshDirty(root) && !cache.IsRemeshAfterApplyPending(root);
      if (genuine_edit)
      {
        world.SetBlock({8, 8, 12}, kStone);
        for (int duplicate = 0; duplicate < 6; ++duplicate) cache.MarkDirty(root);
      }
      const bool real_debt = !genuine_edit || cache.IsRemeshAfterApplyPending(root);
      current_mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !current_mesher.timed_out,
             "current worker exits behind explicit mutation barrier");
      cache.DrainAsyncMeshResults(world, registry, 8);
      bool current = false;
      if (genuine_edit)
      {
        const bool returned = cache.IsChunkMeshDirty(root);
        auto latest = capture();
        Expect(cache.GetCaptureStore().TryCommit(root, latest.sourceRevision,
                   cache.GetCaptureStore().WorldEpoch(), latest, nullptr),
               "real RAA follow-up captures latest geometry");
        const auto retry = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "real RAA current follow-up computes");
        cache.DrainAsyncMeshResults(world, registry, 8);
        current = returned && retry.Scheduled == 1 && current_mesher.builds == 2;
      }
      else current = current_mesher.builds == 1;
      current = current && cache.IsPublishedMeshCurrentForInputs(root, world) &&
          !cache.HasPendingDirty() && !cache.IsRemeshAfterApplyPending(root);
      std::cout << "retry_raa main=" << main_tick << " edit=" << genuine_edit
                << " coalesced=" << coalesced << " real_debt=" << real_debt
                << " current=" << current << " builds=" << current_mesher.builds << '\n';
      all = all && coalesced && real_debt && current;
    }
  return all;
}

bool TestMeshAdmissionOwnerLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  const auto reset = [&]() {
    credits.SetWorkSlotCap(8);
    credits.SetSnapshotCap(96 * 1024 * 1024);
    credits.SetResultCap(128 * 1024 * 1024);
  };
  reset();
  bool all = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 target(2, 0, 0), other(3, 0, 0);
    for (auto coord : {target, other}) world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    if (mode != 2) mesher.Release();
    UAsyncMeshBuilder builder(1);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(4);
    MeshBuilderAdmissionTestAccess::LimitPool(builder);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.EnqueueDetailed(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    if (mode == 2)
    {
      Expect(submit(target, 930) == MeshEnqueueResult::Accepted && mesher.WaitEntered() &&
                 submit(other, 932) == MeshEnqueueResult::Accepted,
             "worker refusal fixture has exact running owner and full queued slot");
    }
    const auto snapshots = credits.SnapshotPendingBytes();
    const auto slots = credits.WorkSlotsInUse();
    const auto results = credits.ResultPendingBytes();
    if (mode == 0) credits.SetWorkSlotCap(0);
    if (mode == 1) credits.SetSnapshotCap(0);
    if (mode == 3) credits.SetResultCap(0);
    const auto outcome = submit(target, 931);
    const auto expected = mode == 0 ? MeshEnqueueResult::WorkSlotRejected :
        mode == 1 ? MeshEnqueueResult::SnapshotBudgetRejected :
        mode == 2 ? MeshEnqueueResult::WorkerPoolRejected : MeshEnqueueResult::Accepted;
    bool good = outcome == expected;
    if (mode != 3)
      good = good && credits.SnapshotPendingBytes() == snapshots &&
          credits.WorkSlotsInUse() == slots && credits.ResultPendingBytes() == results &&
          builder.IsInFlight(target) == (mode == 2);
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "admission fixture workers retire behind bounded barrier");
    reset();
    auto completed = builder.DrainCompleted(4);
    if (mode == 2)
      good = good && std::any_of(completed.begin(), completed.end(), [](const auto &r) {
        return r.sourceRevision == 930;
      });
    const auto retry = builder.TakeOverflowCoords();
    good = good && (mode == 3 ? retry.size() == 1 && retry[0] == target : retry.empty());
    completed.clear();
    good = good && credits.SnapshotPendingBytes() == 0 && credits.WorkSlotsInUse() == 0 &&
        credits.ResultPendingBytes() == 0;
    world.SetBlock(target * CHUNK_SIZE + glm::ivec3(12, 8, 8), kStone);
    Expect(submit(target, 933) == MeshEnqueueResult::Accepted &&
               builder.WaitIdleFor(std::chrono::seconds(5)),
           "post-refusal current demand reaches actual worker");
    auto current = builder.DrainCompleted(1);
    std::size_t indices = 0;
    if (current.size() == 1)
      for (const auto &batch : current[0].batches) indices += batch.indices.size();
    good = good && current.size() == 1 && current[0].sourceRevision == 933 && indices > 36;
    std::cout << "mesh_admission_owner mode=" << mode << " outcome=" << static_cast<int>(outcome)
              << " good=" << good << '\n';
    all = all && good;
  }
  reset();
  return all;
}

bool TestCacheMeshAdmissionDebt(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  auto &credits = UPipelineAdmission::Get();
  bool all = true;
  for (int mode = 0; mode < 3; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 root(0);
    world.SetBlock({8, 8, 8}, kStone);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.AsyncMeshing = true;
    settings.FrustumCulling = false;
    settings.Lighting = LightingMode::Flat;
    cache.SetRenderSettings(settings);
    cache.SetMesherBackend(&mesher);
    cache.SetMeshRebuildFocus(root, 4, 1);
    UFlatLightingPipeline flat;
    flat.FillAllLoadedChunks(world);
    cache.MarkDirtyPriority(root);
    const auto revision = cache.GetChunkMeshRevision(root);
    const auto *chunk = world.GetChunkManager().GetChunk(root);
    const auto epoch = cache.GetCaptureStore().WorldEpoch();
    cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
        0, 1.0, epoch, chunk->GetIncarnation());
    cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
        chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, root, revision).has_value(), "cache refusal fixture starts with valid capture");
    if (mode == 0) credits.SetWorkSlotCap(0);
    if (mode == 1) credits.SetSnapshotCap(0);
    if (mode == 2) credits.SetResultCap(0);
    const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "cache refusal worker phase finishes");
    credits.SetWorkSlotCap(8);
    credits.SetSnapshotCap(96 * 1024 * 1024);
    credits.SetResultCap(128 * 1024 * 1024);
    cache.DrainAsyncMeshResults(world, registry, 0);
    const bool retained = cache.IsChunkMeshDirty(root) && !cache.HasCpuMeshBuildInFlight(root) &&
        !cache.HasInflightMeshBuild(root) && cache.GetChunkMeshRevision(root) == revision;
    Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
               cache, world, root, cache.GetChunkMeshRevision(root)).has_value(),
           "retained admission debt can recapture current input without fresh MarkDirty");
    const auto retry = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
    Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)), "cache refusal successor worker finishes");
    cache.DrainAsyncMeshResults(world, registry, 8);
    const bool current = retry.Scheduled == 1 && cache.IsPublishedMeshCurrentForInputs(root, world);
    std::cout << "cache_admission_debt mode=" << mode << " scheduled=" << tick.Scheduled
              << " retained=" << retained << " successor=" << current << '\n';
    all = all && retained && current;
  }
  return all;
}

void TestOutsideRadiusCpuMeshLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool boundaries = true;
  // no predecessor; retained predecessor; explicit lease; stale-light lease;
  // stale-light debt beyond its bounded protection ring.
  for (int mode = 0; mode < 5; ++mode)
    for (const bool completed : {false, true})
    {
      const bool predecessor = mode == 1 || mode == 3 || mode == 4;
      const bool protected_job = mode == 2 || mode == 3;
      const glm::ivec3 root(0), focus(mode == 4 ? 32 : 2, 0, 0);
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.SetBlock({8, 8, 8}, kStone);
      GatedPhysicalMesher mesher;
      if (completed) mesher.Release();
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = true;
      settings.FrustumCulling = false;
      settings.Lighting = LightingMode::Flat;
      cache.SetRenderSettings(settings);
      cache.SetMeshRebuildFocus(root, 4, 1);
      UFlatLightingPipeline flat;
      if (predecessor)
      {
        flat.FillAllLoadedChunks(world);
        cache.RebuildChunkImmediate(world, registry, root);
        Expect(cache.HasDrawableGreedyMesh(root), "outside-radius fixture retains actual predecessor");
        world.SetBlock({12, 8, 8}, kStone);
      }
      const auto initial_publications = cache.GetPublishCount(root);
      cache.SetMesherBackend(&mesher);
      const auto schedule = [&]() {
        flat.FillAllLoadedChunks(world);
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        const auto revision = cache.GetChunkMeshRevision(root);
        const auto epoch = cache.GetCaptureStore().WorldEpoch();
        cache.GetRenderDemandStore().NoteDemand(root, revision, chunk->GetLightFieldRevision(),
            0, 1.0, epoch, chunk->GetIncarnation());
        cache.GetRenderDemandStore().NoteLightCalculationSettled(root, epoch,
            chunk->GetIncarnation(), chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
        Expect(ChunkMeshCaptureAdmissionTestAccess::CaptureForSchedule(
                   cache, world, root, revision).has_value(), "outside-radius captures exact target");
        const auto tick = cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(tick.Scheduled == 1 && cache.HasCpuMeshBuildInFlight(root),
               "outside-radius fixture owns exact actual CPU job");
      };
      cache.MarkDirtyPriority(root);
      schedule();
      Expect(mesher.WaitEntered(), "outside-radius actual worker reaches barrier");
      if (completed)
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "outside-radius completed result awaits consumption");
      if (mode >= 3)
      {
        cache.QueueStaleLightRemesh(root, "outside-radius-lifecycle-test");
        Expect(cache.HasPendingStaleLightRemesh(root), "actual stale-light repair debt acquires lease candidate");
      }
      cache.SetMeshRebuildFocus(focus, 4, 1);
      cache.CancelInFlightOutsideHorizontalRadius(focus, 0, mode == 2 ? 2 : -1);
      const bool cpu_owner = cache.HasCpuMeshBuildInFlight(root);
      const bool cache_owner = cache.HasInflightMeshBuild(root);
      if (!protected_job)
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 0, false, 0);
      mesher.Release();
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
             "outside-radius worker retires after bounded barrier");
      cache.DrainAsyncMeshResults(world, registry, 8);
      cache.DrainAsyncMeshResults(world, registry, 8);
      const bool terminal = protected_job
          ? cpu_owner && cache_owner && cache.IsPublishedMeshCurrentForInputs(root, world) &&
                cache.GetPublishCount(root) == initial_publications + 1 && mesher.builds == 1
          : !cpu_owner && !cache_owner && !cache.IsChunkMeshDirty(root) &&
                cache.HasDrawableGreedyMesh(root) == predecessor &&
                cache.GetPublishCount(root) == initial_publications;
      boundaries = boundaries && terminal;
      std::cout << "outside_cpu_case mode=" << mode << " completed=" << completed
                << " protected=" << protected_job << " cpu_owner=" << cpu_owner
                << " cache_owner=" << cache_owner << " dirty=" << cache.IsChunkMeshDirty(root)
                << " terminal=" << terminal << '\n';
      if (!protected_job)
      {
        cache.SetMeshRebuildFocus(root, 4, 1);
        cache.MarkDirtyPriority(root);
        schedule();
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "returning demand after radius cancellation computes current geometry");
        cache.DrainAsyncMeshResults(world, registry, 8);
      }
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
             "protected original job or returning demand publishes current inputs");
    }
  Expect(boundaries, "outside-radius cancellation retires only unprotected CPU work without resurrection");
}

void TestCancelledMeshRetryReceipts(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool outcomes = true;
  for (int mode = 0; mode < 4; ++mode)
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 victim(2, 0, 0), newer(3, 0, 0);
    for (const auto coord : {victim, newer})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    mesher.Release();
    UAsyncMeshBuilder builder(2);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(1);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    Expect(submit(victim, 921) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
               submit(newer, 922) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
               builder.GetCompletedDiscardedOverflow() == 1,
           "cancel receipt fixture produces a real overflow retry before cancellation");
    if (mode == 3)
    {
      builder.ForgetInflight(victim);
      builder.ForgetInflight(newer);
    }
    else if (mode == 0) builder.CancelPending();
    else builder.CancelPendingOutsideHorizontalRadius(mode == 2 ? victim : glm::ivec3(0), 0);
    const auto retry = builder.TakeOverflowCoords();
    const bool expected_retry = mode == 2;
    const bool good = expected_retry ? retry.size() == 1 && retry[0] == victim : retry.empty();
    outcomes = outcomes && good;
    std::cout << "cancel_mesh_receipt mode=" << mode << " retry_count=" << retry.size()
              << " expected=" << expected_retry << '\n';
    Expect(builder.DrainCompleted(4).empty() && !builder.IsInFlight(newer),
           "cancel receipts retire outside completion owners");
    Expect(submit(victim, 923) && builder.WaitIdleFor(std::chrono::seconds(5)),
           "protected retry or fresh post-cancel demand reaches actual worker");
    auto result = builder.DrainCompleted(1);
    Expect(result.size() == 1 && result[0].coord == victim &&
               result[0].sourceRevision == 923 && !result[0].batches.empty(),
           "post-cancel receipt policy permits actual current geometry completion");
  }
  Expect(outcomes, "cancellation retires abandoned retry receipts and preserves protected receipts");
}

void TestMeshCancellationStorage(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const std::array<glm::ivec3, 4> coordinates = {
      glm::ivec3(3, 0, 0), glm::ivec3(-1, 0, 0), glm::ivec3(4, 0, 0), glm::ivec3(1, 0, 0)};
  const std::array<uint64_t, 4> original = {931, 932, 933, 934};
  for (const bool selective : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (const auto coord : coordinates)
    {
      const auto origin = coord * CHUNK_SIZE;
      world.SetBlock(origin + glm::ivec3(8), kStone);
      world.SetBlock(origin + glm::ivec3(9, 9, 8), kTallGrass);
    }
    UAsyncMeshBuilder builder(1);
    builder.SetCompletedCapacity(5);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry, true) &&
          builder.WaitIdleFor(std::chrono::seconds(5));
    };
    auto &admission = UPipelineAdmission::Get();
    const auto initial_credit = admission.ResultPendingBytes();

    Expect(submit(coordinates[0], 929) && submit(coordinates[1], 930) &&
               builder.DrainCompleted(2).size() == 2,
           "preparing cancellation with a wrapped completion ring");
    for (size_t n = 0; n < coordinates.size(); ++n)
      Expect(submit(coordinates[n], original[n]), "wrapped cancellation completes real CPU work");
    const auto ready_credit = admission.ResultPendingBytes();
    Expect(ready_credit > initial_credit, "wrapped completions retain result credits");

    const auto ready_revisions = [&]() {
      std::array<uint64_t, 4> revisions{};
      size_t ready_count = 0;
      builder.InspectCompletedStorage([](size_t) {}, [&](const MeshBuildResult &item, bool ready) {
        if (ready)
        {
          Expect(ready_count < revisions.size() && !item.batches.empty() &&
                     item.crossCenters.count(kTallGrass) == 1 && item.ResultCredit &&
                     item.ResultCredit->Held(),
                 "ready slot keeps live geometry, cross instances and credit");
          revisions[ready_count++] = item.sourceRevision;
        }
        else
        {
          Expect(item.batches.capacity() == 0 && item.crossCenters.empty() &&
                     !item.PendingSnapshot && !item.ResultCredit && !item.RenderLight &&
                     !item.InputCatalog && !item.GeometryInputs.catalog &&
                     !item.GeometryInputs.world_geometry_identity && !item.RetryAllowed,
                 "inactive slot has retired the original mesh payload owners");
        }
      });
      return revisions;
    };
    Expect(ready_revisions() == original, "wrapped completion ring has the expected four owners");

    const size_t removed = selective ? 2 : 4;
    observation::Counts empty_result_storage;
    {
      observation::Scope measure;
      const MeshBuildResult empty;
      empty_result_storage = observation::Snapshot();
    }
    size_t previous_shape_peak = 0;
    {
      observation::Scope measure;
      const std::vector<MeshBuildResult> previous_destination(removed);
      previous_shape_peak = observation::Snapshot().peak;
    }
    bool cancelled = false;
    size_t refusals = 0;
    for (; refusals < 32; ++refusals)
    {
      observation::Counts storage;
      {
        observation::Scope measure(refusals);
        try
        {
          if (selective)
            builder.CancelPendingOutsideHorizontalRadius(glm::ivec3(0), 1);
          else
            builder.CancelPending();
          cancelled = true;
        }
        catch (const std::bad_alloc &) {}
        storage = observation::Snapshot();
      }
      if (cancelled)
      {
        std::cout << "mesh_cancel_storage selective=" << selective
                  << " victims=" << removed << " refusals=" << refusals
                  << " attempts=" << storage.attempts << " peak=" << storage.peak
                  << " largest_request=" << storage.max_request
                  << " refreshed_ring_backing=" << storage.live
                  << " old_destination_only=" << previous_shape_peak << '\n';
        Expect(storage.peak < previous_shape_peak,
               "the cancellation transaction uses less scratch than the old result array alone");
        Expect(storage.live == removed * empty_result_storage.live &&
                   storage.blocks == removed * empty_result_storage.blocks,
               "cancellation leaves only the freshly empty cross tables in the existing ring");
        break;
      }
      Expect(storage.live == 0 && storage.blocks == 0 && ready_revisions() == original &&
                 builder.GetCompletedCapacity() == 5 &&
                 admission.ResultPendingBytes() == ready_credit &&
                 std::all_of(coordinates.begin(), coordinates.end(), [&](glm::ivec3 coord) {
                   return builder.IsInFlight(coord);
                 }) &&
                 builder.GetDiscardedLateCount() == 0,
             "refused cancellation preserves wrapped FIFO, owners and reservations");
    }
    const std::array<uint64_t, 4> kept = selective
        ? std::array<uint64_t, 4>{932, 934, 0, 0} : std::array<uint64_t, 4>{};
    Expect(cancelled && refusals > 0 && ready_revisions() == kept &&
               builder.GetCompletedCapacity() == 5 &&
               builder.GetDiscardedLateEpochCount() == (selective ? 0u : removed),
           "cancellation retires exact victims and preserves protected FIFO in the same ring");
    const auto kept_credit = admission.ResultPendingBytes();
    Expect(selective ? kept_credit > initial_credit && kept_credit < ready_credit
                     : kept_credit == initial_credit,
           "only the protected completions retain their original credits");
    const auto delivered = builder.DrainCompleted(4).size();
    Expect(delivered == (selective ? 2u : 0u) &&
               admission.ResultPendingBytes() == initial_credit &&
               builder.TakeDiscardedCoords().empty() && builder.TakeOverflowCoords().empty(),
           "the protected batch delivers once and withdrawn jobs leave no retry");
    Expect(submit(coordinates[0], 935), "fresh mesh demand reaches the worker after cancellation");
    {
      const auto fresh = builder.DrainCompleted(1);
      Expect(fresh.size() == 1 && fresh.front().sourceRevision == 935 &&
                 !fresh.front().batches.empty(),
             "fresh demand returns current geometry through the same ring");
    }
    Expect(admission.ResultPendingBytes() == initial_credit,
           "fresh result retires its credit after delivery");
  }
}

void TestForgottenMeshJobLifetime(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  bool no_retired_retry = true;
  for (int scenario = 0; scenario < 10; ++scenario)
  {
    const bool queued_target = scenario == 0 || scenario >= 8;
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 target(2, 0, 0), blocker(3, 0, 0);
    for (const auto coord : {target, blocker})
      world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    if (scenario == 2) mesher.Release();
    UAsyncMeshBuilder builder(queued_target ? 1 : 2);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(4);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    if (queued_target)
      Expect(submit(blocker, 910) && mesher.WaitEntered(),
             "forget queued fixture holds unrelated worker");
    Expect(submit(target, 911), "forget fixture accepts target job");
    if (!queued_target)
      Expect(mesher.WaitEntered(), "forget fixture enters target worker");
    if (scenario == 2)
      Expect(builder.WaitIdleFor(std::chrono::seconds(5)),
             "forget completed fixture reaches completed queue");
    if (scenario >= 4)
    {
      if (scenario == 4 || scenario == 6 || scenario == 8) builder.CancelPending();
      else builder.CancelPendingOutsideHorizontalRadius({0, 0, 0}, 0);
    }
    if (scenario == 3 || scenario == 4 || scenario == 5)
    {
      world.SetBlock(target * CHUNK_SIZE + glm::ivec3(12, 8, 8), kStone);
      Expect(submit(target, 912), "post-retirement successor accepted");
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (builder.GetCompletedSize() != 1 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();
      auto current = builder.DrainCompleted(1);
      Expect(current.size() == 1 && current[0].sourceRevision == 912 &&
                 !builder.IsInFlight(target),
             "newer same-key job fully retires before old worker release");
    }
    else if (scenario < 4)
      builder.ForgetInflight(target);
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "forgotten and superseded workers retire behind barrier");
    auto remaining = builder.DrainCompleted(4);
    Expect(std::none_of(remaining.begin(), remaining.end(), [&](const auto &r) {
             return r.coord == target;
           }) && !builder.IsInFlight(target),
           "retired old target cannot return accepted geometry");
    const auto debt = builder.TakeDiscardedCoords();
    const bool clean = debt.empty() && builder.TakeOverflowCoords().empty();
    no_retired_retry = no_retired_retry && clean;
    std::cout << "forgotten_mesh_case=" << scenario << " retry_count=" << debt.size() << '\n';
    Expect(submit(target, 913) && builder.WaitIdleFor(std::chrono::seconds(5)),
           "fresh demand after retirement reaches actual worker");
    auto current = builder.DrainCompleted(1);
    Expect(current.size() == 1 && current[0].coord == target &&
               current[0].sourceRevision == 913 && !current[0].batches.empty(),
           "fresh demand after retirement completes actual geometry");
    if (scenario >= 8)
      Expect(mesher.builds == 2, "cancelled queued target never enters mesher before fresh demand");
  }
  Expect(no_retired_retry, "forgotten cancelled or fully superseded jobs never resurrect executable debt");
}

void TestMeshCompletedDrainStorage(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 first(2, 0, 0), second(3, 0, 0);
  world.SetBlock(first * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetBlock(second * CHUNK_SIZE + glm::ivec3(8), kStone);
  GatedPhysicalMesher mesher;
  mesher.Release();

  for (const bool stale_first : {false, true})
  {
    UAsyncMeshBuilder builder(1);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(2);
    const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry) &&
          builder.WaitIdleFor(std::chrono::seconds(5));
    };
    Expect(submit(first, 810), "first physical result finishes before drain control");
    if (stale_first)
      MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(builder);
    Expect(submit(second, 811), "second physical result finishes before drain control");
    const auto before = builder.GetRetryStorageSnapshot();
    std::vector<MeshBuildResult> delivered;
    bool drained = false;
    size_t refusals = 0;
    for (; refusals < 32; ++refusals)
    {
      observation::Counts storage;
      {
        observation::Scope measure(refusals);
        delivered = builder.DrainCompleted(2);
        storage = observation::Snapshot();
      }
      drained = storage.refusals == 0;
      if (drained)
      {
        std::cout << "mesh_drain_storage stale_first=" << stale_first
                  << " refusals=" << refusals << " attempts=" << storage.attempts
                  << " observed_peak=" << storage.peak << '\n';
        break;
      }
      const auto after = builder.GetRetryStorageSnapshot();
      const bool preserved = delivered.empty() && !storage.live &&
          builder.GetCompletedSize() == 2 &&
          builder.IsInFlight(first) && builder.IsInFlight(second) &&
          after.discarded_count == 0 && after.overflow_count == 0 &&
          after.discarded.live_bytes == before.discarded.live_bytes &&
          builder.GetDiscardedLateCount() == 0;
      std::cout << "mesh_drain_refusal stale_first=" << stale_first
                << " prefix=" << refusals << " preserved=" << preserved << '\n';
      Expect(preserved, "refused drain preserves both completed values and exact owners");
    }
    Expect(drained && refusals > 0 && delivered.size() == (stale_first ? 1u : 2u),
           "mesh drain retries after allocation refusal and returns only current work");
    Expect(delivered.back().coord == second && delivered.back().sourceRevision == 811 &&
               !delivered.back().batches.empty() && !builder.IsInFlight(second),
           "mesh drain delivers the newest distinct result with its original geometry");
    Expect(!builder.IsInFlight(first) && builder.GetCompletedSize() == 0 &&
               builder.GetDiscardedLateEpochCount() == (stale_first ? 1u : 0u) &&
               builder.GetDiscardedLateJobMismatchCount() == 0,
           "mesh drain retires both owners and records only the exact stale event");
    if (stale_first)
    {
      const auto discarded = builder.SnapshotDiscardedRetries();
      Expect(discarded.size() == 1 && discarded.front().coord == first &&
                 builder.OwnsDiscardedRetry(discarded.front()),
             "mesh drain exposes the exact stale retry without consuming it");
      Expect(submit(first, 812) && !builder.OwnsDiscardedRetry(discarded.front()),
             "successful same-key admission owns the previous retry");
      MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(builder);
      Expect(builder.DrainCompleted(1).empty(), "successor can leave its own stale retry");
      const auto next_retry = builder.SnapshotDiscardedRetries();
      builder.AcknowledgeDiscardedRetry(discarded.front());
      Expect(next_retry.size() == 1 && next_retry.front().job_id != discarded.front().job_id &&
                 builder.OwnsDiscardedRetry(next_retry.front()),
             "old acknowledgement preserves the newer same-key retry");
      const auto transferred = builder.TakeDiscardedCoords();
      Expect(transferred.size() == 1 && transferred.front() == first,
             "mesh drain returns the exact stale retry once");
      delivered.clear();
      Expect(submit(first, 813), "stale mesh retry reaches the physical worker");
      delivered = builder.DrainCompleted(1);
      Expect(delivered.size() == 1 && delivered.front().coord == first &&
                 delivered.front().sourceRevision == 813 && !delivered.front().batches.empty(),
             "stale mesh retry returns current physical geometry");
    }
    else
      Expect(builder.TakeDiscardedCoords().empty() && delivered.front().coord == first &&
                 delivered.front().sourceRevision == 810 && !delivered.front().batches.empty(),
             "mesh drain preserves FIFO for the fully current batch");
    Expect(builder.TakeDiscardedCoords().empty() && builder.TakeOverflowCoords().empty(),
           "mesh drain leaves no duplicate retry ownership");
    std::cout << "mesh_drain_current_successor stale_first=" << stale_first << " PASS\n";
  }
}

void TestMeshDrainRetryTableGrowth(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  constexpr size_t batch_size = 32;
  constexpr size_t earlier_retries = 512;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  UAsyncMeshBuilder builder(1);
  builder.SetCompletedCapacity(48);
  const auto initial_buckets =
      MeshBuilderAdmissionTestAccess::SeedEarlierDiscardedRetries(builder, earlier_retries);
  const auto coord = [](size_t n) { return glm::ivec3(static_cast<int>(n) * 2, 0, 0); };
  const auto submit = [&](size_t n, uint64_t revision) {
    return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord(n), revision,
        nullptr, nullptr, MeshLightInputs::PhysicalField), registry, true) &&
        builder.WaitIdleFor(std::chrono::seconds(5));
  };
  for (size_t n = 0; n < batch_size; ++n)
  {
    world.SetBlock(coord(n) * CHUNK_SIZE + glm::ivec3(8), kStone);
    Expect(submit(n, 1200 + n), "mesh retry growth fixture finishes a real result");
  }
  const auto ready_credit = UPipelineAdmission::Get().ResultPendingBytes();
  const auto before = builder.GetRetryStorageSnapshot();
  Expect(before.completed_count == batch_size && before.discarded_count == earlier_retries &&
             ready_credit > 0,
         "full delivery prefix coexists with the earlier retry table");
  std::array<uint64_t, batch_size> job_ids{};
  size_t index = 0;
  builder.InspectCompletedStorage([](size_t) {}, [&](const MeshBuildResult &result, bool ready) {
    if (ready)
    {
      Expect(index < job_ids.size() && result.coord == coord(index), "retry fixture preserves FIFO order");
      job_ids[index++] = result.jobId;
    }
  });
  Expect(index == batch_size, "retry fixture captured exact ready job identities");
  MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(builder);
  catalog_queue_test::Gate gate;
  MeshBuilderAdmissionTestAccess::BlockWorker(builder, gate);
  gate.Wait();
  const auto pending_coord = coord(batch_size);
  world.SetBlock(pending_coord * CHUNK_SIZE + glm::ivec3(8), kStone);
  Expect(builder.Enqueue(ChunkMeshSnapshot::Capture(world, pending_coord, 1233,
             nullptr, nullptr, MeshLightInputs::PhysicalField), registry, true),
         "a current task stays queued while the old prefix is prepared");
  const auto pending = builder.GetRetryStorageSnapshot();
  const auto task = builder.InspectTaskStorage();
  Expect(pending.in_flight_count == batch_size + 1 && task.live_allocations == 1 &&
             task.live_bytes > 0,
         "the delivery checkpoint shares the builder with one pending task allocation");

  size_t refusals = 0;
  bool drained = false;
  for (; refusals < 160; ++refusals)
  {
    observation::Counts storage;
    UAsyncMeshBuilder::DrainPreparationStorage preparation;
    {
      observation::Scope measure(refusals);
      Expect(builder.DrainCompleted(batch_size, &preparation).empty(),
             "all ready results are from the old epoch");
      storage = observation::Snapshot();
    }
    if (storage.refusals == 0)
    {
      drained = true;
      const auto buckets = MeshBuilderAdmissionTestAccess::DiscardedBucketCount(builder);
      const auto retained = builder.GetRetryStorageSnapshot().discarded.live_bytes;
      Expect(preparation.prepared && preparation.take == batch_size && preparation.stale == batch_size &&
                 preparation.staged == batch_size && preparation.slot_capacity == 48 &&
                 preparation.ready == batch_size && preparation.inactive == 16 &&
                 preparation.first_job == job_ids.front() && preparation.last_job == job_ids.back() &&
                 preparation.retry_entries == earlier_retries &&
                 preparation.retry_buckets_before == initial_buckets &&
                 preparation.retry_buckets_after == buckets &&
                 preparation.retry_table_bytes == before.discarded.live_bytes &&
                 preparation.job_table_bytes == pending.jobs.live_bytes &&
                 preparation.mesh_task_bytes == task.live_bytes,
             "drain census retains the original ready, retry and concurrent pending owners");
      std::cout << "mesh_drain_retry_growth earlier_retries=" << earlier_retries
                << " staged=" << batch_size << " buckets_before=" << initial_buckets
                << " buckets_after=" << buckets << " refusals=" << refusals
                << " observed_peak=" << storage.peak << " refreshed_live=" << storage.live
                << " live_blocks=" << storage.blocks << " retained_pmr_growth="
                << retained - before.discarded.live_bytes << '\n';
      if (StlSourceStorage::SupportedProfile())
      {
        constexpr size_t staged_node_requests = batch_size * 40;
        constexpr size_t receiver_array_request = 1024 * 16;
        constexpr size_t refreshed_cross_requests = batch_size * 176;
        Expect(initial_buckets == 512 && buckets == 1024 && storage.peak <= 219695 &&
                   storage.peak >= 219119 && storage.attempts == 111 &&
                   storage.live == staged_node_requests + receiver_array_request + refreshed_cross_requests &&
                   retained == before.discarded.live_bytes + staged_node_requests + (1024 - 512) * 16,
               "32 stale results and the receiving rehash fit the pinned source envelope");
        const auto retained_named = preparation.ring_slots.requested + preparation.ready_backing.requested +
            preparation.inactive_backing.requested + preparation.job_table_bytes +
            preparation.retry_table_bytes + preparation.mesh_task_bytes + preparation.task_allocator.requested;
        Expect(preparation.ring_slots.requested == 48 * sizeof(MeshBuildResult) + 39 &&
                   preparation.ready_backing.requested > batch_size * 176 &&
                   preparation.inactive_backing.requested == 16 * 176,
               "drain census prices both original ready and inactive constructed slots");
        std::cout << "mesh_drain_preparation_join retained_bytes=" << retained_named
                  << " ready_backing=" << preparation.ready_backing.requested
                  << " inactive_backing=" << preparation.inactive_backing.requested
                  << " ring_slots=" << preparation.ring_slots.requested
                  << " prior_retries=" << preparation.retry_table_bytes
                  << " tracked_jobs=" << preparation.job_table_bytes
                  << " task_bytes=" << preparation.mesh_task_bytes
                  << " task_allocator=" << preparation.task_allocator.requested
                  << " joined_observed=" << retained_named + storage.peak
                  << " joined_upper=" << retained_named + 219695 << '\n';
      }
      break;
    }
    const auto after = builder.GetRetryStorageSnapshot();
    Expect(!preparation.prepared && storage.live == 0 && storage.blocks == 0 &&
               after.completed_count == batch_size &&
               after.in_flight_count == batch_size + 1 && after.discarded_count == earlier_retries &&
               after.discarded.live_bytes == before.discarded.live_bytes &&
               UPipelineAdmission::Get().ResultPendingBytes() == ready_credit &&
               builder.GetDiscardedLateCount() == 0,
           "refused delivery preserves the full ready prefix and the original retry table");
  }
  const auto after = builder.GetRetryStorageSnapshot();
  Expect(drained && refusals > 0 && after.completed_count == 0 && after.in_flight_count == 1 &&
             after.discarded_count == earlier_retries + batch_size &&
             builder.GetDiscardedLateEpochCount() == batch_size,
         "successful preparation merges each stale result into one retry");
  for (size_t n = 0; n < batch_size; ++n)
    Expect(builder.OwnsDiscardedRetry({coord(n), job_ids[n]}),
           "the merged retry retains every exact stale job identity");
  gate.Release();
  Expect(builder.WaitIdleFor(std::chrono::seconds(5)), "pending current task resumes after preparation");
  {
    const auto delivered = builder.DrainCompleted(1);
    Expect(delivered.size() == 1 && delivered.front().sourceRevision == 1233,
           "the sampled pending task returns its original current result");
  }
  Expect(submit(0, 1232), "the merged retry admits current work on the real worker");
  const auto current = builder.DrainCompleted(1);
  Expect(current.size() == 1 && current.front().sourceRevision == 1232 &&
             !current.front().batches.empty() &&
             builder.GetRetryStorageSnapshot().discarded_count == earlier_retries + batch_size - 1,
         "one current result replaces its stale retry and keeps the other receipts");
}

void TestMeshSameKeySupersession(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  for (const int scenario : {0, 1, 2, 3})
  {
    const bool running_old = scenario == 1;
    const bool reduce_capacity = scenario == 2;
    const bool push_overflow = scenario == 3;
    std::cout << "mesh_same_key_case push_overflow=" << push_overflow << " capacity_reduction=" << reduce_capacity << " running_old=" << running_old << " START\n";
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    const glm::ivec3 coord(2, 0, 0), origin = coord * CHUNK_SIZE;
    world.SetBlock(origin + glm::ivec3(8), kStone);
    GatedPhysicalMesher mesher;
    if (!running_old) mesher.Release();
    UAsyncMeshBuilder builder(2);
    builder.SetMesher(&mesher);
    builder.SetCompletedCapacity(push_overflow ? 1 : 2);
    const auto submit = [&](uint64_t revision) {
      return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
          nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
    };
    Expect(submit(901) && mesher.WaitEntered(), "same-key predecessor reaches worker barrier");
    if (running_old)
      builder.CancelPendingOutsideHorizontalRadius({0, 0, 0}, 0);
    else
      Expect(builder.WaitIdleFor(std::chrono::seconds(5)), "same-key old completion ready");
    world.SetBlock(origin + glm::ivec3(12, 8, 8), kStone);
    Expect(submit(902), "same-key newer input request accepted");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    const auto ready_count = (running_old || push_overflow) ? 1u : 2u;
    while (builder.GetCompletedSize() < ready_count && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    Expect(builder.GetCompletedSize() == ready_count && builder.IsInFlight(coord),
           "newer same-key completion owns the coordinate before old retirement");
    mesher.Release();
    Expect(builder.WaitIdleFor(std::chrono::seconds(5)) && !mesher.timed_out,
           "same-key workers retire after barrier release");
    if (reduce_capacity)
      builder.SetCompletedCapacity(1);
    else if (!running_old && !push_overflow)
      Expect(builder.DrainCompleted(1).empty(), "superseded old completion rejected");
    Expect(builder.IsInFlight(coord) && builder.GetCompletedDiscardedOverflow() == ((reduce_capacity || push_overflow) ? 1u : 0u),
           "old retirement preserves newer same-key owner and result");
    Expect(builder.TakeDiscardedCoords().empty(),
           "superseded same-key result does not return duplicate executable debt");
    Expect(builder.TakeOverflowCoords().empty(),
           "superseded same-key capacity victim does not return duplicate executable debt");
    auto results = builder.DrainCompleted(1);
    std::size_t indices = 0;
    if (results.size() == 1)
      for (const auto &batch : results[0].batches) indices += batch.indices.size();
    Expect(results.size() == 1 && results[0].coord == coord &&
               results[0].sourceRevision == 902 && indices > 36 && !builder.IsInFlight(coord),
           "same-key current result preserves newer two-cube inputs and retires owner once");
    Expect(builder.DrainCompleted(1).empty() && builder.TakeDiscardedCoords().empty(),
           "same-key terminal result and retry debt drain exactly once");
    std::cout << "mesh_same_key_supersession push_overflow=" << push_overflow << " capacity_reduction=" << reduce_capacity << " running_old=" << running_old << " PASS\n";
  }
  // A real victim without a replacement must still return its retry debt.
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  const glm::ivec3 victim(2, 0, 0), kept(3, 0, 0);
  world.SetBlock(victim * CHUNK_SIZE + glm::ivec3(8), kStone);
  world.SetBlock(kept * CHUNK_SIZE + glm::ivec3(8), kStone);
  GatedPhysicalMesher mesher;
  mesher.Release();
  UAsyncMeshBuilder builder(2);
  builder.SetMesher(&mesher);
  builder.SetCompletedCapacity(2);
  const auto submit = [&](glm::ivec3 coord, uint64_t revision) {
    return builder.Enqueue(ChunkMeshSnapshot::Capture(world, coord, revision,
        nullptr, nullptr, MeshLightInputs::PhysicalField), registry);
  };
  auto &admission = UPipelineAdmission::Get();
  const auto base_credit = admission.ResultPendingBytes();
  Expect(submit(victim, 903) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "oldest capacity victim completes first");
  const auto victim_credit = admission.ResultPendingBytes() - base_credit;
  Expect(submit(kept, 904) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "retained capacity result completes second");
  const auto ready_credit = admission.ResultPendingBytes();
  Expect(victim_credit > 0 && ready_credit > base_credit + victim_credit,
         "both completed results own credits before resizing");

  size_t empty_result_backing = 0;
  {
    observation::Scope measure;
    const MeshBuildResult empty;
    empty_result_backing = observation::Snapshot().live;
  }
  const size_t replacement_request =
      sizeof(MeshBuildResult) + NameStorageAlignmentSlack(sizeof(MeshBuildResult));
  const size_t resize_upper = replacement_request + empty_result_backing + sizeof(JobStageSpan);
  size_t refusals = 0;
  bool resized = false;
  for (; refusals < 32; ++refusals)
  {
    observation::Counts storage;
    {
      observation::Scope measure(refusals);
      try
      {
        builder.SetCompletedCapacity(1);
        resized = true;
      }
      catch (const std::bad_alloc &) {}
      storage = observation::Snapshot();
    }
    if (resized)
    {
      std::cout << "mesh_resize_storage refusals=" << refusals << " attempts=" << storage.attempts
                << " observed_peak=" << storage.peak
                << " replacement_shell_request=" << replacement_request
                << " replacement_backing=" << empty_result_backing
                << " retirement_span=" << sizeof(JobStageSpan)
                << " allocation_upper=" << resize_upper << '\n';
      Expect(storage.peak <= resize_upper,
             "mesh shrink allocates replacement storage and a terminal span for the victim");
      break;
    }
    Expect(!storage.live && builder.GetCompletedCapacity() == 2 &&
               builder.GetCompletedSize() == 2 && builder.GetCompletedDiscardedOverflow() == 0 &&
               builder.IsInFlight(victim) && builder.IsInFlight(kept) &&
               admission.ResultPendingBytes() == ready_credit &&
               builder.TakeOverflowCoords().empty(),
           "refused mesh resize preserves both completions, owners and credits");
  }
  Expect(resized && refusals >= 2, "capacity reduction retries after every ring and receipt allocation prefix");
  Expect(admission.ResultPendingBytes() == ready_credit - victim_credit,
         "capacity reduction retires only the evicted result credit");
  const auto retry = builder.TakeOverflowCoords();
  Expect(retry.size() == 1 && retry[0] == victim &&
             !builder.IsInFlight(victim) && builder.IsInFlight(kept),
         "capacity shrink returns exact unowned victim debt and preserves kept owner");
  auto result = builder.DrainCompleted(1);
  Expect(result.size() == 1 && result[0].coord == kept &&
             result[0].sourceRevision == 904,
         "capacity shrink keeps actual newest distinct completion");
  result.clear();
  Expect(submit(retry[0], 905) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "capacity victim retry reaches actual worker");
  result = builder.DrainCompleted(1);
  Expect(result.size() == 1 && result[0].coord == victim &&
             result[0].sourceRevision == 905 && !result[0].batches.empty() &&
             builder.TakeOverflowCoords().empty() && !builder.IsInFlight(victim),
         "capacity victim retry completes real current geometry exactly once");
  std::cout << "mesh_capacity_distinct_victim_retry PASS\n";
  // Repeated actual capacity loss must retain one coordinate obligation,
  // rather than one notification per historical job. Do not drain retries
  // between rounds; each successor is a new real physical mesh submission.
  std::optional<UAsyncMeshBuilder::RetryReceipt> first_retry;
  for(int round=0;round<8;++round) {
    Expect(submit(victim,1000+round*2) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
               submit(kept,1001+round*2) && builder.WaitIdleFor(std::chrono::seconds(5)),
           "repeated overflow cohort completes real jobs");
    auto newest=builder.DrainCompleted(1);
    Expect(newest.size()==1 && newest[0].coord==kept,
           "repeated overflow preserves current distinct owner");
    const auto retry = builder.SnapshotOverflowRetries();
    Expect(retry.size() == 1 && retry.front().coord == victim,
           "each overflow has one exact coordinate and job receipt");
    if (!first_retry)
      first_retry = retry.front();
    else
    {
      builder.AcknowledgeOverflowRetry(*first_retry);
      Expect(!builder.OwnsOverflowRetry(*first_retry) && builder.OwnsOverflowRetry(retry.front()),
             "acknowledging a predecessor leaves the newer same-key retry owned");
    }
  }
  const auto coalesced=builder.TakeOverflowCoords();
  Expect(coalesced.size()==1 && coalesced[0]==victim && builder.TakeOverflowCoords().empty(),
         "eight real overflow victims coalesce into one transferred retry obligation");
  Expect(submit(victim,1100) && builder.WaitIdleFor(std::chrono::seconds(5)) &&
             submit(kept,1101) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "forgotten overflow has actual pending retry");
  builder.ForgetInflight(victim);
  Expect(builder.TakeOverflowCoords().empty() && builder.IsInFlight(kept),
         "keyed retry retirement preserves independent completed owner");
  builder.DrainCompleted(1).clear();
  Expect(submit(victim,1102) && builder.WaitIdleFor(std::chrono::seconds(5)),
         "coalesced retry successor reaches physical worker");
  auto successor=builder.DrainCompleted(1);
  Expect(successor.size()==1 && successor[0].sourceRevision==1102 &&
             !successor[0].batches.empty(),"coalesced retry successor publishes current geometry");
  std::cout << "mesh_retry_history_coalescing rounds=8 obligations=" << coalesced.size() << " PASS\n";
  {
    UAsyncMeshBuilder limited(1);
    limited.SetMesher(&mesher);
    const auto empty_retry=limited.GetRetryStorageSnapshot();
    auto &credits=UPipelineAdmission::Get();
    successor.clear();
    credits.SetResultCap(0);
    const auto enqueue=[&](glm::ivec3 coord,uint64_t revision) {
      return limited.EnqueueDetailed(ChunkMeshSnapshot::Capture(world,coord,revision,
          nullptr,nullptr,MeshLightInputs::PhysicalField),registry);
    };
    bool all_admitted=true;
    for(size_t n=0;n<UAsyncMeshBuilder::kMaxOwnedCoordinates;++n) {
      const auto outcome=enqueue({2000+static_cast<int>(n),0,0},1200+n);
      all_admitted=all_admitted && outcome==MeshEnqueueResult::Accepted;
      if(outcome!=MeshEnqueueResult::Accepted ||
          !limited.WaitIdleFor(std::chrono::seconds(5))) { all_admitted=false; break; }
    }
    Expect(all_admitted,"actual result refusal fills declared distinct retry capacity");
    const auto full_retry=limited.GetRetryStorageSnapshot();
    {
      const auto overflow = limited.SnapshotOverflowRetries();
      Expect(overflow.size() == UAsyncMeshBuilder::kMaxOwnedCoordinates &&
                 overflow.capacity() == overflow.size() &&
                 std::all_of(overflow.begin(), overflow.end(), [&](const auto &item) {
                   return limited.OwnsOverflowRetry(item);
                 }), "full overflow snapshot retains all exact job identities");
    }
    Expect(full_retry.overflow_count==UAsyncMeshBuilder::kMaxOwnedCoordinates &&
        full_retry.in_flight_count==0 && full_retry.discarded_count==0 &&
        full_retry.jobs.live_allocations==empty_retry.jobs.live_allocations+
            UAsyncMeshBuilder::kMaxOwnedCoordinates &&
        full_retry.jobs.live_bytes>empty_retry.jobs.live_bytes,
        "job allocator accounts one actual node per distinct retry");
    const glm::ivec3 refused(4000,0,0),released(2000,0,0);
    const auto snapshot_before=credits.SnapshotPendingBytes();
    const auto result_before=credits.ResultPendingBytes();
    Expect(enqueue(refused,2300)==MeshEnqueueResult::RetryCapacityRejected &&
        !limited.IsInFlight(refused) && credits.WorkSlotsInUse()==0 &&
        credits.SnapshotPendingBytes()==snapshot_before && credits.ResultPendingBytes()==result_before,
        "retry capacity refuses new key without ghost owner or leaked credits");
    Expect(enqueue(released,2301)==MeshEnqueueResult::Accepted &&
        limited.WaitIdleFor(std::chrono::seconds(5)),"same key remains admissible at retry capacity");
    limited.ForgetInflight(released);
    credits.SetResultCap(128*1024*1024);
    world.SetBlock(refused*CHUNK_SIZE+glm::ivec3(8),kStone);
    Expect(enqueue(refused,2302)==MeshEnqueueResult::Accepted &&
        limited.WaitIdleFor(std::chrono::seconds(5)),"one exact retirement restores admission");
    auto fresh=limited.DrainCompleted(1);
    Expect(fresh.size()==1 && fresh[0].coord==refused && fresh[0].sourceRevision==2302 &&
        !fresh[0].batches.empty(),"post-capacity current physical successor completes");
    const auto retained=limited.TakeOverflowCoords();
    Expect(retained.size()==UAsyncMeshBuilder::kMaxOwnedCoordinates-1 &&
        std::find(retained.begin(),retained.end(),released)==retained.end() &&
        std::find(retained.begin(),retained.end(),refused)==retained.end() &&
        limited.TakeOverflowCoords().empty(),"all other admitted retry obligations transfer exactly once");
    const auto empty_again=limited.GetRetryStorageSnapshot();
    Expect(empty_again.jobs.live_allocations==empty_retry.jobs.live_allocations &&
        empty_again.discarded.live_bytes==empty_retry.discarded.live_bytes,
        "retry transfer releases all job nodes while retaining reusable buckets");
    std::cout << "mesh_retry_capacity limit=" << UAsyncMeshBuilder::kMaxOwnedCoordinates
        << " retained=" << retained.size() << " current_successor=" << fresh.size() << " PASS\n";
    std::cout << "mesh_retry_allocator empty=" << empty_retry.jobs.live_bytes
        << " full=" << full_retry.jobs.live_bytes
        << " peak=" << full_retry.jobs.peak_bytes
        << " after=" << empty_again.jobs.live_bytes << '\n';
    fresh.clear();
    bool mixed_admitted=true;
    for(size_t n=0;n<UAsyncMeshBuilder::kMaxOwnedCoordinates;++n) {
      credits.SetResultCap(n%2==0 ? 0 : 128*1024*1024);
      const auto outcome=enqueue({5000+static_cast<int>(n),0,0},3000+n);
      if(outcome!=MeshEnqueueResult::Accepted ||
          !limited.WaitIdleFor(std::chrono::seconds(5))) { mixed_admitted=false; break; }
      if(n%2!=0) {
        MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(limited);
        Expect(limited.DrainCompleted(1).empty(),"stale real completion transfers to discarded retry owner");
      }
    }
    credits.SetResultCap(128*1024*1024);
    const auto mixed=limited.GetRetryStorageSnapshot();
    Expect(mixed_admitted && mixed.overflow_count==512 && mixed.discarded_count==512 &&
        mixed.in_flight_count==0 &&
        enqueue({7000,0,0},4100)==MeshEnqueueResult::RetryCapacityRejected,
        "overflow and stale retries share one distinct-key admission boundary");
    limited.ForgetInflight({5001,0,0});
    Expect(enqueue({7000,0,0},4101)==MeshEnqueueResult::Accepted &&
        limited.WaitIdleFor(std::chrono::seconds(5)) && limited.DrainCompleted(1).size()==1,
        "discarded key retirement restores actual admission");
    const auto mixed_overflow=limited.TakeOverflowCoords();
    const auto mixed_discarded=limited.TakeDiscardedCoords();
    const auto mixed_empty=limited.GetRetryStorageSnapshot();
    Expect(mixed_overflow.size()==512 && mixed_discarded.size()==511 &&
        mixed_empty.jobs.live_allocations==empty_retry.jobs.live_allocations &&
        mixed_empty.discarded.live_bytes==empty_retry.discarded.live_bytes,
        "mixed retry obligations transfer once and all retry nodes release");
    std::cout << "mesh_retry_mixed_capacity overflow=" << mixed_overflow.size()
        << " discarded=" << mixed_discarded.size() << " PASS\n";
    // The cache snapshots receipts and acknowledges by job ID. Exercise that
    // path at the same limit as the destructive coordinate-only test helpers.
    const auto stale_delivery = [&](glm::ivec3 coord, uint64_t revision) {
      if (enqueue(coord, revision) != MeshEnqueueResult::Accepted ||
          !limited.WaitIdleFor(std::chrono::seconds(5)))
        return false;
      MeshBuilderAdmissionTestAccess::AdvanceDeliveryEpoch(limited);
      return limited.DrainCompleted(1).empty();
    };
    constexpr auto count = UAsyncMeshBuilder::kMaxOwnedCoordinates;
    for (size_t n = 0; n < count; ++n)
      Expect(stale_delivery({8000 + static_cast<int>(n), 0, 0}, 5000 + n),
             "each real stale completion retains its own retry");
    const auto saturated = limited.GetRetryStorageSnapshot();
    Expect(saturated.discarded_count == count && !saturated.overflow_count &&
               !saturated.in_flight_count && !saturated.completed_count &&
               enqueue({10000, 0, 0}, 7000) == MeshEnqueueResult::RetryCapacityRejected &&
               !limited.OwnsJobOrRetry({10000, 0, 0}),
           "full discarded table rejects only the new coordinate");
    UAsyncMeshBuilder::RetryReceipt old{};
    {
      const auto receipts = limited.SnapshotDiscardedRetries();
      Expect(receipts.size() == count && receipts.capacity() == count,
             "one receipt per discarded owner in the Release snapshot");
      if (receipts.empty())
        return;
      old = receipts.front();
    }
    Expect(stale_delivery(old.coord, 7001), "replace a discarded job at full capacity");
    limited.AcknowledgeDiscardedRetry(old);
    const auto current = limited.SnapshotDiscardedRetries();
    Expect(!limited.OwnsDiscardedRetry(old) && current.size() == count &&
               current.capacity() == count,
           "obsolete acknowledgement cannot retire the new owner");
    bool replaced = false;
    size_t retired = 0;
    for (const auto &receipt : current)
    {
      if (receipt.coord == old.coord && receipt.job_id != old.job_id)
        replaced = true;
      Expect(limited.OwnsDiscardedRetry(receipt), "unique current discarded receipt");
      limited.AcknowledgeDiscardedRetry(receipt);
      if (!limited.OwnsDiscardedRetry(receipt))
        ++retired;
    }
    const auto acknowledged = limited.GetRetryStorageSnapshot();
    Expect(replaced && retired == count && !limited.HasPendingWork() &&
               acknowledged.discarded.live_allocations == empty_retry.discarded.live_allocations &&
               saturated.discarded.live_allocations == empty_retry.discarded.live_allocations + count &&
               credits.WorkSlotsInUse() == 0 && credits.SnapshotPendingBytes() == snapshot_before &&
               credits.ResultPendingBytes() == result_before,
           "all discarded nodes released once, reusable buckets and no work or byte debt");
    std::cout << "mesh_retry_ack count=" << retired << " replaced=" << replaced
              << " receipt=" << sizeof(UAsyncMeshBuilder::RetryReceipt)
              << " capacity=" << current.capacity()
              << " empty=" << empty_retry.discarded.live_bytes
              << " full=" << saturated.discarded.live_bytes
              << " peak=" << saturated.discarded.peak_bytes
              << " after=" << acknowledged.discarded.live_bytes << " PASS\n";
  }
}

} // namespace decor_mesh_test
