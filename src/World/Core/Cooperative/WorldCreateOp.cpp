#include "World/Core/Cooperative/IUCooperativeWorldOp.h"
#include "World/Core/Cooperative/CooperativeOpsInternal.h"

#include "Blocks/BlockRegistry.h"
#include "Core/FrameDeadline.h"
#include "Core/Jobs/JobThreadBudget.h"
#include "Core/Jobs/JobThreadPool.h"
#include "Core/Memory/RootStorageSource.h"
#include "Core/Platform/Log.h"
#include "Core/QA/IUNativeQaHook.h"
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "Diagnostics/MemoryAccounting/SettingsTextBudget.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkGenerationToken.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/CooperativeParallelGenState.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/SessionTerrainColumn.h"
#include "World/Core/World.h"
#include "World/Core/WorldLoadDiagnostics.h"
#include "World/Diagnostics/EnterLitDiagnostics.h"
#include "World/Fluids/FluidColumnSummary.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/ChunkLighting.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Objects/ObjectLibrary.h"
#include "World/Persistence/OwnershipSnapshot.h"
#include "World/Persistence/WorldPersistence.h"
#include "World/Persistence/WorldQuarantineService.h"
#include "World/Persistence/WorldSaveRelocation.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnStreamingDriver.h"
#include "World/Streaming/CooperativeDirtyPatch.h"
#include "World/Streaming/EnterVisualWarmupPolicy.h"
#include "World/Streaming/MeshDeliveryBudget.h"
#include "World/Streaming/RequiredWorldDomain.h"
#include "World/Streaming/WorldStreaming.h"
#include "WorldGen/Core/CooperativePopulateDispatch.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "WorldGen/Core/IUWorldGenPipeline.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "WorldGen/Core/WorldGenSets.h"
#include "WorldGen/Pipelines/WorldGenStageRunner.h"
#include "WorldGen/Stages/WorldGenStages.h"
#include "glog/logging.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <unordered_set>

namespace cutum
{
using namespace cooperative_ops_internal;

void UWorldCooperativeSession::FinishHeadlessCreate(UWorld &world)
{
  world.SetLightingRelightDeferred(false);
  world.SetLightingSkylightBulkComplete(false);
  world.BlockCounter.MarkNeedsRecount();

  bool has_terrain_chunks = false;
  world.BlockWorld.GetChunkManager().ForEachChunk(
      [&](const UChunk &) { has_terrain_chunks = true; });
  world.BlockWorldReady = has_terrain_chunks || world.CachedBlockCount > 0;
  CurrentPhase = Phase::Done;
  Active = false;
}


void UWorldCooperativeSession::BeginCreate(UWorld &world,
                                           const std::string &world_name,
                                           const bool prepare_visuals)
{
  world.OwnershipWriteBlocked = false;
  world.OwnershipRecoveryNotice = false;
  ResetForOperation();
  Kind = WorldCoopKind::Create;
  Active = true;
  BeginInputSource(world);
  PrepareCreateVisuals = prepare_visuals;
  TargetWorldName = world_name;
  CurrentPhase = Phase::Init;
  TimedPhaseId = "init";
  OperationStartedAt = std::chrono::steady_clock::now();
  PhaseStartedAt = OperationStartedAt;
  (void)world;
}


void UWorldCooperativeSession::InitGenerationGrid(
    UWorld &world, const bool center_on_load_focus)
{
  InvalidateGenerationPlanSource();
  Gen.GridReady=false;
  const auto focus=center_on_load_focus?world.GetPreferredLoadFocusBlock():glm::ivec3(0);
  const int collision=world.PhysicsFlags.EnableCollisionReadinessGate?world.PhysicsBudgetConfig.CollisionSafetyRadiusChunks:1;
  const auto plan=CooperativeGenerationGrid::From(focus.x,focus.z,world.RenderDistanceChunks,collision,kStreamUnloadMarginChunks);
  if(!plan)throw std::length_error("Cooperative generation grid exceeds coordinate or progress domain");
  if (!world.WorldGen)
  {
    world.RebuildWorldGenPipeline();
  }
  else if (world.ObjectLibrary && world.BlockRegistry)
  {
    world.ObjectLibrary->RebindBlockIds(*world.BlockRegistry);
  }
  Gen.GenCenterX=focus.x;Gen.GenCenterZ=focus.z;
  const int min_x=int(plan->blocks.min_x),max_x=int(plan->blocks.max_x),min_z=int(plan->blocks.min_z),max_z=int(plan->blocks.max_z);
  Gen.GenPatchMinX = min_x;
  Gen.GenPatchMaxX = max_x;
  Gen.GenPatchMinZ = min_z;
  Gen.GenPatchMaxZ = max_z;

  Gen.GenColumnQueue.clear();
  Gen.GenColumnQueue.reserve(static_cast<size_t>(plan->samples));
  for (int64_t x = min_x; x <= max_x; ++x)
  {
    for (int64_t z = min_z; z <= max_z; ++z)
    {
      Gen.GenColumnQueue.push_back({int(x), int(z)});
    }
  }
  std::sort(Gen.GenColumnQueue.begin(), Gen.GenColumnQueue.end(),
            [this](const GenColumnEntry &a, const GenColumnEntry &b)
            {
              const int64_t ax=int64_t(a.X)-Gen.GenCenterX,az=int64_t(a.Z)-Gen.GenCenterZ,bx=int64_t(b.X)-Gen.GenCenterX,bz=int64_t(b.Z)-Gen.GenCenterZ;
              const int64_t da=ax*ax+az*az,db=bx*bx+bz*bz;
              return da < db;
            });

  Gen.GenColumnIndex = 0;
  Gen.GenTotalColumns = static_cast<int>(Gen.GenColumnQueue.size());
  Gen.GenDoneColumns = 0;

  Gen.GenChunkQueue.clear();
  Gen.GenChunkScheduleIndex = 0;
  delete ParallelGen;
  ParallelGen = nullptr;
  const auto chunk_bounds = TerrainColumnRectangle::FromBlocks(min_x, max_x, min_z, max_z);
  const int min_cx = static_cast<int>(chunk_bounds.min_x);
  const int max_cx = static_cast<int>(chunk_bounds.max_x);
  const int min_cz = static_cast<int>(chunk_bounds.min_z);
  const int max_cz = static_cast<int>(chunk_bounds.max_z);
  Gen.GenChunkQueue.reserve(static_cast<size_t>(*plan->columns.CheckedCount()));
  for (int cx = min_cx; cx <= max_cx; ++cx)
  {
    for (int cz = min_cz; cz <= max_cz; ++cz)
    {
      Gen.GenChunkQueue.push_back({cx, cz});
    }
  }
  std::sort(Gen.GenChunkQueue.begin(), Gen.GenChunkQueue.end(),
            [this](const GenChunkEntry &a, const GenChunkEntry &b)
            {
              const int64_t ax = int64_t(a.Cx) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t az = int64_t(a.Cz) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t bx = int64_t(b.Cx) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t bz = int64_t(b.Cz) * CHUNK_SIZE + CHUNK_SIZE / 2;
              const int64_t da = (ax - Gen.GenCenterX) * (ax - Gen.GenCenterX) +
                             (az - Gen.GenCenterZ) * (az - Gen.GenCenterZ);
              const int64_t db = (bx - Gen.GenCenterX) * (bx - Gen.GenCenterX) +
                             (bz - Gen.GenCenterZ) * (bz - Gen.GenCenterZ);
              return da < db;
            });
  if (world.GetProceduralSettings().AsyncChunkGeneration)
  {
    // Parallel generation commits complete chunks, so its progress numerator
    // advances by CHUNK_SIZE squared per result rather than one column entry.
    Gen.GenTotalColumns =
        static_cast<int>(plan->worker_samples);
  }
  Gen.GridReady=true;
  if(!world.GetProceduralSettings().AsyncChunkGeneration)PublishGenerationPlanSource(world);
}

bool UWorldCooperativeSession::EnsureParallelGenerationInfrastructure(
    UWorld &world)
{
  const auto clock=world.BlockWorld.GetChunkManager().GetInputRevisionIdentity();
  if(WorkerSources&&(WorkerWorld!=&world||WorkerClock.expired()||WorkerClock.owner_before(clock)||clock.owner_before(WorkerClock)))
  {
    if(WorkerSources->bank.Read().leased)return false;
    WorkerSources.reset();WorkerWorld=nullptr;WorkerClock.reset();
  }
  if(!WorkerSources){WorkerSources=std::make_shared<GenerationResultSourceOwner>();WorkerWorld=&world;WorkerClock=clock;}
  if (!ParallelGen)
  {
    ParallelGen = new CooperativeParallelGenState();
  }
  if (!ParallelGen->Populator ||
      ParallelGen->PopulatorObjectLibrary != world.ObjectLibrary || ParallelGen->PopulatorRegistry!=world.BlockRegistry.get())
  {
    const auto work=ParallelGen->Pool.GetSnapshot();
    if(work.pending || work.active)return false;
    ParallelGen->Populator = std::make_unique<UPipelineChunkPopulator>(
        *world.BlockRegistry, world.ObjectLibrary, world.WorldgenOwnerPackId);
    ParallelGen->PopulatorObjectLibrary = world.ObjectLibrary;
    ParallelGen->PopulatorRegistry=world.BlockRegistry.get();
  }
  return !ParallelGen->Cancelled.load(std::memory_order_acquire);
}

bool UWorldCooperativeSession::AdvanceParallelGeneration(UWorld &world,
                                                         int budget)
{
  NoteInputWorld(world);
  if(!Input.WorldBound || Input.World!=&world)return false;
  if(!EnsureParallelGenerationInfrastructure(world))return false;
  if (!ParallelGen || !ParallelGen->Populator)
  {
    return AdvanceGeneration(world, budget);
  }

  world.SetCooperativeBulkGenerating(true);
  CooperativeSettingsStorage::Scheduling scheduling;
  const ProceduralSettings settings = world.GetProceduralSettings();
  PublishGenerationPlanSource(world,&settings);
  const std::size_t max_inflight = ParallelGen->Pool.GetWorkerCount()*2;
  UChunkGenerationRegistry *tokens =
      world.Streaming ? &world.Streaming->GetChunkGenTokens() : nullptr;

  auto ready = ParallelGen->Completed.DrainUpTo(static_cast<std::size_t>(budget) * 2);
  size_t acknowledged = 0;
  try
  {
    for (ChunkPopulateResult &result : ready)
    {
      if (result.discarded)
      {
        if (ParallelGen->InFlight > 0)
        {
          --ParallelGen->InFlight;
        }
        ++acknowledged;
        continue;
      }
      if (tokens)
      {
        const uint64_t current = tokens->Current(result.coord).sequence;
        if (!result.token.IsValidFor(result.coord, current))
        {
          if (ParallelGen->InFlight > 0)
          {
            --ParallelGen->InFlight;
          }
          ++acknowledged;
          continue;
        }
      }
      if(Gen.GenDoneColumns>INT_MAX-CHUNK_SIZE*CHUNK_SIZE)throw std::length_error("Cooperative worker progress overflow");
      RecordWorkerInstallSource(result); // Actual cooperative worker preinstall source.
      {
        const auto input=ReadTerrainInputSource(world);
        const auto worker=ReadTerrainWorkerSource(world);
        const auto &lease=result.cooperativeSourceLease;
        const bool known=input.initialized&&input.active&&input.InputColumnsUpper()&&IsTerrainInputSourceCurrent(world,input)&&
            worker.operation_initialized&&worker.active_operation&&worker.world_bound&&worker.epoch==input.epoch&&
            !worker.clock.owner_before(input.clock)&&!input.clock.owner_before(worker.clock)&&
            lease&&WorkerSources&&lease->owner==WorkerSources&&result.buffer.IsCooperativeGenerationSourceBoundTo(lease,result.coord);
        const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
            known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,
            known?std::optional<uint64_t>{result.buffer.GetGenerationColumnWriteSource().columns_upper}:std::nullopt);
        result.buffer.ApplyTo(world.BlockWorld);
      }
      Gen.GenDoneColumns += CHUNK_SIZE * CHUNK_SIZE;
      if (ParallelGen->InFlight > 0)
      {
        --ParallelGen->InFlight;
      }
      ++acknowledged;
    }
  }
  catch (...)
  {
    // Every selected value retains its original bounded physical lease.
    // The preallocated ring also covers concurrent worker completions.
    ParallelGen->Completed.PushRange(ready.data() + acknowledged, ready.size() - acknowledged);
    throw;
  }

  int scheduled = 0;
  while (Gen.GenChunkScheduleIndex < Gen.GenChunkQueue.size() &&
         ParallelGen->InFlight < max_inflight && scheduled < int64_t(budget) * 2)
  {
    auto lease=GenerationColumnSourceLease::TryCreate(WorkerSources,typeid(*ParallelGen->Populator)==typeid(UPipelineChunkPopulator));
    if(!lease)break;
    const GenChunkEntry &entry = Gen.GenChunkQueue[Gen.GenChunkScheduleIndex];
    ChunkPopulateRequest request;
    request.chunkCoord = glm::ivec3(entry.Cx, 0, entry.Cz);
    request.settings = settings;
    const auto *cancelled=&ParallelGen->Cancelled;
    if (tokens)
    {
      request.token = tokens->Current(request.chunkCoord);
      const uint64_t start_sequence = request.token.sequence;
      const glm::ivec3 coord = request.chunkCoord;
      request.shouldCancel = [tokens, coord, start_sequence,cancelled]()
      { return cancelled->load(std::memory_order_acquire) || tokens->Current(coord).sequence != start_sequence; };
    }
    else
    {
      request.token.coord = request.chunkCoord;
      request.token.sequence = 1;
      request.shouldCancel=[cancelled]{return cancelled->load(std::memory_order_acquire);};
    }
    request.columnOrigin = glm::ivec2(Gen.GenCenterX, Gen.GenCenterZ);
    request.hasColumnOrigin = true;
    request.objects = world.ObjectLibrary;
    request.content = CaptureWorldGenContentSnapshot();
    request.outputSource=GenerationColumnSourceObserver(lease);
    UPipelineChunkPopulator *populator = ParallelGen->Populator.get();
    UCompletedJobQueue<ChunkPopulateResult> *completed =
        &ParallelGen->Completed;
    EnqueueCooperativePopulate(ParallelGen->Pool,populator,request,completed);
    ++ParallelGen->InFlight;++scheduled;++Gen.GenChunkScheduleIndex;
  }

  const bool queue_empty =
      Gen.GenChunkScheduleIndex >= Gen.GenChunkQueue.size() &&
      ParallelGen->InFlight == 0 && ParallelGen->Completed.Empty();
  if (queue_empty)
  {
    // UX U2/S3: workers may still be running their last jobs; drain over
    // frames (short non-blocking wait per tick) instead of blocking the
    // main thread up to 2 seconds.
    if (ParallelGen->Pool.GetActiveJobCount() > 0)
    {
      (void)ParallelGen->Pool.WaitIdleFor(std::chrono::milliseconds(2));
      return false; // keep the generation phase alive one more frame
    }
    if (ParallelGen->Pool.GetActiveJobCount() == 0 &&
        ParallelGen->Pool.GetPendingJobCount() > 0)
    {
      std::cerr << "CoopGeneration: pending jobs with idle workers"
                << std::endl;
      ParallelGen->Pool.CancelPendingJobs();
      (void)ParallelGen->Completed.DrainAll();
      ParallelGen->InFlight = 0;
    }
    world.SetCooperativeBulkGenerating(false);
    return true;
  }
  return false;
}


bool UWorldCooperativeSession::AdvanceGeneration(UWorld &world, int budget)
{
  NoteInputWorld(world);
  PublishGenerationPlanSource(world);
  if (!world.WorldGen)
  {
    return true;
  }
  // UX U2/S2: the sync fallback previously trusted a column-count budget;
  // a heavy column (caves, water) made a single frame unbounded. Wall cap.
  const auto tick_start = std::chrono::steady_clock::now();
  constexpr double kMaxWallMs = 40.0;
  std::optional<UWorldGenContentPinScope> pin;
  if(budget>0 && Gen.GenColumnIndex<Gen.GenColumnQueue.size())
  {
    if(!GetPinnedWorldGenContent())pin.emplace(CaptureWorldGenContentSnapshot());
    if(Direct.Attempts==UINT64_MAX || Direct.Revision==UINT64_MAX)Direct.Unknown=true;
    else {++Direct.Attempts;++Direct.Revision;}
    PublishDirectWriteSource(world); // Actual cooperative direct prewrite source.
  }
  int processed = 0;
  while (processed < budget && Gen.GenColumnIndex < Gen.GenColumnQueue.size())
  {
    if(Gen.GenDoneColumns==INT_MAX)throw std::length_error("Cooperative direct progress overflow");
    const GenColumnEntry &entry = Gen.GenColumnQueue[Gen.GenColumnIndex];
    {
      const auto input=ReadTerrainInputSource(world);
      const auto direct=ReadTerrainDirectSource(world);
      const bool known=input.initialized&&input.active&&input.InputColumnsUpper()&&
          IsTerrainInputSourceCurrent(world,input)&&direct.active&&direct.ColumnsUpper()&&
          IsTerrainDirectSourceCurrent(world,direct)&&direct.last_producer==reinterpret_cast<uintptr_t>(world.WorldGen.get())&&
          (Kind==WorldCoopKind::Load||Kind==WorldCoopKind::Create);
      const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(
          known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported,direct.ColumnsUpper());
      world.WorldGen->GenerateColumn(entry.X, entry.Z);
    }
    ++Gen.GenColumnIndex;
    ++Gen.GenDoneColumns;
    ++processed;
    const double wall_ms = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - tick_start)
                               .count();
    if (wall_ms >= kMaxWallMs)
    {
      break;
    }
  }
  return Gen.GenColumnIndex >= Gen.GenColumnQueue.size();
}


bool UWorldCooperativeSession::SealFluidInGenerationPatchRow(UWorld &world)
{
  const ProceduralSettings &settings = world.GetProceduralSettings();
  if (!settings.FillWater || !world.BlockRegistry)
  {
    return true;
  }
  const int min_cx = FloorDiv(Gen.GenPatchMinX, CHUNK_SIZE);
  const int max_cx = FloorDiv(Gen.GenPatchMaxX, CHUNK_SIZE);
  const int min_cz = FloorDiv(Gen.GenPatchMinZ, CHUNK_SIZE);
  const int max_cz = FloorDiv(Gen.GenPatchMaxZ, CHUNK_SIZE);
  if (Gen.FluidSealNextCx == INT_MIN)
  {
    Gen.FluidSealNextCx = min_cx;
  }
  if (Gen.FluidSealNextCx > max_cx)
  {
    Gen.FluidSealNextCx = INT_MIN;
    return true;
  }
  for (int cz = min_cz; cz <= max_cz; ++cz)
  {
    (void)SealFluidShoreOnChunkCommitted(
        world.BlockWorld, *world.BlockRegistry, settings,
        world.WorldgenOwnerPackId, glm::ivec3(Gen.FluidSealNextCx, 0, cz));
  }
  ++Gen.FluidSealNextCx;
  return Gen.FluidSealNextCx > max_cx;
}

void UWorldCooperativeSession::SealFluidInGenerationPatch(UWorld &world)
{
  // UX U2/S5: kept for synchronous callers (headless); the coop create path
  // uses SealFluidInGenerationPatchRow across frames.
  Gen.FluidSealNextCx = INT_MIN;
  while (!SealFluidInGenerationPatchRow(world))
  {
  }
}


void UWorldCooperativeSession::HandlePrepareViewCreate(UWorld &world,
                                                       IUProgressSink &sink,
                                                       int budget)
{
  if (StreamingWarmup.StreamingWarmupTicks == 0)
  {
    WarnIfTerrainMeshesMissing(world, "PrepareView before spawn warmup");
    StreamingWarmup.StreamingWarmupWallStart = std::chrono::steady_clock::now();
    StreamingWarmup.StreamingWarmupPeakDebt = 0;
    StreamingWarmup.StreamingWarmupLastRawDebt = 0;
    StreamingWarmup.StreamingWarmupDisplayDebt = 0;
    StreamingWarmup.StreamingWarmupLitWarnLogged = false;
    StreamingWarmup.StreamingWarmupBestFovDebt = INT_MAX;
    StreamingWarmup.StreamingWarmupLitProgressAt =
        StreamingWarmup.StreamingWarmupWallStart;
    StreamingWarmup.StreamingWarmupLitStallLogged = false;
    if (!world.IsEnterLitGateActive())
    {
      UEnterLitDiagnostics::BeginSession("cooperative_create_prepare_view");
      world.BeginEnterLitGate();
    }
  }
  TickCreateSpawnMeshWarmup(world, std::max(1, budget / 2));
  // Era41: light LitDrawable FOV on create bar (async Capture + workers).
  world.TickEnterFovLitPass(
      std::max(1, URuntimeTuning::Get().EnterFovLitCaptureBudget));
  ++StreamingWarmup.StreamingWarmupTicks;
  bool underfeet_lit = false;
  const int raw_debt = world.CountCreateNearFovWarmupDebt(&underfeet_lit);
  const int fov_debt = world.CountEnterFovLitDebt();
  if (fov_debt < StreamingWarmup.StreamingWarmupBestFovDebt)
  {
    StreamingWarmup.StreamingWarmupBestFovDebt = fov_debt;
    StreamingWarmup.StreamingWarmupLitProgressAt =
        std::chrono::steady_clock::now();
  }
  const auto &phys = world.GetPhysicsTelemetry();
  const int debt = raw_debt + fov_debt + phys.FocusDarkMesh +
                   phys.SoftDeferEmptyPlaceholderN;
  if (debt > StreamingWarmup.StreamingWarmupPeakDebt)
  {
    StreamingWarmup.StreamingWarmupPeakDebt = debt;
  }
  // Era35 P3: monotonic display debt — only decreases, never jumps up.
  StreamingWarmup.StreamingWarmupDisplayDebt =
      StreamingWarmup.StreamingWarmupTicks == 1
          ? debt
          : MonotonicDisplayDebt(StreamingWarmup.StreamingWarmupDisplayDebt,
                                 debt);
  StreamingWarmup.StreamingWarmupLastRawDebt = debt;
  const bool spawn_settled = IsCreateSpawnWarmupSettled(world);
  const float prepare_view_base =
      CooperativeCreateMeshProgressBase() + kCreateWeightMeshWarmup;
  const int denom = std::max(1, StreamingWarmup.StreamingWarmupPeakDebt);
  const float stream_inner =
      spawn_settled
          ? 1.0f
          : (1.0f - CreateBarDebtFraction(
                        StreamingWarmup.StreamingWarmupDisplayDebt, denom));
  const double elapsed_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() -
                                StreamingWarmup.StreamingWarmupWallStart)
                                .count();
  const double ms_since_lit_progress =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() -
          StreamingWarmup.StreamingWarmupLitProgressAt)
          .count();
  const bool lit_progress_stalled = EnterLitDebtProgressStalled(
      fov_debt, StreamingWarmup.StreamingWarmupBestFovDebt, underfeet_lit,
      ms_since_lit_progress, static_cast<double>(EnterLitProgressStallMs()),
      elapsed_ms, static_cast<double>(CreateSpawnWarmupSoftWallMs()));
  if (lit_progress_stalled && !StreamingWarmup.StreamingWarmupLitStallLogged)
  {
    StreamingWarmup.StreamingWarmupLitStallLogged = true;
    std::cerr << "[LitRing] create lit progress-stall abort (" << elapsed_ms
              << "ms, lit=" << fov_debt
              << ", best=" << StreamingWarmup.StreamingWarmupBestFovDebt
              << ")\n";
  }
  EnterLitSample lit_sample{};
  UEnterLitDiagnostics::Sample(world, elapsed_ms, lit_sample);
  UEnterLitDiagnostics::MaybeLog(lit_sample,
                                 StreamingWarmup.StreamingWarmupTicks);
  std::string status;
  if (spawn_settled)
  {
    status = "Preparing view...";
  }
  else if (fov_debt > 0)
  {
    status = "Lighting… " + std::to_string(fov_debt) + " left";
  }
  else
  {
    status = "Loading FOV… " +
             std::to_string(StreamingWarmup.StreamingWarmupDisplayDebt) +
             " left";
  }
  Report(sink, "prepare_view",
         prepare_view_base + kCreateWeightPrepare * stream_inner, status);
  // LitRing C: RequireZero holds until debt clears OR progress stall / wall.
  const bool require_zero = URuntimeTuning::Get().EnterLitRequireZero;
  if (spawn_settled)
  {
    // fall through to Finalize
  }
  else if (fov_debt > 0)
  {
    if (!ShouldHoldEnterBarForFovLit(
            fov_debt, elapsed_ms, URuntimeTuning::Get().EnterFovLitHardWallMs,
            require_zero, lit_progress_stalled))
    {
      std::cerr << "[LitRing] create lit leave (" << elapsed_ms
                << "ms, lit=" << fov_debt
                << ", stall=" << (lit_progress_stalled ? 1 : 0) << ")\n";
    }
    else
    {
      if (!StreamingWarmup.StreamingWarmupLitWarnLogged &&
          elapsed_ms >=
              static_cast<double>(URuntimeTuning::Get().EnterFovLitHardWallMs))
      {
        StreamingWarmup.StreamingWarmupLitWarnLogged = true;
        std::cerr << "[Era42] create lit still draining past warn wall ("
                  << elapsed_ms << "ms, lit=" << fov_debt << ")\n";
      }
      return;
    }
  }
  else if (ShouldSoftLeaveCreateSpawnWarmup(underfeet_lit, elapsed_ms))
  {
    std::cerr << "[Era34] create spawn soft-wall after underfeet lit ("
              << elapsed_ms << "ms, debt=" << debt << ")\n";
  }
  else if (ShouldHardLeaveCreateSpawnWarmup(
               elapsed_ms, StreamingWarmup.StreamingWarmupTicks))
  {
    std::cerr << "[Era34] create spawn hard ceiling (" << elapsed_ms
              << "ms, ticks=" << StreamingWarmup.StreamingWarmupTicks
              << ", debt=" << debt << ")\n";
  }
  else
  {
    return;
  }
}

void UWorldCooperativeSession::HandlePhaseGenerateColumns(UWorld &world,
                                                          IUProgressSink &sink,
                                                          int budget)
{
  const bool use_parallel = UseParallelChunkGeneration(world);
  const int sample_budget=CooperativeGenerationSampleBudget(budget);
  const bool generation_done =
      use_parallel ? AdvanceParallelGeneration(world, sample_budget)
                   : AdvanceGeneration(world, sample_budget);
  if (generation_done)
  {
    // UX U2/S1: spawn resolution moved to the ResolveSpawn phase.
    CurrentPhase = Phase::ResolveSpawn;
  }
  const float frac = kCreateWeightInit +
                     kCreateWeightGenerate *
                         (static_cast<float>(Gen.GenDoneColumns) /
                          static_cast<float>(std::max(1, Gen.GenTotalColumns)));
  Report(sink, "generate", frac, "Generating terrain...");
  return;
}

void UWorldCooperativeSession::HandlePhaseResolveSpawn(UWorld &world,
                                                       IUProgressSink &sink,
                                                       int budget)
{
  if (!world.WorldGen)
  {
    CurrentPhase = (Kind == WorldCoopKind::Create) ? Phase::PostCreate
                                                   : Phase::FinalizeWorld;
    return;
  }
  glm::vec3 resolved = world.SpawnPoint;
  if (world.BlockRegistry)
  {
    // Nearest-first candidate probes; a multi-second one-tick scan is now
    // spread over frames with live progress (UX U2/S1).
    world.WorldGen->TickSpawnResolve(world.BlockWorld, *world.BlockRegistry, 0,
                                     0, 64, resolved);
  }
  else
  {
    resolved = world.WorldGen->DefaultSpawnPosition(0, 0);
  }
  if (world.WorldGen->SpawnResolveFinished())
  {
    world.SpawnPoint = resolved;
    CurrentPhase = (Kind == WorldCoopKind::Create) ? Phase::PostCreate
                                                   : Phase::FinalizeWorld;
  }
  Report(sink, "spawn", -1.f, "Finding spawn point...");
}

void UWorldCooperativeSession::HandlePhasePostCreate(UWorld &world,
                                                     IUProgressSink &sink,
                                                     int budget)
{
  // UX U2/S5: seal one chunk row per tick; the whole-patch sweep used to
  // run in this single tick.
  if (!SealFluidInGenerationPatchRow(world))
  {
    Report(sink, "post_create", -1.f, "Sealing shorelines...");
    return;
  }
  world.WorldName = TargetWorldName;
  world.WorldGenInputs.AssignDefaults();
  world.RebuildResolvedObjectFeatures();
  world.RebuildWorldGenPipeline();
  world.AllowProceduralFill = world.IsStreamingEnabled();
  world.InitStreamerCallbacks();
  if (world.Streaming->HasStreamer())
  {
    world.Streaming->MarkPersistedColumnsFromWorld();
  }
  if (PrepareCreateVisuals)
  {
    BeginMeshWarmup(world);
  }
  else if (world.IsLightingRelightDeferred() && world.BlockRegistry)
  {
    // CLI generation persists voxel and lighting data, not render caches or
    // a camera-ready view. Keep full terrain relighting, then finish without
    // scheduling the create-only mesh/view warmup.
    BeginDeferredRelightQueue(world);
  }
  else
  {
    FinishHeadlessCreate(world);
  }
  if (CurrentPhase == Phase::MeshWarmup)
  {
    Report(sink, "mesh_warmup", CooperativeCreateMeshProgressBase(),
           "Building terrain meshes...");
  }
  return;
}

void UWorldCooperativeSession::HandleInitCreate(UWorld &world,
                                                IUProgressSink &sink)
{
  world.ClearCreaturesAndUsers();
  if (world.Persistence)
    world.Persistence->ResetBlockIdTable();
  UWorldQuarantineService::ClearForWorldReset(world);
  world.SetLightingRelightDeferred(true);
  world.BlockWorldReady = false;
  world.HasPersistedSave = false;
  world.LoadedFromChunkSave = false;
  world.AllowProceduralFill = true;
  world.RefreshBlockRegistry();
  if (world.ObjectLibrary && world.BlockRegistry)
  {
    world.ObjectLibrary->RebindBlockIds(*world.BlockRegistry);
  }
  world.WorldGenInputs.AssignDefaults();
  world.RebuildResolvedObjectFeatures();
  world.RebuildWorldGenPipeline();
  world.BlockWorld.Clear();
  if (world.Streaming)
  {
    world.Streaming->ResetStreamerForWorldChange();
  }
  world.CancelAsyncRelightWork();
  world.DeferredRelightRetries.Clear();
  world.DeferredRelightRetries.Resume();
  world.ModifiedChunks.clear();
  FolderPath = world.GetWorldFolderPath();
  if (!FolderPath.empty())
  {
    std::filesystem::create_directories(FolderPath);
    std::filesystem::create_directories(FolderPath + "/chunks");
    world.SetWorldFolderPath(FolderPath);
  }
  CurrentPhase = Phase::GenerateColumns;
  InitGenerationGrid(world);
  Report(sink, "init", 0.f, "Generating terrain...");
}

void UWorldCreateOp::HandleInit(UWorldCooperativeSession &s, UWorld &world,
                                IUProgressSink &sink, int /*budget*/) const
{
  s.HandleInitCreate(world, sink);
}

bool UWorldCreateOp::HandlePhase(UWorldCooperativeSession &s, UWorld &world,
                                 IUProgressSink &sink, int budget,
                                 WorldSaveRelocation * /*relocation*/) const
{
  using Phase = UWorldCooperativeSession::Phase;
  switch (s.CurrentPhase)
  {
  case Phase::GenerateColumns:
    s.HandlePhaseGenerateColumns(world, sink, budget);
    return true;
  case Phase::ResolveSpawn:
    s.HandlePhaseResolveSpawn(world, sink, budget);
    return true;
  case Phase::PostCreate:
    s.HandlePhasePostCreate(world, sink, budget);
    return true;
  case Phase::RelightChunks:
    s.HandlePhaseRelightChunks(world, sink, budget);
    return true;
  case Phase::RelightBulkChunks:
    s.HandlePhaseRelightBulkChunks(world, sink, budget);
    return true;
  case Phase::RelightColumns:
    s.HandlePhaseRelightColumns(world, sink, budget);
    return true;
  case Phase::RelightEmissiveBlockLight:
    s.HandlePhaseRelightEmissiveBlockLight(world, sink, budget);
    return true;
  default:
    return false;
  }
}

} // namespace cutum
