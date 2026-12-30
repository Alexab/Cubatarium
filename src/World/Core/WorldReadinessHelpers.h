#pragma once

#include "Blocks/BlockRegistry.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Lighting/LightCalculationSettlement.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnRenderablePolicy.h"

#include <glm/glm.hpp>

namespace cutum
{

inline bool ChunkSliceHasCurrentLightSettlement(const UWorld &world,
                                                glm::ivec3 coord)
{
  const UChunk *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
  const ChunkRenderDemandRecord *demand =
      world.GetRenderDemandStore().Find(coord);
  return LightSettlementMatchesCurrentCalculation(
      demand, chunk,
      world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch(),
      world.GetBlockWorld(),
      world.GetBlockRegistry().GetDefinitionsCatalogSnapshot());
}

inline bool CurrentSlicePublicationInputsReadyForWarmup(const UWorld &world,
                                                        glm::ivec3 coord)
{
  const auto &mesh = world.GetMeshService();
  const auto &cache = mesh.GetCache();
  const auto *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(coord);
  const auto *demand = world.GetRenderDemandStore().Find(coord);
  if (!chunk || !mesh.HasMeshSatisfyingColumnReady(coord) ||
      cache.HasProvisionalLightPreview(coord) ||
      mesh.IsRemeshAfterApplyPending(coord) ||
      mesh.HasInflightMeshBuild(coord) || mesh.IsPendingGpuApply(coord) ||
      mesh.IsGpuExtractInFlight(coord) || cache.HasPendingCaptureWork(coord))
  {
    return false;
  }
  if (!world.RequiresLightingLitGate())
  {
    return cache.IsPublishedMeshCurrentForInputs(coord, world.GetBlockWorld());
  }
  if (!demand || !ChunkSliceHasCurrentLightSettlement(world, coord))
  {
    return false;
  }
  const auto published = cache.GetMeshPublishRevs(coord);
  return published.light_rev == chunk->GetLightFieldRevision() &&
         cache.GetMeshedLightRevision(coord) ==
             chunk->GetLightFieldRevision() &&
         (!ChunkDemandAuthorityEnabled() ||
          (demand->desired_light_rev <= demand->published_light_rev &&
           demand->desired_geom_rev <= demand->published_geom_rev &&
           demand->desired_coverage_gen <= demand->published_coverage_gen)) &&
         mesh.GetChunkMeshRevision(coord) <= published.geom_rev &&
         cache.IsPublishedMeshCurrentForInputs(coord, world.GetBlockWorld());
}

inline bool CurrentSlicePublicationReadyForWarmup(const UWorld &world,
                                                  glm::ivec3 coord)
{
  return !world.GetMeshService().IsChunkMeshDirty(coord) &&
         CurrentSlicePublicationInputsReadyForWarmup(world, coord);
}

inline bool CurrentOccludedSliceReadyForWarmup(const UWorld &world,
                                               glm::ivec3 coord)
{
  return !world.GetMeshService().HasDrawableGreedyMesh(coord) &&
         CurrentSlicePublicationReadyForWarmup(world, coord);
}

inline int CountMissingSlicesInRange(const UBlockWorld &world,
                                     const UWorldMeshService *mesh_service,
                                     glm::ivec3 ground_chunk_coord, int min_y,
                                     int max_y)
{
  if (!mesh_service)
  {
    return 0;
  }
  const int cy0 = FloorDiv(min_y, CHUNK_SIZE);
  const int cy1 = FloorDiv(max_y, CHUNK_SIZE);
  int marked = 0;
  for (int cy = cy0; cy <= cy1; ++cy)
  {
    const glm::ivec3 coord(ground_chunk_coord.x, cy, ground_chunk_coord.z);
    const UChunk *chunk = world.GetChunkManager().GetChunk(coord);
    const bool mesh_satisfying =
        chunk && mesh_service->HasMeshSatisfyingColumnReady(coord);
    const bool geometry_debt =
        mesh_satisfying && mesh_service->HasGeometryPublicationDebt(
                               coord, chunk->GetIncarnation());
    if (!chunk || (mesh_satisfying && !geometry_debt) ||
        mesh_service->IsPendingGpuApply(coord) ||
        mesh_service->HasInflightMeshBuild(coord))
    {
      continue;
    }
    if (!chunk->IsAirOnly())
    {
      ++marked;
    }
  }
  return marked;
}

inline FocusColumnVisualClass ClassifyFocusColumnVisual(const UWorld &world,
                                                        glm::ivec3 focus_ground,
                                                        int dx, int dz)
{
  const glm::ivec3 ground(focus_ground.x + dx, 0, focus_ground.z + dz);
  const ColumnRenderableState state =
      world.GetColumnRenderableState(glm::ivec2(ground.x, ground.z));
  if (!world.IsTerrainColumnCompleteFast(ground) &&
      state.reason != ColumnRenderableState::BlockReason::MissingMesh)
  {
    return FocusColumnVisualClass::TerrainIncomplete;
  }
  bool face_debt = false;
  if (const ColumnRecord *rec =
          world.GetColumnRecords().Find(glm::ivec2(ground.x, ground.z)))
  {
    face_debt = ColumnHasFaceDebt(rec->face_debt_mask);
  }
  if (state.draw_ok && face_debt)
  {
    return FocusColumnVisualClass::FaceDebt;
  }
  using Reason = ColumnRenderableState::BlockReason;
  switch (state.reason)
  {
  case Reason::PendingLight:
    if (!state.draw_ok)
      return FocusColumnVisualClass::PendingLight;
    break;
  case Reason::StickyRemesh:
    if (!state.draw_ok)
      return FocusColumnVisualClass::StickyRemesh;
    break;
  case Reason::StaleDark:
    if (!state.draw_ok)
      return FocusColumnVisualClass::StaleDark;
    break;
  case Reason::MissingMesh:
    if (ShouldClassifyMissingMeshAsFaceDebt(face_debt,
                                            state.stable_face_debt_only))
    {
      return FocusColumnVisualClass::FaceDebt;
    }
    return FocusColumnVisualClass::MissingMesh;
  case Reason::GpuInFlight:
    return FocusColumnVisualClass::GpuInFlight;
  case Reason::NotLoaded:
    if (!state.draw_ok)
      return FocusColumnVisualClass::NotLoaded;
    break;
  case Reason::NotReadyState:
    if (!state.draw_ok)
      return FocusColumnVisualClass::NotReadyState;
    break;
  case Reason::None:
    break;
  }
  if (face_debt)
  {
    return FocusColumnVisualClass::FaceDebt;
  }
  return FocusColumnVisualClass::Ready;
}

inline bool IsUnfinishedFocusColumnVisual(FocusColumnVisualClass visual_class)
{
  switch (visual_class)
  {
  case FocusColumnVisualClass::PendingLight:
  case FocusColumnVisualClass::StickyRemesh:
  case FocusColumnVisualClass::StaleDark:
  case FocusColumnVisualClass::MissingMesh:
  case FocusColumnVisualClass::NotLoaded:
  case FocusColumnVisualClass::NotReadyState:
  case FocusColumnVisualClass::FaceDebt:
    return true;
  case FocusColumnVisualClass::Ready:
  case FocusColumnVisualClass::TerrainIncomplete:
  case FocusColumnVisualClass::GpuInFlight:
  case FocusColumnVisualClass::Count:
    return false;
  }
  return false;
}

} // namespace cutum
