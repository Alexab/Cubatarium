#include "World/Physics/WorldBlockPhysicsService.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Physics/FallingBlockRules.h"
#include "World/Physics/PhysicsChunkDistance.h"
#include <algorithm>
#include <array>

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
    return;
  }
  BlockQueue.Clear();
  DeferredBlockSections.clear();
  decltype(DeferredBlockBySection){}.swap(DeferredBlockBySection);
  GiveDeferredBlockTurn = false;
}

void UWorldBlockPhysicsService::ResetRuntimeState()
{
  RetireBlockWork(std::nullopt);
  FluidQueue.Clear();
  FluidQueue.SetBudgets(Budgets);
  BlockQueue.SetBudgets(Budgets);
}

void UWorldBlockPhysicsService::ClearFluidQueue()
{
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

void UWorldBlockPhysicsService::ProcessFluidChange(
    UWorld &world, const FluidSpreadChange &change)
{
  // Water changes skylight attenuation even with zero emission. Install the
  // new field before a near-player immediate mesh can sample the old light.
  // Retain persistence first, independently of solver or visual admission.
  world.ModifiedChunks.insert(UChunkManager::WorldToChunk(change.BlockPos));
  world.ModifiedChunks.insert(UChunkManager::WorldToChunk(change.NeighborPos));
  world.ApplyEditFastRelight({change.BlockPos, change.NeighborPos});
  // Near the player: Immediate remesh so spread is visible without 3–5s SoftDefer
  // / VisualRemesh starve. Far: keep budgeted physics remesh.
  if (world.IsWithinLiquidUpdateRadius(change.BlockPos))
  {
    world.MarkBlockChunkDirty(change.BlockPos, /*sync_neighbor_chunks=*/true,
                              /*sync_light_ring=*/false);
    if (change.NeighborPos != change.BlockPos)
    {
      world.MarkBlockChunkDirty(change.NeighborPos,
                                /*sync_neighbor_chunks=*/true,
                                /*sync_light_ring=*/false);
    }
  }
  else
  {
    world.MarkBlockChunkDirtyFromPhysics(change.BlockPos);
    world.MarkBlockChunkDirtyFromPhysics(change.NeighborPos);
  }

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
      world.ModifiedChunks.insert(UChunkManager::WorldToChunk(pos));
      world.ApplyEditFastRelight({pos});
      world.MarkBlockChunkDirtyFromPhysics(pos);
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
          world.MarkBlockChunkDirtyFromPhysics(event.BlockPos);
          world.MarkBlockChunkDirtyFromPhysics(below);
          world.PublishBlockPhysicsEvent(below);
          world.PublishNeighborPhysicsEvents(below);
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

  const std::vector<glm::ivec3> fluid_events = FluidQueue.PopBudgeted();
  for (glm::ivec3 pos : fluid_events)
  {
    if (!Flags.EnableFluids || definitions == nullptr)
    {
      continue;
    }
    const FluidSpreadStats stats = FluidSystem.Tick(world, pos);
    world.AccumulateFluidStats(stats);
    if (stats.NeedsReschedule)
    {
      world.ForceEnqueueFluidAt(pos);
    }
    for (const FluidSpreadChange &change : stats.Changes)
    {
      ProcessFluidChange(world, change);
      process_reactions(change.BlockPos);
      process_reactions(change.NeighborPos);
    }
  }

  world.UpdatePhysicsQueueStats(BlockQueue.GetStats(), FluidQueue.GetStats());
}

} // namespace cutum
