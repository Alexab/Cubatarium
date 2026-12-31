#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/DenseSkyRows.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include "World/Physics/FluidEditLightBatch.h"
#include "World/Physics/WorldBlockPhysicsService.h"
#include "Core/Platform/Log.h"
#include "Core/Environment.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Mesh/EditMeshRemeshPolicy.h"
#include "World/Physics/FallingBlockRules.h"
#include "World/Physics/PhysicsChunkDistance.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <tuple>

namespace cutum
{

namespace
{

constexpr std::array<glm::ivec3, 6> kNeighborOffsets = {
    glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),  glm::ivec3(0, -1, 0),
    glm::ivec3(0, 1, 0),  glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1)};

void WakeFluidAdjacency(UWorld &world, glm::ivec3 center)
{
  for (const glm::ivec3 &offset : kNeighborOffsets)
  {
    world.TryEnqueueFluidAt(center + offset);
  }
}

} // namespace

void UWorldBlockPhysicsService::SetBudgets(const PhysicsBudgets &budgets)
{
  Budgets = budgets;
  BlockQueue.SetBudgets(budgets);
  FluidQueue.SetBudgets(budgets);
}

void UWorldBlockPhysicsService::SetFeatureFlags(
    const PhysicsFeatureFlags &flags)
{
  Flags = flags;
  FallingSystem.ShadowMode = !flags.EnableFalling || flags.FallingShadowMode;
  FluidSystem.ShadowMode = !flags.EnableFluids || flags.LiquidShadowMode;
  MaterialRules.ShadowMode = !flags.EnableMaterialRules;
}

bool UWorldBlockPhysicsService::ShouldCheckFalling(
    const BlockUpdateEvent &event)
{
  switch (event.Type)
  {
  case BlockUpdateEventType::SupportLost:
  case BlockUpdateEventType::NeighborChanged:
    return true;
  case BlockUpdateEventType::BlockChanged:
    return true;
  case BlockUpdateEventType::LiquidCheck:
    return false;
  }
  return false;
}

void UWorldBlockPhysicsService::PublishBlockChanged(glm::ivec3 blockPos,
                                                    glm::ivec3 chunkCoord,
                                                    uint64_t triggerTick,
                                                    uint64_t localOrder)
{
  PublishBlockEvent({BlockUpdateEventType::BlockChanged, BlockUpdatePriority::Normal,
                     blockPos, chunkCoord, triggerTick, localOrder});
}

void UWorldBlockPhysicsService::PublishNeighborChanged(glm::ivec3 blockPos,
                                                       glm::ivec3 chunkCoord,
                                                       uint64_t triggerTick,
                                                       uint64_t localOrder)
{
  PublishBlockEvent({BlockUpdateEventType::NeighborChanged, BlockUpdatePriority::High,
                     blockPos, chunkCoord, triggerTick, localOrder});
}

void UWorldBlockPhysicsService::PublishSupportLost(glm::ivec3 blockPos,
                                                   glm::ivec3 chunkCoord,
                                                   uint64_t triggerTick,
                                                   uint64_t localOrder)
{
  PublishBlockEvent({BlockUpdateEventType::SupportLost, BlockUpdatePriority::Critical,
                     blockPos, chunkCoord, triggerTick, localOrder});
}

uint64_t UWorldBlockPhysicsService::GetTerrainIncarnation(glm::ivec3 section) const
{
  const auto &chunks = Terrain.GetChunkManager();
  if (!chunks.HasLoadedTerrainSlice(section))
    return 0;
  const auto field = chunks.GetSectionLightField(section);
  return field ? field->GetIncarnation() : 0;
}

void UWorldBlockPhysicsService::PublishBlockEvent(BlockUpdateEvent event)
{
  if (!Flags.EnableBlockEvents)
    return;
  const auto bind_owner = [&](glm::ivec3 section)
  {
    event.TerrainOwner = section;
    event.TerrainIncarnation = GetTerrainIncarnation(section);
    return event.TerrainIncarnation != 0;
  };
  if (!bind_owner(event.ChunkCoord))
  {
    // A changed cell just outside loaded terrain can still affect its known
    // neighbor. Anchor that request on a loaded section within one face.
    for (const auto &offset : kNeighborOffsets)
    {
      const auto neighbor = UChunkManager::WorldToChunk(event.BlockPos + offset);
      if (neighbor != event.ChunkCoord && bind_owner(neighbor))
        break;
    }
  }
  if (event.TerrainIncarnation == 0)
    return;
  BlockQueue.Enqueue(event, [this](const BlockUpdateEvent &pending)
  {
    if (GetTerrainIncarnation(pending.TerrainOwner) == pending.TerrainIncarnation)
      DeferBlockEvent(pending);
  });
}

void UWorldBlockPhysicsService::DeferBlockEvent(const BlockUpdateEvent &event,
                                               bool falling_only)
{
  auto [index, inserted] = DeferredBlockBySection.try_emplace(
      event.TerrainOwner, DeferredBlockSections.end());
  if (inserted)
  {
    try
    {
      index->second = DeferredBlockSections.insert(DeferredBlockSections.end(),
          DeferredBlockSection{event.TerrainOwner, event.TerrainIncarnation, {}, {}});
    }
    catch (...)
    {
      DeferredBlockBySection.erase(index);
      throw;
    }
  }
  const auto local = event.BlockPos - event.TerrainOwner * CHUNK_SIZE + glm::ivec3(1);
  const auto cell = static_cast<size_t>(local.x + DeferredSide * (local.y + DeferredSide * local.z));
  auto &work = *index->second;
  // A fresh block update also needs a material check, even when a falling-only
  // retry for that cell already exists.
  if (!work.Cells.test(cell) || !falling_only)
    work.FallingOnly.set(cell, falling_only);
  work.Cells.set(cell);
}

UWorldBlockPhysicsService::DeferredBlockEvent UWorldBlockPhysicsService::PopDeferredBlockEvent()
{
  auto first = DeferredBlockSections.begin();
  auto &work = *first;
  size_t cell = work.NextCell;
  while (!work.Cells.test(cell))
    cell = (cell + 1) % DeferredVolume;
  const bool falling_only = work.FallingOnly.test(cell);
  work.Cells.reset(cell);
  work.FallingOnly.reset(cell);
  work.NextCell = (cell + 1) % DeferredVolume;
  const glm::ivec3 local(static_cast<int>(cell % DeferredSide),
                         static_cast<int>((cell / DeferredSide) % DeferredSide),
                         static_cast<int>(cell / (DeferredSide * DeferredSide)));
  BlockUpdateEvent event;
  event.BlockPos = work.Coord * CHUNK_SIZE + (local - glm::ivec3(1));
  event.ChunkCoord = UChunkManager::WorldToChunk(event.BlockPos);
  event.TerrainOwner = work.Coord;
  event.TerrainIncarnation = work.Incarnation;
  if (work.Cells.none())
  {
    DeferredBlockBySection.erase(work.Coord);
    DeferredBlockSections.erase(first);
  }
  else
    DeferredBlockSections.splice(DeferredBlockSections.end(), DeferredBlockSections, first);
  return {event, falling_only};
}

void UWorldBlockPhysicsService::RetireBlockWork(std::optional<glm::ivec3> section)
{
  if (section)
  {
    if (const auto it = DeferredBlockBySection.find(*section); it != DeferredBlockBySection.end())
    {
      DeferredBlockSections.erase(it->second);
      DeferredBlockBySection.erase(it);
    }
    // Queued fluid cells belong to the retired terrain incarnation too.
    FluidQueue.RemoveSection(*section);
    return;
  }
  FluidQueue.Clear();
  FluidQueue.SetBudgets(Budgets);
  BlockQueue.Clear();
  DeferredBlockSections.clear();
  decltype(DeferredBlockBySection){}.swap(DeferredBlockBySection);
  GiveDeferredBlockTurn = false;
}

void UWorldBlockPhysicsService::ResetRuntimeState()
{
  RetireBlockWork(std::nullopt);
  ClearFluidQueue();
  BlockQueue.SetBudgets(Budgets);
}

void UWorldBlockPhysicsService::ClearFluidQueue()
{
  FluidClock = {};
  FluidQueue.Clear();
  FluidQueue.SetBudgets(Budgets);
}

void UWorldBlockPhysicsService::PublishFluid(glm::ivec3 blockPos)
{
  if (!Flags.EnableFluids)
  {
    return;
  }
  FluidQueue.Enqueue(blockPos);
}

void UWorldBlockPhysicsService::WakeNearbyFluids(
    const UBlockWorld &blockWorld, const UBlockDefinitionStorage &definitions,
    glm::ivec3 center, int radius_blocks)
{
  if (!Flags.EnableFluids)
  {
    return;
  }
  FluidQueue.EnqueueFrontier(blockWorld, definitions, center, radius_blocks);
  PublishFluid(center);
}

void UWorldBlockPhysicsService::PublishFluidChange(
    UWorld &world, const FluidSpreadChange &change)
{
  world.ForceEnqueueFluidAt(change.BlockPos);
  world.ForceEnqueueFluidAt(change.NeighborPos);
  WakeFluidAdjacency(world, change.BlockPos);
  if (change.NeighborPos != change.BlockPos)
  {
    WakeFluidAdjacency(world, change.NeighborPos);
  }

  if (change.RemovedFluid && world.GetBlockWorld().IsAir(change.BlockPos))
  {
    world.PublishBlockPhysicsEvent(change.BlockPos);
  }
}

void UWorldBlockPhysicsService::TickBlockPhysics(UWorld &world)
{
  using Clock = std::chrono::steady_clock;
  static const bool trace_physics = IsEnvironmentFlagEnabled("CUBATARIUM_PHYSICS_TIMING");
  const auto stamp = [] {
    return trace_physics || flight_timing::Active ? Clock::now() : Clock::time_point{};
  };
  const auto start = stamp();
  struct VisualEdit
  {
    glm::ivec3 position;
    bool immediate;
  };
  std::vector<VisualEdit> visual_edits;
  std::map<std::pair<int, int>, FluidEditLightBatch> light_edits;
  const auto note_edit = [&](glm::ivec3 pos, bool immediate, bool relight, bool geometry_changed = true)
  {
    const auto section = UChunkManager::WorldToChunk(pos);
    // Save obligations belong to the mutation, before any visual work.
    world.ModifiedChunks.insert(section);
    visual_edits.push_back({pos, immediate});
    if (relight)
      light_edits[{section.x, section.z}].Add(pos, geometry_changed);
  };
  const auto process_reactions = [&](glm::ivec3 changed_pos)
  {
    if (!Flags.EnableMaterialRules)
      return;
    for (const auto &reaction : MaterialRules.EvaluateNeighbors(
             world.GetBlockWorld(), world.GetBlockRegistry(), changed_pos))
    {
      if (!reaction.Applied)
        continue;
      const auto pos = reaction.BlockPos;
      note_edit(pos, /*immediate=*/false, /*relight=*/true);
      world.TryEnqueueFluidAt(pos);
      WakeFluidAdjacency(world, pos);
      world.PublishBlockPhysicsEvent(pos);
    }
  };
  const glm::ivec3 focus_chunk = world.GetMovementDiagnostics().feetChunk;
  BlockQueue.SetFocusChunk(focus_chunk);
  const UBlockDefinitionStorage *definitions = world.GetBlockRegistry().GetDefinitions();

  int fallingBudget = std::max(0, Budgets.FallingEventsPerTickMax);
  const auto process_block_event = [&](const BlockUpdateEvent &event, bool falling_only)
  {
    if (GetTerrainIncarnation(event.TerrainOwner) != event.TerrainIncarnation)
      return;
    if (Flags.EnableFalling && ShouldCheckFalling(event))
    {
      const bool near = ChebyshevChunkDistance(event.ChunkCoord, focus_chunk) <=
                        Budgets.FallingScanRadiusChunks;
      if (near && fallingBudget > 0)
      {
        const FallingBlocksStats stats = FallingSystem.Tick(world, event);
        world.AccumulateFallingStats(stats);
        if (stats.Applied > 0)
        {
          --fallingBudget;
          const auto below = event.BlockPos + glm::ivec3(0, -1, 0);
          note_edit(event.BlockPos, /*immediate=*/false, /*relight=*/false);
          note_edit(below, /*immediate=*/false, /*relight=*/false);
          world.PublishBlockPhysicsEvent(below);
          world.PublishNeighborPhysicsEvents(below);
          if (!UFallingBlockRules::CanFall(
                  world.GetBlockRegistry(), world.GetBlockWorld(), below,
                  world.GetProceduralSettings().MinHeight))
            world.PostBlockLandingAudio(below);
        }
      }
      else if (Budgets.FallingScanRadiusChunks >= 0 && !FallingSystem.ShadowMode &&
               definitions && (falling_only || UFallingBlockRules::CanFall(
                   *definitions, Terrain, event.BlockPos, world.GetProceduralSettings().MinHeight)))
      {
        DeferBlockEvent(event, true);
      }
    }
    if (!falling_only)
      process_reactions(event.BlockPos);
  };

  const size_t block_budget = static_cast<size_t>(std::max(0, Budgets.BlockEventsPerTickMax));
  const auto deferred_sections = DeferredBlockSections.size();
  const bool contended = BlockQueue.Size() > 0 && deferred_sections > 0;
  const bool reserve_deferred = deferred_sections > 0 &&
      (!contended || block_budget > 1 || GiveDeferredBlockTurn);
  if (block_budget > 0)
    GiveDeferredBlockTurn = contended && block_budget == 1 && !reserve_deferred;
  const auto events = BlockQueue.PopBudgeted(reserve_deferred ? 1 : 0);
  for (const auto &event : events)
  {
    process_block_event(event, false);
  }
  const auto deferred_budget = std::min(deferred_sections, block_budget - events.size());
  for (size_t i = 0; i < deferred_budget && !DeferredBlockSections.empty(); ++i)
  {
    const auto work = PopDeferredBlockEvent();
    process_block_event(work.Event, work.FallingOnly);
  }

  const auto after_blocks = stamp();
  const float fluid_target_ms = FluidGovernor.TargetMs(
      Budgets.FluidTickTargetMs, world.GetWallFrameDelta());
  const int fluid_budget = FluidQueue.GetTickBudget();
  const auto fluid_start = Clock::now();
  // While fluids rest their clock stands still, so no cell misses its phase.
  const auto fluid_events =
      FluidGovernor.MayStep(fluid_target_ms, world.GetWallFrameDelta()) &&
              FluidClock.Advance(world.GetWallFrameDelta())
                                ? FluidQueue.PopBudgeted(FluidGovernor.EventLimit(
                                      fluid_target_ms, fluid_budget))
                                : std::vector<glm::ivec3>{};
  for (glm::ivec3 pos : fluid_events)
  {
    if (!Flags.EnableFluids || definitions == nullptr)
    {
      continue;
    }
    const auto &chunks = world.GetBlockWorld().GetChunkManager();
    const auto before_geometry = chunks.GetGeometryInputRevision();
    const auto &settings = world.GetProceduralSettings();
    const FluidSpreadStats stats = FluidSystem.TickBlock(
        world.GetBlockWorld(), *definitions, FluidClock.tick, pos,
        settings.FillWater ? settings.SeaLevel : -1, settings.MinHeight,
        FluidSystem.PhaseForSource(pos, focus_chunk, Budgets.LiquidUpdateRadiusChunks));
    const bool changed = chunks.GetGeometryInputRevision() != before_geometry;
    world.AccumulateFluidStats(stats);
    if (stats.NeedsReschedule)
    {
      world.ForceEnqueueFluidAt(pos);
    }
    for (const FluidSpreadChange &change : stats.Changes)
    {
      const bool immediate = world.IsWithinLiquidUpdateRadius(change.BlockPos);
      note_edit(change.BlockPos, immediate, /*relight=*/true, changed);
      if (change.NeighborPos != change.BlockPos)
        note_edit(change.NeighborPos, immediate, /*relight=*/true, changed);
      PublishFluidChange(world, change);
      process_reactions(change.BlockPos);
      process_reactions(change.NeighborPos);
    }
  }

  // Simulation and wake order are unchanged. Solve against the final terrain
  // of this tick before any immediate mesh samples light. One source column
  // per call keeps distant edits out of a shared dense transport domain.
  const auto after_fluids = stamp();
  PhysicsEditInvalidations invalidations;
  size_t reused_columns = 0;
  for (auto &[column, batch] : light_edits)
  {
    auto &positions = batch.positions;
    std::sort(positions.begin(), positions.end(), [](const auto &a, const auto &b)
    {
      return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
    });
    positions.erase(std::unique(positions.begin(), positions.end()), positions.end());
    const auto apply_light = [&]
    {
      ScopedPhysicsLight physics_light;
      world.ApplyEditFastRelight(positions, &invalidations);
    };
    if (!world.IsLightingRelightDeferred() && world.BlockRegistry && world.MeshService &&
        batch.CanReuse(world.GetBlockWorld(), world.GetLightingPipeline().GetMode(),
                       world.BlockRegistry->GetDefinitionsCatalogSnapshot()))
    {
      // Fluid surfaces still change. Retire old captures exactly as in
      // ApplyEditFastRelight, then allow the ordinary visual edit pass.
      world.MeshService->InvalidateEditMeshNeighborhood(positions, &invalidations);
      ++reused_columns;
    }
    else if (auto *timing = flight_timing::Active)
    {
      // Horizontal distance includes every height in the column. A fluid
      // step can touch multiple cells, so the geometry flag is conservative.
      const int distance = std::max(std::abs(column.first - focus_chunk.x),
                                    std::abs(column.second - focus_chunk.z));
      const int radius = world.GetPhysicsBudgets().LiquidUpdateRadiusChunks;
      const size_t band = distance <= radius ? 0 : distance - 1 == radius ? 1 : 2;
      auto &origin = timing->light_origins[2 * band + (batch.geometry_changed ? 0 : 1)];
      const auto begin = Clock::now();
      apply_light();
      origin.elapsed += flight_timing::Milliseconds(Clock::now() - begin);
      ++origin.calls;
    }
    else
      apply_light();
  }
  const auto after_light = stamp();
  PhysicsImmediateBatch immediate_batch;
  for (const auto &edit : visual_edits)
  {
    if (edit.immediate)
      world.MarkBlockChunkDirty(edit.position, /*sync_neighbor_chunks=*/true,
                                /*sync_light_ring=*/false, &immediate_batch);
    else
      world.MarkBlockChunkDirtyFromPhysics(edit.position);
  }
  if (auto *timing = flight_timing::Active)
  {
    timing->blocks += flight_timing::Milliseconds(after_blocks - start);
    timing->fluids += flight_timing::Milliseconds(after_fluids - after_blocks);
    timing->relight += flight_timing::Milliseconds(after_light - after_fluids);
    timing->visual += flight_timing::Milliseconds(stamp() - after_light);
    timing->edits += visual_edits.size();
    timing->columns += light_edits.size();
    timing->reused += reused_columns;
  }
  if (trace_physics)
  {
    const auto after_visual = stamp();
    const auto micros = [](auto a, auto b)
    {
      return std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count());
    };
    CubatariumLogInfo("PhysicsTiming", "tick blocks_us=" + micros(start, after_blocks) +
        " fluids_us=" + micros(after_blocks, after_fluids) +
        " light_us=" + micros(after_fluids, after_light) +
        " visual_us=" + micros(after_light, after_visual) +
        " columns=" + std::to_string(light_edits.size()) +
        " reused_columns=" + std::to_string(reused_columns) +
        " edits=" + std::to_string(visual_edits.size()) +
        " reused_meshes=" + std::to_string(immediate_batch.reused) +
        " fluid_events=" + std::to_string(fluid_events.size()));
  }
  if (!visual_edits.empty() && IsEnvironmentFlagEnabled("CUBATARIUM_RELIGHT_AUDIT"))
  {
    CubatariumLogInfo("RelightAudit", "physics_edit event=commit visual_edits=" +
        std::to_string(visual_edits.size()) + " light_columns=" + std::to_string(light_edits.size()));
  }
  FluidGovernor.NoteStep(
      fluid_target_ms, fluid_budget, static_cast<int>(fluid_events.size()),
      std::chrono::duration<double, std::milli>(Clock::now() - fluid_start).count());
  world.UpdatePhysicsQueueStats(BlockQueue.GetStats(), FluidQueue.GetStats());
}

} // namespace cutum
