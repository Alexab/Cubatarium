#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Lighting/LitApplyInstaller.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/RelightInstallPlanner.h"

#include <climits>
#include <iostream>
#include <memory>
#include <vector>

namespace cutum_test
{

namespace
{

int Failures = 0;

void Check(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [mark_relit_real]: " << msg << "\n";
    ++Failures;
  }
}

std::shared_ptr<cutum::UWorld> CreateLitWorld()
{
  auto tex_base = std::make_shared<cutum::UTextureBaseStorage>();
  auto tex_cube = std::make_shared<cutum::UTextureCubeStorage>(tex_base);
  auto defs = std::make_shared<cutum::UBlockDefinitionStorage>();
  {
    cutum::BlockDefinition stone{};
    stone.Id = 1;
    stone.Name = "stone";
    stone.Physics = cutum::BlockPhysicsProfile::Solid();
    defs->ReplaceAll({{1, stone}}, {{"stone", 1}});
  }
  auto world = std::make_shared<cutum::UWorld>(tex_cube, nullptr);
  world->SetBlockDefinitionStorage(defs);
  world->GetBlockRegistry().Reload();
  cutum::ProceduralSettings settings = world->GetProceduralSettings();
  settings.MinHeight = 0;
  settings.MaxHeight = 31;
  settings.SeaLevel = 8;
  world->SetProceduralSettings(settings, /*regenerate_now=*/false);
  return world;
}

void PopulateClosedNeighborhood(cutum::UWorld &world, glm::ivec2 center_col,
                                cutum::BlockId id)
{
  for (int dz = -1; dz <= 1; ++dz)
  {
    for (int dx = -1; dx <= 1; ++dx)
    {
      for (int cy = 0; cy <= 1; ++cy)
      {
        const glm::ivec3 coord(center_col.x + dx, cy, center_col.y + dz);
        const glm::ivec3 origin = coord * cutum::CHUNK_SIZE;
        world.GetBlockWorld().SetBlock(origin + glm::ivec3(4, 4, 4), id);
        if (cutum::UChunk *chunk =
                world.GetBlockWorld().GetChunkManager().GetChunk(coord))
        {
          chunk->BumpLightFieldRevision();
        }
      }
    }
  }
}

void CertifyColumnLighting(cutum::UWorld &world, glm::ivec2 col)
{
  const int world_x = col.x * cutum::CHUNK_SIZE;
  const int world_z = col.y * cutum::CHUNK_SIZE;
  world.EnqueueAsyncTerrainColumnRelight(
      world_x, world_z, 0, 31, /*include_skylight=*/true,
      /*include_block_light=*/true, /*finalize_pending_gate=*/false,
      /*visible_draw_gate_repair=*/false, "mark_relit_real_test");
  world.WaitForPendingRelightJobs();
  world.DrainAsyncRelightResults(4, /*priority_mesh=*/false,
                                 /*enqueue_background_frontier=*/false);
}

void TestUnsupportedDomainRejected()
{
  auto world = CreateLitWorld();
  auto &installer = world->GetLitApplyInstaller();
  const auto before_invoked = world->GetPhysicsTelemetry().MarkRelitInvokedN;

  // Out-of-domain coordinate (INT_MAX) must reject the entire batch cleanly.
  installer.MarkRelitChunksForMesh(
      *world, {glm::ivec3(INT_MAX, 0, 0)}, /*priority_mesh=*/true,
      {glm::ivec2(INT_MAX, 0)}, /*finalize_pending_gate=*/true,
      /*primary_only=*/false, /*visible_draw_gate_repair=*/false);

  Check(world->GetPhysicsTelemetry().MarkRelitInvokedN == before_invoked,
        "Unsupported domain batch must be rejected before incrementing telemetry");
}

void TestExecuteLitApplyPlanDirtyAndCertificateGate()
{
  auto world = CreateLitWorld();
  auto &installer = world->GetLitApplyInstaller();
  const glm::ivec2 col(1, 2);
  const glm::ivec3 ground(1, 0, 2);
  const glm::ivec3 slice(1, 0, 2);
  PopulateClosedNeighborhood(*world, col, 1);

  world->NotePendingLightBeforeMesh(ground, 0, 31, "test_plan");
  Check(world->IsPendingLightBeforeMesh(col),
        "Column should enter PendingLightBeforeMesh");

  cutum::LitApplyPlan plan{};
  plan.path = cutum::ColumnInstallPath::PrimaryConsume;
  plan.mark_dirty_priority.push_back(slice);
  plan.request_raa.push_back(slice);
  plan.prefer_kick_gpu.push_back(slice);
  plan.erase_pending_light = true;
  plan.erase_inflight = true;
  plan.enqueue_first_mesh = true;
  plan.first_mesh_column = col;
  plan.fsm_after = cutum::ColumnEmergeState::LitReady;
  plan.skip_already_dirty_n = 2;
  plan.skip_inflight_n = 1;

  // 1) Without a light certificate, guarded invariant MUST keep column pending.
  installer.ExecuteLitApplyPlan(*world, plan, col, ground,
                                /*finalize_gate=*/true,
                                /*light_repair_reserved=*/false);

  const auto &telem = world->GetPhysicsTelemetry();
  Check(telem.MarkRelitPreferKickN >= 1,
        "ExecuteLitApplyPlan executes prefer_kick_gpu");
  Check(telem.MarkRelitRemeshAfterApplyN >= 1,
        "ExecuteLitApplyPlan executes request_raa");
  Check(telem.MarkRelitScheduleN >= 1,
        "ExecuteLitApplyPlan admits priority dirty slice");
  Check(telem.MarkRelitPathPrimaryConsumeN >= 1,
        "ExecuteLitApplyPlan counts PrimaryConsume path");
  Check(telem.MarkRelitSkipAlreadyDirtyN == 2 && telem.MarkRelitSkipInflightN == 1,
        "ExecuteLitApplyPlan accumulates planner skip counters");
  Check(telem.MarkRelitEnqueueFirstMeshN >= 1,
        "ExecuteLitApplyPlan enqueues FirstMesh work");
  Check(world->GetMeshService().IsChunkMeshDirty(slice),
        "Admitted priority slice is marked dirty in UWorldMeshService");
  Check(world->GetMeshService().IsRemeshAfterApplyPending(slice),
        "RequestRemeshAfterApply recorded in UWorldMeshService");
  Check(world->IsPendingLightBeforeMesh(col),
        "Uncertified slice must NOT clear PendingLightBeforeMesh (light certificate invariant)");

  // 2) After computing & publishing a complete light certificate across the
  // closed 3x3 neighborhood, finalizing clears PendingLightBeforeMesh and
  // advances column emerge state to LitReady.
  CertifyColumnLighting(*world, col);
  installer.ExecuteLitApplyPlan(*world, plan, col, ground,
                                /*finalize_gate=*/true,
                                /*light_repair_reserved=*/false);
  Check(!world->IsPendingLightBeforeMesh(col),
        "Certified finalized plan clears PendingLightBeforeMesh");
  Check(world->GetColumnEmergeState(ground) == cutum::ColumnEmergeState::LitReady,
        "Certified finalized plan advances column emerge state to LitReady");

  world->GetColumnFlowExecutor().RetireWorld(world.get());
}

void TestMarkRelitChunksForMeshPrimaryBand()
{
  auto world = CreateLitWorld();
  auto &installer = world->GetLitApplyInstaller();
  installer.Reset();

  const glm::ivec2 col(0, 0);
  const glm::ivec3 ground(0, 0, 0);
  const glm::ivec3 slice0(0, 0, 0);
  const glm::ivec3 slice1(0, 1, 0);
  PopulateClosedNeighborhood(*world, col, 1);

  world->NotePendingLightBeforeMesh(ground, 0, 31, "test_primary_band");
  world->SetColumnEmergeState(ground, cutum::ColumnEmergeState::Lighting);
  CertifyColumnLighting(*world, col);

  const auto invoked_before = world->GetPhysicsTelemetry().MarkRelitInvokedN;
  const auto bands_before = world->GetPhysicsTelemetry().MarkRelitBandsN;

  installer.MarkRelitChunksForMesh(
      *world, {slice0, slice1}, /*priority_mesh=*/true, {col},
      /*finalize_pending_gate=*/true, /*primary_only=*/false,
      /*visible_draw_gate_repair=*/false);

  const auto &telem = world->GetPhysicsTelemetry();
  Check(telem.MarkRelitInvokedN == invoked_before + 1,
        "MarkRelitChunksForMesh increments MarkRelitInvokedN");
  Check(telem.MarkRelitBandsN > bands_before,
        "MarkRelitChunksForMesh builds column Y bands");
  Check(world->GetMeshService().IsChunkMeshDirty(slice0),
        "Primary relit slice without prior mesh is scheduled dirty");
  Check(!world->IsPendingLightBeforeMesh(col),
        "Certified LitDrawable terminal clears PendingLightBeforeMesh");

  const cutum::ColumnRecord *rec = world->GetColumnRecords().Find(col);
  Check(rec != nullptr &&
            rec->visual_obligation == cutum::VisualObligation::LitDrawable,
        "Non-dark relit primary column reaches LitDrawable obligation");

  world->GetColumnFlowExecutor().RetireWorld(world.get());
}

void TestEmptyRelitChunksGraceful()
{
  auto world = CreateLitWorld();
  auto &installer = world->GetLitApplyInstaller();
  const glm::ivec2 col(3, 3);
  const glm::ivec3 ground(3, 0, 3);
  PopulateClosedNeighborhood(*world, col, 1);

  world->NotePendingLightBeforeMesh(ground, 0, 31, "test_empty");
  CertifyColumnLighting(*world, col);
  const auto invoked_before = world->GetPhysicsTelemetry().MarkRelitInvokedN;

  installer.MarkRelitChunksForMesh(*world, {}, /*priority_mesh=*/true, {col},
                                   /*finalize_pending_gate=*/true,
                                   /*primary_only=*/false,
                                   /*visible_draw_gate_repair=*/false);

  Check(world->GetPhysicsTelemetry().MarkRelitInvokedN == invoked_before + 1,
        "Empty relit_chunks path runs cleanly and records invocation");
  Check(!world->IsPendingLightBeforeMesh(col),
        "Certified empty relit_chunks finalization clears PendingLightBeforeMesh");
  Check(world->GetColumnEmergeState(ground) == cutum::ColumnEmergeState::LitReady,
        "Certified empty relit_chunks advances column emerge state to LitReady");

  world->GetColumnFlowExecutor().RetireWorld(world.get());
}

} // namespace

int RunMarkRelitRealTests()
{
  Failures = 0;
  TestUnsupportedDomainRejected();
  TestExecuteLitApplyPlanDirtyAndCertificateGate();
  TestMarkRelitChunksForMeshPrimaryBand();
  TestEmptyRelitChunksGraceful();
  return Failures;
}

} // namespace cutum_test
