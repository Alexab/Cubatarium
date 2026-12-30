#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/EnterWarmupCoordinator.h"
#include "World/Core/IUWorldSubsystemAccess.h"
#include "World/Core/World.h"
#include "World/Core/WorldVisualReadinessService.h"
#include "World/Streaming/ColumnFlowExecutor.h"

#include <iostream>
#include <memory>

namespace cutum_test
{
namespace
{

int Failures = 0;

void Check(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [world_readiness_unload]: " << msg << "\n";
    ++Failures;
  }
}

std::unique_ptr<cutum::UWorld> CreateConfiguredWorld()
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
  auto world = std::make_unique<cutum::UWorld>(tex_cube, nullptr);
  world->SetBlockDefinitionStorage(defs);
  world->GetBlockRegistry().Reload();
  return world;
}

void TestIsColumnBusyForUnload()
{
  auto world = CreateConfiguredWorld();
  const glm::ivec2 col(5, -3);
  const glm::ivec3 ground(5, 0, -3);

  Check(!world->IsColumnBusyForUnload(col),
        "Fresh column is not busy for unload");
  Check(!cutum::UWorldVisualReadinessService::IsColumnBusyForUnload(*world, col),
        "UWorldVisualReadinessService delegates IsColumnBusyForUnload");

  // Pending light makes column busy for unload.
  world->NotePendingLightBeforeMesh(ground, 0, 31, "test_unload_guard");
  Check(world->IsColumnBusyForUnload(col),
        "PendingLightBeforeMesh marks column busy for unload");

  // Separate column with a ColumnFlow repair ticket is also busy for unload.
  const glm::ivec2 flow_col(9, 2);
  Check(!world->IsColumnBusyForUnload(flow_col),
        "Unrelated column starts idle for unload");
  auto &flow = world->GetColumnFlowExecutor();
  flow.BindDecideWorld(world.get());
  flow.EnqueueForWorld(*world, flow_col, cutum::ColumnWorkKind::FirstMesh, 80);
  Check(world->IsColumnBusyForUnload(flow_col),
        "Live ColumnFlow repair ticket marks column busy for unload");

  flow.Clear();
  Check(!world->IsColumnBusyForUnload(flow_col),
        "Clearing flow ticket releases unload busyness");
}

void TestReadinessAndWarmupFacades()
{
  auto world = CreateConfiguredWorld();

  Check(!cutum::UWorldVisualReadinessService::CanRecoverUnlitFocusMeshes(
            *world, 0),
        "Zero budget cannot recover unlit focus meshes");
  Check(cutum::UWorldVisualReadinessService::CountUnfinishedVisualNear(
            *world, glm::ivec3(0), 2) >= 0,
        "UWorldVisualReadinessService counts unfinished visual columns safely");
  Check(cutum::UWorldVisualReadinessService::AdmitFocusMeshIngress(*world, 4) ==
            0,
        "Empty world admits zero focus mesh ingress");

  // Enter warmup coordinator queries execute cleanly on configured world.
  (void)cutum::UEnterWarmupCoordinator::IsSpawnMeshRingReady(*world);
  (void)cutum::UEnterWarmupCoordinator::NeedsEnterGameVisualWarmup(*world);
  (void)cutum::UEnterWarmupCoordinator::IsEnterVisibilityReady(*world);
  Check(true, "UEnterWarmupCoordinator readiness queries execute cleanly");
}

} // namespace

int RunWorldReadinessUnloadTests()
{
  Failures = 0;
  TestIsColumnBusyForUnload();
  TestReadinessAndWarmupFacades();
  return Failures;
}

} // namespace cutum_test
