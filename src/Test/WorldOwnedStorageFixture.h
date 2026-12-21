#pragma once
#include "Core/FrameDeadline.h"
#include "Core/Jobs/PipelineAdmission.h"
#include "World/Streaming/ColumnWorldRecordDomain.h"
#include "World/Streaming/ColumnRecordNodeLayout.h"
#include "World/Streaming/NearMeshGap.h"
#include "World/Core/World.h"
#include "World/Core/WorldOwnedCallbacks.h"
#include "World/Core/WorldOwnedStorageTransition.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Lighting/LightingPipelineFactory.h"
#include "World/Lighting/FullLightingPipeline.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Persistence/WorldPersistence.h"
#include "Render/Lighting/SectionRenderLightBinding.h"
#include "Test/PipelineRetainedStorageFixture.h"
#include <algorithm>
#include <chrono>
#include <iostream>

namespace cutum {
// Friend fixture uses actual UWorld paths and factory-owned members. No world,
// generator,callback,lighting or filesystem implementation is replaced.
struct WorldOwnedStorageProbe {
  static void CheckFirstMeshBoundaryTurn()
  {
    // At focus (-6,3), a stream of one-section requests at (-9,0)
    // overtook the pending full column at (-9,-1) for consecutive frames.
    const auto check = [](int closest, int edge, bool boundary, bool multiple,
                          int epoch, bool expect_edge) {
      auto definitions = MakePipelineStorageDefinitions();
      UWorld world(nullptr, nullptr);
      world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.ProceduralTemplate.MinHeight = -64;
      world.ProceduralTemplate.MaxHeight = 319;
      world.ProceduralTemplate.AsyncRelight = true;
      world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
      auto render = world.GetRenderSettings();
      render.Lighting = LightingMode::Full;
      render.AsyncMeshing = false;
      render.GpuPackedMeshing = false;
      world.SetRenderSettings(render);
      world.SetSpawnPoint({-88, 74, 56});
      const glm::ivec2 slice(-6 - closest, 3 - closest), waiting(-9, 3 - edge);
      const auto a = slice * CHUNK_SIZE, b = waiting * CHUNK_SIZE;
      world.BlockWorld.SetBlock({a.x + 8, 40, a.y + 8}, 8);
      world.BlockWorld.SetBlock({b.x + 8, 40, b.y + 8}, 8);
      auto &fifo = *world.Persistence;
      const int low = multiple ? -64 : 32, high = multiple ? 96 : 47;
      world.NotePendingLightBeforeMesh({waiting.x, 0, waiting.y}, low, high, "boundary_turn");
      if (boundary)
        fifo.EnqueueBoundaryDependencyRelight(world, b.x, b.y, low, high);
      else
        fifo.EnqueueTerrainColumnRelight(b.x, b.y, true, low, high);
      fifo.NoteVisibleFirstMeshRelight(b, 32, 47);
      fifo.PrioritizeTerrainColumnRelight(b);
      fifo.EnqueueTerrainColumnRelight(a.x, a.y, true, 32, 47);
      fifo.NoteVisibleFirstMeshRelight(a, 32, 47);
      fifo.PrioritizeTerrainColumnRelight(a);

      // Leave exactly one ID available even if adaptive draining raises
      // the capture budget. Check both the winner and the surviving owner.
      world.NextAsyncRelightJobId = UINT64_MAX - 1;
      world.StreamingFrameEpoch = epoch;
      UFrameDeadline::Get().BeginFrame(5000);
      fifo.DrainTerrainColumnRelights(world, 1);
      const auto retained = fifo.GetTerrainColumnRelightQueueInfo(expect_edge ? a : b);
      if (world.NextAsyncRelightJobId != UINT64_MAX ||
          !world.AsyncRelightColumnsInFlight.count(expect_edge ? waiting : slice) ||
          fifo.GetPendingTerrainColumnRelightCount() != 1 || !retained.in_deque ||
          !retained.y_band_defined || retained.boundary_dependency != (!expect_edge && boundary) ||
          retained.min_world_y != (expect_edge ? 32 : low) ||
          retained.max_world_y != (expect_edge ? 47 : high) ||
          !world.WaitForPendingRelightJobsFor(std::chrono::seconds(5)) ||
          world.GetRelightCompletedSize() != 1)
        throw std::runtime_error("first mesh boundary turn at epoch " + std::to_string(epoch) +
            " edge selected=" + std::to_string(world.AsyncRelightColumnsInFlight.count(waiting)) +
            " expected=" + std::to_string(expect_edge));
    };
    check(2, 4, true, true, 1504, false);   // near FOV
    check(3, 5, true, true, 1504, false);   // preload ring
    check(3, 4, false, true, 1504, false);  // no boundary dependency
    check(3, 4, true, false, 1504, false);  // single section
    check(3, 4, true, true, 1505, false);   // nearest turn
    check(3, 4, true, true, 1504, true);    // waiting boundary turn
  }

  static void CheckRelightWorkerPressure()
  {
    auto definitions = MakePipelineStorageDefinitions();
    UWorld world(nullptr, nullptr);
    world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
    world.BlockWorld.SetFluidDefinitions(definitions.get());
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.ProceduralTemplate.MinHeight = -48;
    world.ProceduralTemplate.MaxHeight = -1;
    world.ProceduralTemplate.AsyncRelight = true;
    world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
    auto render = world.GetRenderSettings();
    render.Lighting = LightingMode::Full;
    render.AsyncMeshing = false;
    render.GpuPackedMeshing = false;
    world.SetRenderSettings(render);
    world.SetSpawnPoint({-24, -40, -40});
    world.BlockWorld.SetBlock({-24, -40, -40}, 8);

    auto &fifo = *world.Persistence;
    const glm::ivec2 column(-2, -3), key = column * CHUNK_SIZE;
    fifo.EnqueueBoundaryDependencyRelight(world, key.x, key.y, -48, -33);
    const auto first_id = world.NextAsyncRelightJobId;
    const auto capture = [&] {
      world.AdvanceStreamingFrameEpoch();
      UFrameDeadline::Get().BeginFrame(5000);
      fifo.DrainTerrainColumnRelights(world, 1);
    };
    {
      // Occupy the real shared pool without changing its limit. There is
      // still room in the world request queue and in the relight builder.
      struct Slots
      {
        UPipelineAdmission &pool;
        size_t held{};
        ~Slots() { for (size_t i = 0; i < held; ++i) pool.ReleaseWorkSlot(); }
      } slots{UPipelineAdmission::Get()};
      const auto limit = slots.pool.ReadReservations().work_slot_limit;
      while (slots.held < limit && slots.pool.TryAcquireWorkSlot())
        ++slots.held;
      if (!slots.held || slots.held != limit || !world.HasAsyncRelightAdmissionRoom())
        throw std::runtime_error("relight worker pressure control did not isolate the shared limit");
      for (int tick = 0; tick < 3; ++tick)
      {
        capture();
        const auto info = fifo.GetTerrainColumnRelightQueueInfo(key);
        if (!info.in_deque || !info.boundary_dependency || !info.y_band_defined ||
            info.min_world_y != -48 || info.max_world_y != -33 ||
            fifo.GetPendingTerrainColumnRelightCount() != 1 ||
            world.NextAsyncRelightJobId != first_id || world.HasPendingAsyncRelightWork())
          throw std::runtime_error("saturated relight FIFO entries=" +
              std::to_string(fifo.GetPendingTerrainColumnRelightCount()) + " new jobs=" +
              std::to_string(world.NextAsyncRelightJobId - first_id));
      }
    }
    capture();
    if (world.NextAsyncRelightJobId != first_id + 1 ||
        fifo.GetPendingTerrainColumnRelightCount() != 0 ||
        !world.WaitForPendingRelightJobsFor(std::chrono::seconds(5)) ||
        world.GetRelightCompletedSize() != 1)
      throw std::runtime_error("released worker slot did not run the retained band exactly once");
    world.DrainAsyncRelightResults(1, false, false);
    if (!world.HasCurrentColumnLightCoverage(column, -48, -33) ||
        world.HasPendingAsyncRelightWork())
      throw std::runtime_error("released worker slot did not settle the retained band");
  }

  static nlohmann::json ColumnLightReconciliation()
  {
    using Json = nlohmann::json;
    auto definitions = MakePipelineStorageDefinitions();
    UWorld world(nullptr, nullptr);
    world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
    world.BlockWorld.SetFluidDefinitions(definitions.get());
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.ProceduralTemplate.MinHeight = -64;
    world.ProceduralTemplate.MaxHeight = 319;
    world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
    auto render = world.GetRenderSettings();
    render.Lighting = LightingMode::Full;
    render.AsyncMeshing = false;
    render.GpuPackedMeshing = false;
    world.SetRenderSettings(render);
    world.SetSpawnPoint({8, -40, 8});

    constexpr int initial_waiters = 64;
    constexpr int visits_per_lane = 32;
    constexpr int profile_sections = 24;
    constexpr int ingress_ticks = 6;
    const glm::ivec2 ready(0, 0), partial(1, 0);
    const auto request_waiter = [&](int index) {
      world.NotePendingLightBeforeMesh({100 + index, 0, 0}, -64, 319,
                                       "column_light_reconciliation_control");
      world.NoteStickyRemeshAfterLight({100 + index, 0});
    };
    const auto install = [&](glm::ivec2 column, int cy) {
      const glm::ivec3 coord(column.x, cy, column.y);
      world.GetLightingPipeline().RelightChunk(world.BlockWorld, *world.BlockRegistry,
                                               coord, true, true);
      return world.HasCurrentColumnLightCoverage(column, cy * CHUNK_SIZE,
                                                  (cy + 1) * CHUNK_SIZE - 1);
    };
    for (int index = 0; index < initial_waiters; ++index)
      request_waiter(index);
    for (const auto column : {ready, partial})
    {
      world.BlockWorld.SetBlock({column.x * CHUNK_SIZE + 8, -40, 8}, 8);
      world.NotePendingLightBeforeMesh({column.x, 0, column.y}, -48, -33,
                                       "column_light_reconciliation_ready");
    }
    world.BlockWorld.SetBlock({24, 24, 8}, 8);
    world.NotePendingLightBeforeMesh({partial.x, 0, partial.y}, 16, 31,
                                     "column_light_reconciliation_partial");
    if (!install(ready, -3) || !install(partial, -3) ||
        world.HasCurrentColumnLightCoverage(partial, 16, 31))
      throw std::runtime_error("column-light control requires two current lower proofs and an unproved upper section");

    // Ordinary service used to inspect every pending range even with a clear
    // budget of one and all available terminal transitions exhausted.
    UWorld::ColumnLightMaintenanceObservation ordinary;
    const int ordinary_cleared = world.ClearPendingLightAfterMeshCommitted(1, &ordinary);
    if (ordinary_cleared != 0 || ordinary.pending_visits > visits_per_lane ||
        ordinary.sticky_visits > visits_per_lane ||
        ordinary.section_checks > 2 * visits_per_lane * profile_sections)
      throw std::runtime_error("ordinary column-light visit budget pending=" +
                               std::to_string(ordinary.pending_visits) +
                               " sticky=" + std::to_string(ordinary.sticky_visits));

    Json ticks = Json::array();
    for (int tick = 0; tick < ingress_ticks; ++tick)
    {
      request_waiter(initial_waiters + tick);
      if (tick == 3 && !install(partial, 1))
        throw std::runtime_error("column-light control did not install the upper proof");
      UWorld::ColumnLightMaintenanceObservation pass;
      const auto cleared = world.ReconcilePendingLightRanges(0, 0, &pass);
      const auto partial_range = world.PendingLightBeforeMesh.find(partial);
      const bool upper_pending = partial_range != world.PendingLightBeforeMesh.end() &&
                                 partial_range->second.Contains(1);
      const bool lower_pending = partial_range != world.PendingLightBeforeMesh.end() &&
                                 partial_range->second.Contains(-3);
      const bool ready_pending = world.IsPendingLightBeforeMesh(ready);
      const bool fresh_pending = world.IsPendingLightBeforeMesh({100 + initial_waiters + tick, 0});
      if (pass.pending_visits != visits_per_lane ||
          pass.section_checks > visits_per_lane * profile_sections || !fresh_pending ||
          (tick == 2 && (ready_pending || !upper_pending || lower_pending)) ||
          (tick == ingress_ticks - 1 && (ready_pending || upper_pending || lower_pending)))
        throw std::runtime_error("column-light reconciliation did not preserve bounded progress at tick " +
                                 std::to_string(tick));
      ticks.push_back({{"tick", tick + 1}, {"visited", pass.pending_visits},
                       {"section_checks", pass.section_checks}, {"retired", cleared},
                       {"ready_pending", ready_pending}, {"partial_lower_pending", lower_pending},
                       {"partial_upper_pending", upper_pending}, {"new_waiter_pending", fresh_pending}});
    }
    const auto sticky_storage = world.StickyRemeshAfterLight.RequestedStorage();
    const auto sticky_columns = world.StickyRemeshAfterLight.size();
    for (int index = 0; index < initial_waiters + ingress_ticks; ++index)
      world.RetirePendingLightBeforeMesh({100 + index, 0});
    if (world.PendingLightAfterMeshCursor || !world.PendingLightRepairScan.empty())
      throw std::runtime_error("retiring the ordinary cursor tail kept an invalid range iterator");

    // Recovery must see this first key even if ordinary cleanup just visited
    // it. Its proof is current but the ordinary legal-dark predicate is false.
    world.BlockWorld.SetBlock({9, -40, 8}, 8);
    world.NotePendingLightBeforeMesh({ready.x, 0, ready.y}, -48, -33,
                                     "mixed_column_light_reconciliation");
    for (int index = 0; index < initial_waiters - 1; ++index)
      request_waiter(index);
    if (!install(ready, -3) || !world.IsPendingLightBeforeMesh(ready) ||
        world.GetColumnRecords().Find(ready)->legal_dark_settled)
      throw std::runtime_error("mixed reconciliation needs a ready key for recovery only");
    Json mixed_ticks = Json::array();
    for (int tick = 0; tick < 3; ++tick)
    {
      request_waiter(initial_waiters - 1 + tick);
      UWorld::ColumnLightMaintenanceObservation ordinary_pass, recovery_pass;
      const int ordinarily_cleared = world.ClearPendingLightAfterMeshCommitted(1, &ordinary_pass);
      const bool ready_after_ordinary = world.IsPendingLightBeforeMesh(ready);
      const int recovery_cleared = world.ReconcilePendingLightRanges(0, 0, &recovery_pass);
      if (ordinary_pass.pending_visits != visits_per_lane ||
          recovery_pass.pending_visits != visits_per_lane ||
          ordinarily_cleared != 0 || ready_after_ordinary != (tick == 0) ||
          recovery_cleared != (tick == 0 ? 1 : 0) || world.IsPendingLightBeforeMesh(ready) ||
          !world.IsPendingLightBeforeMesh({100 + initial_waiters - 1 + tick, 0}))
        throw std::runtime_error("ordinary cleanup obscured the recovery-only target at tick " +
                                 std::to_string(tick));
      mixed_ticks.push_back({{"tick", tick + 1}, {"ordinary_visits", ordinary_pass.pending_visits},
                             {"recovery_visits", recovery_pass.pending_visits},
                             {"recovery_section_checks", recovery_pass.section_checks},
                             {"ready_after_ordinary", ready_after_ordinary},
                             {"recovery_retired", recovery_cleared}});
    }

    // A current band with no dark faces needs exactly one coverage pass.
    // Count input requests (including memo hits) relative to a direct call so
    // this control does not assume a particular number of light domains.
    auto &queue = *world.Persistence;
    const auto requests = [&] { return world.BlockWorld.GetLightInputValidationStats().requests; };
    const auto before = requests();
    if (world.IsPendingLightBeforeMesh(ready) ||
        !world.HasCurrentColumnLightCoverage(ready, -48, -33))
      throw std::runtime_error("relight admission needs a current lower proof");
    const auto one_pass = requests() - before;
    const auto skipped = world.GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN;
    const int queued = queue.GetPendingTerrainColumnRelightCount();
    const auto start = requests();
    if (queue.TryEnqueueTerrainColumnRelight(world, 0, 0, false, -48, -33))
      throw std::runtime_error("current lower proof did not suppress relight");
    const auto tried = requests() - start;
    const auto direct_start = requests();
    queue.EnqueueTerrainColumnRelight(0, 0, false, -48, -33, __FUNCTION__, &world);
    const auto direct = requests() - direct_start;
    if (!one_pass || tried != one_pass || direct != one_pass ||
        world.GetPhysicsTelemetryMutable().RelightSkippedNoOpEnqueueN != skipped + 2 ||
        queue.GetPendingTerrainColumnRelightCount() != queued)
      throw std::runtime_error("relight coverage requests per pass=" + std::to_string(one_pass) +
                               " try=" + std::to_string(tried) + " direct=" + std::to_string(direct));

    // The result is local to one admission. A new edit must invalidate it.
    world.BlockWorld.SetBlock({10, -40, 8}, 8);
    if (world.HasCurrentColumnLightCoverage(ready, -48, -33) ||
        !queue.TryEnqueueTerrainColumnRelight(world, 0, 0, false, -48, -33) ||
        queue.GetPendingTerrainColumnRelightCount() != queued + 1)
      throw std::runtime_error("changed lower proof failed to reach the relight queue");
    return {{"initial_waiters", initial_waiters}, {"visits_per_lane", visits_per_lane},
            {"profile_sections", profile_sections}, {"arrivals_per_tick", 1},
            {"ordinary_pending_visits", ordinary.pending_visits},
            {"ordinary_sticky_visits", ordinary.sticky_visits},
            {"ordinary_section_checks", ordinary.section_checks}, {"pressure_ticks", ticks},
            {"mixed_ordinary_and_recovery_ticks", mixed_ticks},
            {"sticky_storage", {{"inline_bytes", sizeof(world.StickyRemeshAfterLight)},
                                 {"old_inline_bytes", sizeof(std::unordered_set<glm::ivec2, UWorld::GroundColumnHash>)},
                                 {"alternation_flag_bytes", sizeof(world.ServiceStickyRemeshFirst)},
                                 {"ordinary_cursor_bytes", sizeof(world.PendingLightAfterMeshCursor)},
                                 {"live_columns", sticky_columns},
                                 {"requested_bytes", sticky_storage.requested},
                                 {"requested_profile_supported", sticky_storage.supported && !sticky_storage.overflow}}}};
  }

  static nlohmann::json HeldSectionPublication()
  {
    class CpuBinding final : public SectionRenderLightBinding
    {
    public:
      CpuBinding(uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                 const SectionRenderLightSnapshot &light)
          : SectionRenderLightBinding(epoch, geometry, light) {}
      std::array<uint32_t, 4> ShaderWords() const override { return {}; }
      bool IsLive() const override { return true; }
    };
    auto definitions = MakePipelineStorageDefinitions();
    UWorld world(nullptr, nullptr);
    world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
    world.BlockWorld.SetFluidDefinitions(definitions.get());
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.ProceduralTemplate.MinHeight = -48;
    world.ProceduralTemplate.MaxHeight = -33;
    world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
    world.SetSpawnPoint({8, -40, 8});
    auto render = world.GetRenderSettings();
    render.Lighting = LightingMode::Full;
    render.AsyncMeshing = false;
    render.GpuPackedMeshing = false;
    world.SetRenderSettings(render);
    const glm::ivec3 coord(0, -3, 0);
    world.BlockWorld.SetBlock({8, -40, 8}, 8);
    auto &cache = world.GetMeshService().GetCache();
    cache.SetRepairGuardWorld(&world.BlockWorld);
    cache.SetPrepareRenderLightFn([](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
                                    const SectionRenderLightSnapshot &light) {
      return std::make_shared<CpuBinding>(epoch, geometry, light);
    });
    cache.RebuildChunkImmediate(world.BlockWorld, *world.BlockRegistry, coord);
    const auto revision = cache.GetChunkMeshRevision(coord);

    const auto compare_readiness = [&] {
      const auto both = world.GetColumnReadiness(coord);
      if (both.lit != world.IsColumnLitReady(coord) ||
          both.render != world.IsColumnRenderReady(coord) ||
          (both.render && !both.lit))
        throw std::runtime_error("combined column readiness diverged");
      return both;
    };
    if (compare_readiness().render)
      throw std::runtime_error("held geometry cannot certify render readiness");
    const auto field_missing = world.ObserveRequiredPresentationBlocker(coord);
    if (!cache.IsGeometryAwaitingLight(coord) || cache.HasCpuMeshBuildInFlight(coord) ||
        cache.GetPublishCount(coord) != 0 || field_missing["owner"] != "geometry_awaiting_light" ||
        field_missing["waiting_for"] != "current_physical_light_field")
      throw std::runtime_error("held geometry did not identify its missing physical field: " + field_missing.dump());

    world.GetLightingPipeline().RelightChunk(world.BlockWorld, *world.BlockRegistry, coord, true, true);
    if (compare_readiness().render)
      throw std::runtime_error("unpublished geometry cannot certify render readiness");
    const auto settlement_missing = world.ObserveRequiredPresentationBlocker(coord);
    if (settlement_missing["owner"] != "geometry_awaiting_light" ||
        settlement_missing["waiting_for"] != "current_light_settlement" ||
        settlement_missing["physical_field_current"] != true || settlement_missing["settled"] != false)
      throw std::runtime_error("held geometry did not identify the missing settlement receipt: " + settlement_missing.dump());

    world.NoteChunkSliceLightCalculationSettled(coord);
    const auto ready_to_consume = world.ObserveRequiredPresentationBlocker(coord);
    cache.ConsumeGpuApplyBacklog(world.BlockWorld, *world.BlockRegistry, 8, 0, 0.0);
    if (ready_to_consume["next_transition"] != "consume_retained_geometry" ||
        cache.GetPublishCount(coord) != 1 || cache.IsGeometryAwaitingLight(coord) ||
        cache.GetChunkMeshRevision(coord) != revision ||
        !cache.IsPublishedMeshCurrentForInputs(coord, world.BlockWorld))
      throw std::runtime_error("held geometry was not consumed once after the current settlement");


    if (!compare_readiness().lit)
      throw std::runtime_error("published geometry must retain its light inputs");
    const auto batch = [&](bool combined) {
      const auto begin = std::chrono::steady_clock::now();
      int ready = 0;
      for (int i = 0; i < 200; ++i)
      {
        if (combined)
        {
          const auto state = world.GetColumnReadiness(coord);
          ready += int(state.lit) + int(state.render);
        }
        else
        {
          ready += int(world.IsColumnLitReady(coord));
          ready += int(world.IsColumnRenderReady(coord));
        }
      }
      const auto end = std::chrono::steady_clock::now();
      if (ready != 200 * (1 + int(world.IsColumnRenderReady(coord))))
        throw std::runtime_error("column readiness changed during read-only queries");
      return std::chrono::duration<double, std::milli>(end - begin).count();
    };
    std::vector<double> separate, combined;
    for (int i = 0; i < 11; ++i)
    {
      if (i % 2)
        combined.push_back(batch(true));
      separate.push_back(batch(false));
      if (!(i % 2))
        combined.push_back(batch(true));
    }
    std::sort(separate.begin(), separate.end());
    std::sort(combined.begin(), combined.end());
    std::cerr << "column_readiness calls=200 repeats=11 separate_ms=" << separate[5]
              << " combined_ms=" << combined[5] << '\n';

    // Keep both slots populated with waiters while an already-published
    // inside-focus target waits behind the original sticky prefix.
    world.SetRenderDistanceChunks(16);
    constexpr int waiters = 64;
    const auto add_waiter = [&](int index) {
      const glm::ivec2 column(1 + index / 8, 1 + index % 8);
      world.NotePendingLightBeforeMesh({column.x, 0, column.y}, -48, -33, "ordinary_sticky_control");
      world.NoteStickyRemeshAfterLight(column);
    };
    for (int index = 0; index < waiters; ++index)
      add_waiter(index);
    world.NoteStickyRemeshAfterLight({coord.x, coord.z});
    nlohmann::json ordinary = nlohmann::json::array();
    for (int tick = 0; tick < 3; ++tick)
    {
      add_waiter(waiters + tick);
      UWorld::ColumnLightMaintenanceObservation pass;
      const auto cleared = world.ClearPendingLightAfterMeshCommitted(1, &pass);
      const bool sticky = world.IsColumnStickyRemesh({coord.x, coord.z});
      if (pass.pending_visits > 32 || pass.sticky_visits > 32 ||
          sticky != (tick < 2) || cleared != (tick == 2 ? 1 : 0) ||
          !world.IsPendingLightBeforeMesh({1 + (waiters + tick) / 8, 1 + (waiters + tick) % 8}))
        throw std::runtime_error("ordinary sticky reconciliation failed at tick " + std::to_string(tick));
      ordinary.push_back({{"tick", tick + 1}, {"pending_visits", pass.pending_visits},
                          {"sticky_visits", pass.sticky_visits}, {"section_checks", pass.section_checks},
                          {"sticky_target_pending", sticky}});
    }

    // Give the ordinary lane a real legal-dark predecessor. The solver's
    // roof blocks sky into the lower section; MarkRelit owns the legal-dark
    // decision while its caller keeps the recorded pending range open.
    const glm::ivec3 dark(0, -3, -2);
    const glm::ivec2 dark_column(dark.x, dark.z);
    cache.SetPrepareRenderLightFn({});
    world.ProceduralTemplate.MaxHeight = -17;
    world.BlockWorld.SetVerticalProfile(world.ProceduralTemplate.GetVerticalProfile());
    for (int x = -16; x < 32; ++x)
      for (int z = dark.z * CHUNK_SIZE - 16; z < dark.z * CHUNK_SIZE + 32; ++z)
        world.BlockWorld.SetBlock({x, -17, z}, 8);
    world.BlockWorld.SetBlock({8, -40, dark.z * CHUNK_SIZE + 8}, 8);
    world.NotePendingLightBeforeMesh({dark.x, 0, dark.z}, -48, -33, "ordinary_legal_dark_control");
    world.GetLightingPipeline().RelightChunk(world.BlockWorld, *world.BlockRegistry, dark, true, true);
    world.NoteChunkSliceLightCalculationSettled(dark);
    cache.RebuildChunkImmediate(world.BlockWorld, *world.BlockRegistry, dark);
    const bool dirty_after_bake = cache.IsChunkMeshDirty(dark);
    world.MarkRelitChunksForMesh({dark}, true, {dark_column}, false, false, true);
    const bool dirty_after_install = cache.IsChunkMeshDirty(dark);
    const bool ordinary_successor_requested = !dirty_after_install;
    if (ordinary_successor_requested)
      world.MeshService->MarkDirty(dark);
    const bool dirty_before_consume = cache.IsChunkMeshDirty(dark);
    if (!dirty_before_consume)
      throw std::runtime_error("ordinary legal-dark fixture must own its actual requested mesh successor");
    const auto prior_dark_publications = cache.GetPublishCount(dark);
    cache.RebuildChunkImmediate(world.BlockWorld, *world.BlockRegistry, dark);
    const auto terminal_dark_publications = cache.GetPublishCount(dark);
    if (cache.IsChunkMeshDirty(dark) || cache.IsPendingGpuApply(dark) || cache.HasCpuMeshBuildInFlight(dark) ||
        terminal_dark_publications <= prior_dark_publications)
      throw std::runtime_error("ordinary legal-dark fixture requires an actual terminal mesh successor before maintenance");
    const auto *record = world.GetColumnRecords().Find(dark_column);
    const bool legal_dark = record && record->legal_dark_settled;
    const bool dark_pending = world.IsPendingLightBeforeMesh(dark_column);
    const bool dark_drawable = cache.HasDrawableGreedyMesh(dark) &&
                               cache.ChunkHasFullyDarkFace(dark) && !cache.ChunkHasLitDrawableFace(dark);
    const bool dark_current = cache.IsPublishedMeshCurrentForInputs(dark, world.BlockWorld);
    const bool field_current = world.HasCurrentColumnLightCoverage(dark_column, -48, -33);
    if (!legal_dark || !dark_pending || !dark_drawable || !dark_current || !field_current)
    {
      const nlohmann::json detail{{"legal_dark", legal_dark}, {"pending", dark_pending},
                                  {"dark_drawable", dark_drawable}, {"mesh_current", dark_current},
                                  {"field_current", field_current}, {"publications", cache.GetPublishCount(dark)}};
      throw std::runtime_error("ordinary control requires a real current baked legal-dark publication: " + detail.dump());
    }
    nlohmann::json dark_passes = nlohmann::json::array();
    for (int tick = 0; tick < 4; ++tick)
    {
      add_waiter(waiters + 3 + tick);
      UWorld::ColumnLightMaintenanceObservation pass;
      const auto cleared = world.ClearPendingLightAfterMeshCommitted(1, &pass);
      if (pass.pending_visits > 32 || pass.sticky_visits > 32 || pass.section_checks > 64 * 24)
        throw std::runtime_error("ordinary legal-dark cleanup exceeded its visit budget");
      dark_passes.push_back({{"tick", tick + 1}, {"pending_visits", pass.pending_visits},
                             {"sticky_visits", pass.sticky_visits}, {"section_checks", pass.section_checks},
                             {"retired", cleared}, {"legal_dark_still_pending", world.IsPendingLightBeforeMesh(dark_column)}});
    }
    if (world.IsPendingLightBeforeMesh(dark_column))
    {
      const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
      const auto &range = world.PendingLightBeforeMesh.at(dark_column);
      const auto *current = world.GetColumnRecords().Find(dark_column);
      const nlohmann::json detail{{"passes", dark_passes}, {"focus", {focus.x, focus.y, focus.z}},
          {"radius", world.GetStreamingFocusRadius()}, {"ticket_min_y", range.min_y}, {"ticket_max_y", range.max_y},
          {"legal_dark", current && current->legal_dark_settled}, {"mesh_current", cache.IsPublishedMeshCurrentForInputs(dark, world.BlockWorld)},
          {"dirty", cache.IsChunkMeshDirty(dark)}, {"dirty_band", world.MeshService->HasDirtyInColumnBand(dark_column, range.min_y, range.max_y)},
          {"gpu_pending", cache.IsPendingGpuApply(dark)}, {"inflight", cache.HasCpuMeshBuildInFlight(dark)},
          {"field_current", world.HasCurrentColumnLightCoverage(dark_column, -48, -33)},
          {"blocker", world.ObserveRequiredPresentationBlocker(dark)}};
      throw std::runtime_error("ordinary legal-dark target starved under continuous ingress: " + detail.dump());
    }
    return {{"field_missing", field_missing}, {"settlement_missing", settlement_missing},
            {"ready_to_consume", ready_to_consume}, {"published_once", true},
            {"ordinary_legal_dark_mesh_preparation", {{"dirty_after_bake", dirty_after_bake}, {"dirty_after_install", dirty_after_install},
                {"ordinary_successor_requested", ordinary_successor_requested}, {"dirty_before_consume", dirty_before_consume},
                {"successor_consumed", true}, {"prior_publications", prior_dark_publications},
                {"terminal_publications", terminal_dark_publications}, {"terminal_clean", true}}},
            {"ordinary_sticky_ticks", ordinary}, {"ordinary_legal_dark_ticks", dark_passes}};
  }

  static void CheckNearMeshGap(UWorld &world, glm::ivec3 focus, glm::ivec3 outside)
  {
    auto &mesh = world.GetMeshService();
    auto &blocks = world.BlockWorld;
    const auto &cache = mesh.GetCache();
    const auto gap = [&](bool underfeet, glm::ivec3 &witness) {
      // Mutation and publication below deliberately share one query epoch.
      return HasNearMeshGap(mesh, blocks, focus, underfeet, witness);
    };
    glm::ivec3 witness{};
    if (!mesh.IsChunkMeshDirty(focus) || !mesh.HasDrawableGreedyMesh(focus) ||
        mesh.GetChunkMeshRevision(focus) <= cache.GetMeshPublishRevs(focus).geom_rev)
      throw std::runtime_error("near-gap control needs a retained drawable awaiting remesh");
    // The original, unmeshed focus is now three columns behind the camera.
    mesh.BeginHoleQueryFrame(focus);
    if (!mesh.FindNearestMissingGreedyMesh(blocks, focus, 3, witness) ||
        witness != outside || gap(false, witness) || !gap(true, witness) ||
        witness != focus)
      throw std::runtime_error("near-gap radius, retained drawable or underfeet control");

    const auto nearest_gap = focus + glm::ivec3(0, 0, 1);
    const auto edge = focus + glm::ivec3(0, 0, 2);
    blocks.SetBlock(edge * CHUNK_SIZE + glm::ivec3(8), 8);
    if (!gap(false, witness) || witness != edge)
      throw std::runtime_error("near-gap detector missed a cold slice at radius two");
    blocks.SetBlock(nearest_gap * CHUNK_SIZE + glm::ivec3(8), 8);
    if (!gap(false, witness) || witness != nearest_gap || mesh.HasGreedyMesh(nearest_gap))
      throw std::runtime_error("near-gap detector did not select the cold radius-one slice");

    world.GetLightingPipeline().FillAllLoadedChunks(blocks);
    const auto publish = [&](glm::ivec3 coord) {
      world.NoteChunkSliceLightCalculationSettled(coord);
      mesh.RebuildChunkImmediate(blocks, world.GetBlockRegistry(), coord);
      if (!mesh.HasDrawableGreedyMesh(coord))
        throw std::runtime_error("near-gap control publication failed");
    };
    publish(focus);
    if (!gap(false, witness) || witness != nearest_gap)
      throw std::runtime_error("republishing the retained mesh hid a different gap");
    publish(nearest_gap);
    if (!gap(false, witness) || witness != edge)
      throw std::runtime_error("first publication hid the remaining radius-two gap");
    publish(edge);
    if (gap(false, witness))
      throw std::runtime_error("near-gap detector retained a resolved witness");
  }

  static void CheckForwardGeometryAdmission(UWorld &world, glm::ivec3 focus)
  {
    auto &mesh = world.GetMeshService();
    auto &cache = mesh.GetCache();
    world.LastMovementDirXz = {1.0f, 0.0f};
    world.LastMovementSpeed = world.GetProceduralSettings().MovementPrefetchThreshold + 1.0f;
    cache.SetMeshRebuildFocus({focus.x, 0, focus.z}, 4);
    // The existing radius-zero census drives admission but cannot see these
    // predecessors. A closer column behind the player must not win a slot.
    const std::array<glm::ivec3, 4> coords{{
        focus + glm::ivec3(2, 0, 0), focus + glm::ivec3(3, 0, 0),
        focus + glm::ivec3(4, 0, 0), focus - glm::ivec3(2, 0, 0)}};
    std::array<uint64_t, 4> Revisions{};
    for (const auto coord : coords)
      world.BlockWorld.SetBlock(coord * CHUNK_SIZE + glm::ivec3(8), 8);
    world.GetLightingPipeline().FillAllLoadedChunks(world.BlockWorld);
    for (const auto coord : coords)
    {
      world.NoteChunkSliceLightCalculationSettled(coord);
      mesh.RebuildChunkImmediate(world.BlockWorld, world.GetBlockRegistry(), coord);
      if (!mesh.HasDrawableGreedyMesh(coord) || mesh.IsChunkMeshDirty(coord))
        throw std::runtime_error("forward admission needs a clean drawable predecessor");
    }
    for (const auto coord : coords)
      world.BlockWorld.SetBlock(coord * CHUNK_SIZE + glm::ivec3(9, 8, 8), 8);
    world.GetLightingPipeline().FillAllLoadedChunks(world.BlockWorld);
    for (size_t i = 0; i < coords.size(); ++i)
    {
      const auto coord = coords[i];
      world.NoteChunkSliceLightCalculationSettled(coord);
      cache.MarkDirtyPriority(coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
      Revisions[i] = mesh.GetChunkMeshRevision(coord);
      if (Revisions[i] <= cache.GetMeshPublishRevs(coord).geom_rev)
        throw std::runtime_error("forward admission requires a changed geometry input");
    }
    if (mesh.DropRemeshDirtyBeyondRadius(focus, 1, 2, true) != 4)
      throw std::runtime_error("forward admission must start with four shed remesh owners");
    for (int pass = 0; pass < 2; ++pass)
    {
      if (pass == 1)
      {
        // Only one approaching remesh remains. Simulate a clean census.
        world.UnfinishedVisualCache.unfinished_keys.clear();
        if (!world.PendingLightBeforeMesh.empty())
          throw std::runtime_error("isolated forward admission has unrelated light demand");
        const auto moving = world.ReadWorldRecordDomain(8);
        const auto bound = moving.FocusUpper();
        auto idle = moving;
        idle.moving = false;
        if (!bound || bound->keys != ColumnWorldRecordDomain::ForwardSlots ||
            moving.Same(idle) || !idle.FocusUpper() || idle.FocusUpper()->calls)
          throw std::runtime_error("empty census must account for forward slots only in motion");
      }
      world.AdmitUnfinishedVisualDemand(8);
      for (size_t i = 0; i < coords.size(); ++i)
      {
        const auto coord = coords[i];
        int32_t index = -1, size = 0;
        const bool expected = i < (pass == 0 ? 2u : 3u);
        if (cache.GetDirtyQueueTrace(coord, index, size) != (expected ? 2 : 0) ||
            mesh.GetChunkMeshRevision(coord) != Revisions[i] ||
            !mesh.HasDrawableGreedyMesh(coord))
          throw std::runtime_error("forward admission lost priority, budget, revision or predecessor");
      }
    }
    CheckNearMeshGap(world, coords[1], focus);
  }

  static void CheckIdleApproachFirstMesh()
  {
    auto definitions = MakePipelineStorageDefinitions();
    UWorld world(nullptr, nullptr);
    world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
    world.BlockWorld.SetFluidDefinitions(definitions.get());
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){ return true; });
    world.AllowProceduralFill = false;
    ProceduralSettings settings;
    settings.Generator = ProceduralGenerator::Flat;
    settings.MinHeight = 0;
    settings.MaxHeight = CHUNK_SIZE - 1;
    settings.FillWater = false;
    settings.AsyncChunkIo = settings.AsyncChunkGeneration = settings.AsyncRelight = false;
    world.SetProceduralSettings(settings);
    RenderSettings render;
    render.Lighting = LightingMode::Flat;
    render.LightingModeExplicit = true;
    render.AsyncMeshing = render.GpuPackedMeshing = false;
    world.SetRenderSettings(render);
    world.LightingPipeline = ULightingPipelineFactory::Create(LightingMode::Flat);
    world.SetSpawnPoint(glm::vec3(8));
    world.EffectiveRenderDistance = 4;
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const auto section = focus + glm::ivec3(-5, 0, 5);
    world.BlockWorld.SetBlock(section * CHUNK_SIZE + glm::ivec3(8), 8);
    world.GetLightingPipeline().FillAllLoadedChunks(world.BlockWorld);
    world.NoteChunkSliceLightCalculationSettled(section);
    auto &mesh = world.GetMeshService();
    auto &cache = mesh.GetCache();
    MeshWorkAdmission admission{};
    admission.dirty_admit_budget = 0;
    cache.SetMeshWorkAdmission(admission);
    world.CountUnfinishedVisualNear(focus, world.GetStreamingFocusRadius());
    if (mesh.GetChunkMeshRevision(section) || mesh.IsChunkMeshDirty(section) ||
        mesh.HasMeshSatisfyingColumnReady(section) ||
        world.GetFocusRingVisualCensus().Get(FocusColumnVisualClass::MissingMesh) != 1)
      throw std::runtime_error("expected a loaded first mesh with no revision or owner at RD+1");
    world.AdmitUnfinishedVisualDemand(1);
    if (!mesh.IsChunkMeshDirty(section))
      throw std::runtime_error("idle RD+1 first publication lost under zero remesh budget");
    const auto revision = mesh.GetChunkMeshRevision(section);
    world.AdmitUnfinishedVisualDemand(1);
    if (!mesh.IsChunkMeshDirty(section) || mesh.GetChunkMeshRevision(section) != revision)
      throw std::runtime_error("idle recovery reordered an existing first mesh");
  }

  static void CheckMovingFirstMeshBelowAir()
  {
    auto definitions = MakePipelineStorageDefinitions();
    UWorld world(nullptr, nullptr);
    world.BlockRegistry = std::make_unique<UBlockRegistry>(nullptr, definitions);
    world.BlockWorld.SetFluidDefinitions(definitions.get());
    world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){ return true; });
    world.AllowProceduralFill = false;
    ProceduralSettings settings;
    settings.Generator = ProceduralGenerator::Flat;
    settings.MinHeight = -4 * CHUNK_SIZE;
    settings.MaxHeight = 5 * CHUNK_SIZE - 1;
    // Include the terrain below the camera in the sea-level visibility band.
    settings.FillWater = true;
    settings.SeaLevel = 0;
    settings.AsyncChunkIo = settings.AsyncChunkGeneration = settings.AsyncRelight = false;
    world.SetProceduralSettings(settings);
    RenderSettings render;
    render.Lighting = LightingMode::Flat;
    render.LightingModeExplicit = true;
    render.AsyncMeshing = render.GpuPackedMeshing = false;
    world.SetRenderSettings(render);
    world.LightingPipeline = ULightingPipelineFactory::Create(LightingMode::Flat);
    world.SetSpawnPoint(glm::vec3(-161.0f, 74.0f, 51.0f));
    world.EffectiveRenderDistance = 4;
    world.LastMovementDirXz = {-1.0f, 0.0f};
    world.LastMovementSpeed = settings.MovementPrefetchThreshold + 1.0f;
    const auto focus = UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
    const glm::ivec3 surface(-15, 1, 6), air(-15, 4, 6);
    for (int cy = -4; cy <= air.y; ++cy)
      world.BlockWorld.GetChunkManager().EnsureChunk({air.x, cy, air.z});
    world.BlockWorld.SetBlock(surface * CHUNK_SIZE + glm::ivec3(8), 8);
    world.GetLightingPipeline().FillAllLoadedChunks(world.BlockWorld);
    world.NoteChunkSliceLightCalculationSettled(surface);
    auto &mesh = world.GetMeshService();
    mesh.GetCache().SetMeshRebuildFocus({focus.x, 0, focus.z}, 4);
    MeshWorkAdmission admission{};
    admission.dirty_admit_budget = 8;
    mesh.GetCache().SetMeshWorkAdmission(admission);
    world.CountUnfinishedVisualNear({focus.x, 0, focus.z}, world.GetStreamingFocusRadius());
    if (focus != glm::ivec3(-11, 4, 3) || mesh.IsChunkMeshDirty(air) ||
        mesh.IsChunkMeshDirty(surface) || mesh.HasMeshSatisfyingColumnReady(surface) ||
        world.GetFocusRingVisualCensus().Get(FocusColumnVisualClass::MissingMesh) != 1)
      throw std::runtime_error("expected one missing surface below an empty camera slice, found " +
          std::to_string(world.GetFocusRingVisualCensus().Get(FocusColumnVisualClass::MissingMesh)));
    const int admitted = world.AdmitUnfinishedVisualDemand(8);
    if (admitted != 1 || !mesh.IsChunkMeshDirty(surface) || mesh.IsChunkMeshDirty(air))
      throw std::runtime_error("moving RD4 first mesh admitted=" + std::to_string(admitted) +
          " surface=" + std::to_string(mesh.IsChunkMeshDirty(surface)) +
          " air=" + std::to_string(mesh.IsChunkMeshDirty(air)));
  }

  static nlohmann::json VisualAdmissionHeightRanges(){
    CheckIdleApproachFirstMesh();
    CheckMovingFirstMeshBelowAir();
    auto definitions=MakePipelineStorageDefinitions();
    nlohmann::json cases=nlohmann::json::array();
    for(const auto [min_y,max_y]:std::array<std::pair<int,int>,4>{{{-48,-33},{-16,-1},{-16,15},{16,47}}}){
      UWorld world(nullptr,nullptr);
      world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
      world.BlockWorld.SetFluidDefinitions(definitions.get());
      world.BlockWorld.SetKnownOpenSkyAbsentQuery([](glm::ivec3){return true;});
      world.AllowProceduralFill=false;
      ProceduralSettings settings;settings.Generator=ProceduralGenerator::Flat;
      settings.MinHeight=min_y;settings.MaxHeight=max_y;settings.FillWater=false;
      settings.AsyncChunkIo=false;settings.AsyncChunkGeneration=false;settings.AsyncRelight=false;
      world.SetProceduralSettings(settings);
      RenderSettings render;render.Lighting=LightingMode::Flat;render.LightingModeExplicit=true;
      render.AsyncMeshing=false;render.GpuPackedMeshing=false;world.SetRenderSettings(render);
      world.LightingPipeline=ULightingPipelineFactory::Create(LightingMode::Flat);
      const glm::ivec3 cell(-1,min_y,-1);
      const auto section=UChunkManager::WorldToChunk(cell);
      world.SetSpawnPoint(glm::vec3(cell));world.BlockWorld.SetBlock(cell,8);
      const int unfinished=world.CountUnfinishedVisualNear(section,0);
      MeshWorkAdmission admission{};admission.dirty_admit_budget=8;
      world.GetMeshService().GetCache().SetMeshWorkAdmission(admission);
      const auto input=world.ReadWorldRecordDomain(1);
      const auto bound=input.FocusUpper();
      if (!bound && !ColumnRecordNativeNodeProfileSupported())
        throw std::runtime_error(
            "height range pre-admission world domain requires a supported MSVC STL "
            "node layout (see ColumnRecordNodeLayout.h)");
      if(!bound || input.unfinished!=1 || input.pending || bound->keys!=3 ||
         bound->visits!=3ull*(FloorDiv(max_y,CHUNK_SIZE)-FloorDiv(min_y,CHUNK_SIZE)+1))
        throw std::runtime_error("height range pre-admission world domain");
      const int admitted=world.AdmitUnfinishedVisualDemand(1);
      const bool queued=world.GetMeshService().IsChunkMeshDirty(section);
      if(unfinished!=1 || admitted!=1 || !queued)throw std::runtime_error(
          "height range admission unfinished="+std::to_string(unfinished)+
          " admitted="+std::to_string(admitted)+" queued="+std::to_string(queued));
      const auto bytes=world.GetColumnRecords().GetAllocationSnapshot().live_bytes;
      if(bytes>bound->bytes)throw std::runtime_error("height range world storage");
      CheckForwardGeometryAdmission(world, section);
      cases.push_back({{"min_y",min_y},{"max_y",max_y},{"unfinished",unfinished},
                       {"admitted",admitted},{"queued",queued},{"keys",bound->keys},
                       {"visits",bound->visits},{"bytes",bytes},{"byte_bound",bound->bytes}});
    }
    return cases;
  }
  static void Prepare(UWorld &world,const std::shared_ptr<UBlockDefinitionStorage> &definitions,ProceduralSettings settings){
    world.BlockDefinitions=definitions;world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,definitions);
    world.ProceduralTemplate=std::move(settings);world.WorldgenOwnerPackId=std::string(1536,'o');
    world.LightingPipeline.reset();
    world.RebuildWorldGenPipeline();
  }
  static void Rebuild(UWorld &world){world.RebuildWorldGenPipelineFromResolvedSources();}
  static void Clear(UWorld &world){world.WorldGen.reset();world.LightingPipeline.reset();}
  static PipelineTransitionDomain TransitionInput(const UWorld &world){return {RuntimeSettingsTextCapacityBytes(world.ProceduralTemplate),ExternalStringCapacityBytes(world.WorldgenOwnerPackId),true,false,true,false};}
  static IUWorldGenPipeline *Generator(UWorld &world){return world.WorldGen.get();}
  static void Light(UWorld &world,int kind){
    if(kind==2)world.LightingPipeline=std::make_unique<UFullLightingPipeline>();
    else world.LightingPipeline=ULightingPipelineFactory::Create(kind==1?LightingMode::Flat:LightingMode::Full);
  }
  static WorldOwnedStorageSnapshot Source(const UWorld &world){return world.InspectOwnedGeneratorsAndCallbacks(nullptr,nullptr,true);}
  static WorldGenContext &Context(UWorld &world){return static_cast<UComposableWorldGenerator*>(world.WorldGen.get())->GetContext();}
  static void Begin(UWorld &world){static_cast<UComposableWorldGenerator*>(world.WorldGen.get())->BeginChunkCoarseCache(0,0,24);}
  static void End(UWorld &world){static_cast<UComposableWorldGenerator*>(world.WorldGen.get())->EndChunkCoarseCache();}
  static void Spawn(UWorld &world){glm::vec3 result{};world.WorldGen->TickSpawnResolve(world.BlockWorld,*world.BlockRegistry,0,0,0,result);}
  static void InvokeDirtyWithoutWork(UWorld &world){world.CooperativeBulkGenerating=true;Context(world).OnColumnMeshDirty(0,0,0,15);world.CooperativeBulkGenerating=false;}
  static bool ContextControls(UWorld &world){
    auto &ctx=Context(world);ObjectFeatureConfig foreign_features;
    const auto *features=ctx.ObjectFeatures;ctx.ObjectFeatures=&foreign_features;const bool foreign_feature=!Source(world).supported;ctx.ObjectFeatures=features;
    auto original=std::move(world.BlockRegistry);world.BlockRegistry=std::make_unique<UBlockRegistry>(nullptr,world.BlockDefinitions);
    const bool foreign_registry=!Source(world).supported;world.BlockRegistry=std::move(original);
    size_t calls{};world.SetOnBlockRegistryChanged([padding=std::array<char,1024>{},&calls](){++calls;(void)padding;});
    const bool unknown_callback=!Source(world).supported && !calls;world.SetOnBlockRegistryChanged({});
    world.SetOnAfterWorldDataLoaded(CoreAfterWorldLoadedCallback{nullptr});
    const bool null_owner=!Source(world).supported;world.SetOnAfterWorldDataLoaded({});
    world.BlockWorld.GetChunkManager().SetBeforeChunkAllocationFn([&](){++calls;});
    const bool foreign_hook=!Source(world).supported && !calls;world.BlockWorld.GetChunkManager().SetBeforeChunkAllocationFn({});
    return foreign_feature && foreign_registry && unknown_callback && null_owner && foreign_hook && Source(world).supported;
  }
};
inline ProceduralSettings WorldOwnedFixtureSettings(size_t descriptor){
  ProceduralSettings settings;UWorldGeneratorRegistry::Get(descriptor).ApplyDefaults(settings);
  settings.MinHeight=0;settings.MaxHeight=16;settings.FillWater=false;
  settings.SeedText=std::string(4096,'s');settings.WorldGenPackId=std::string(3072,'p');settings.WorldGenPresetId=std::string(2048,'r');return settings;
}
inline WorldGenContentSnapshot WorldOwnedFixtureContent(int image){
  auto content=CaptureWorldGenContentSnapshot();auto pack=std::make_shared<WorldGenPack>();
  pack->BiomeMode=image?WorldGenBiomeMode::Image:WorldGenBiomeMode{};content.Pack=pack;
  content.Features=std::make_shared<ObjectFeatureConfig>();return content;
}
inline nlohmann::json RunWorldOwnedStorageProbe(){
  using Json=nlohmann::json;const auto require=[](bool b,const char *s){if(!b)throw std::runtime_error(s);};
  const auto layout=GetWorldOwnedStorageLayout();auto definitions=MakePipelineStorageDefinitions();Json cases=Json::array();
  for(int image=0;image<2;++image){UWorldGenContentPinScope pin(WorldOwnedFixtureContent(image));
    for(size_t descriptor=0;descriptor<UWorldGeneratorRegistry::Count();++descriptor){
      UWorld world(nullptr,nullptr);WorldOwnedStorageProbe::Prepare(world,definitions,WorldOwnedFixtureSettings(descriptor));
      WorldOwnedStorageProbe::Rebuild(world);WorldOwnedStorageProbe::Light(world,3);const auto cold=WorldOwnedStorageProbe::Source(world);
      require(cold.supported && cold.borrowed_context_matches,"actual world source profile");
      const auto input=WorldOwnedStorageProbe::TransitionInput(world);const auto upper=BoundWorldOwnedStorageTransition(cold,input,true);
      require(upper.supported && !BoundWorldOwnedStorageTransition(cold,input,false).supported,"world pinned factory source history required");
      require(!WorldOwnedStorageProbe::Generator(world)->InspectRetainedStorage(true).supported,"W10 TLS profile still rejects world callback history");
      WorldOwnedStorageProbe::InvokeDirtyWithoutWork(world);WorldOwnedStorageProbe::Begin(world);const auto active=WorldOwnedStorageProbe::Source(world);
      WorldOwnedStorageProbe::End(world);require(WorldOwnedStorageProbe::Source(world).generation.requests==cold.generation.requests,"world cache retirement exact");
      WorldOwnedStorageProbe::Spawn(world);const auto spawn=WorldOwnedStorageProbe::Source(world);
      require(active.supported && spawn.supported && spawn.generation.requests[4]>0 && WorldOwnedStorageProbe::ContextControls(world),"world active/spawn/context/callback controls");
      std::array<size_t,10> captures{},requests{};for(size_t i=0;i<captures.size();++i){captures[i]=cold.callbacks[i].capture_inline;requests[i]=cold.callbacks[i].requests;require(!requests[i],"current named raw-owner callbacks are inline");}
      cases.push_back({{"descriptor",descriptor},{"image_mode",image},{"cold",cold.generation.requests},{"active",active.generation.requests},{"spawn",spawn.generation.requests},
        {"callback_capture_inline",captures},{"callback_requests",requests},{"lighting_requests",cold.lighting_requests},{"lighting_kind",cold.lighting_kind},{"transition_upper",upper.additional_requests}});
    }
  }
  UWorld world(nullptr,nullptr),second(nullptr,nullptr);const auto first=WorldOwnedStorageProbe::Source(world),other=WorldOwnedStorageProbe::Source(second);
  require(first.supported && other.supported,"fresh world query constructs no generator");
  std::vector<const WorldOwnedStorageSnapshot*> views{&first,&other};const auto joined=JoinWorldOwnedStorage(views,2,true,true);
  auto aliases=views;for(int i=0;i<64;++i)aliases.push_back(&first);const auto repeated=JoinWorldOwnedStorage(aliases,2,true,true);
  auto conflict=first;conflict.lighting_requests++;std::vector<const WorldOwnedStorageSnapshot*> bad{&first,&conflict,&other};
  auto missing=views;missing.pop_back();auto huge=first;huge.generation.requests[0]=SIZE_MAX;
  std::vector<const WorldOwnedStorageSnapshot*> overflowing{&huge,&other};
  const bool controls=joined.supported && joined.worlds==2 && repeated.supported && repeated.requested==joined.requested &&
    !JoinWorldOwnedStorage(views,2,false,true).supported && !JoinWorldOwnedStorage(views,2,true,false).supported &&
    !JoinWorldOwnedStorage(missing,2,true,true).supported && !JoinWorldOwnedStorage(bad,2,true,true).supported &&
    JoinWorldOwnedStorage(overflowing,2,true,true).overflow && !world.InspectOwnedGeneratorsAndCallbacks(nullptr,nullptr,false).supported;
  require(controls,"world identity/domain/coverage/missing/alias/overflow controls");
  return {{"schema","world-owned-storage.v1"},{"status","PASS"},{"generation_layout",layout.generation.widths},{"lighting_layout",layout.lighting},
    {"parent_inline",{layout.world_inline,layout.block_world_inline,layout.function_inline}},{"cases",cases},{"fresh_query_no_generator",true},
    {"raw_owner_callbacks_only",true},{"context_and_unknown_callback_controls",true},{"identity_domain_coverage_controls",controls},
    {"scope","Actual private world generation/lighting factories and ten stored callbacks. Whole generator and GPU lighting parent once;parent world/BlockWorld/function shells,borrowed resources,other callbacks/threads/CRT/GPU/process remain separately supplied source terms."}};
}
} // namespace cutum
