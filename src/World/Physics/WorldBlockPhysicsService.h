#ifndef WORLDBLOCKPHYSICSSERVICE_H
#define WORLDBLOCKPHYSICSSERVICE_H

#include "World/Physics/BlockUpdateQueue.h"
#include "World/Physics/FallingBlocksSystem.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "World/Physics/FluidStepClock.h"
#include "World/Physics/FluidTickGovernor.h"
#include "World/Physics/FluidUpdateSet.h"
#include "World/Physics/IUBlockPhysicsService.h"
#include "World/Physics/MaterialReactionRules.h"
#include "World/Physics/PhysicsProfile.h"
#include "World/Chunks/ChunkManager.h"

#include <glm/glm.hpp>
#include <bitset>
#include <list>

namespace cutum
{

class UWorldBlockPhysicsService : public IUBlockPhysicsService
{
public:
  explicit UWorldBlockPhysicsService(const UBlockWorld &terrain) : Terrain(terrain) {}
  void SetBudgets(const PhysicsBudgets &budgets);
  void SetFeatureFlags(const PhysicsFeatureFlags &flags);

  void PublishBlockChanged(glm::ivec3 blockPos, glm::ivec3 chunkCoord,
                           uint64_t triggerTick, uint64_t localOrder);
  void PublishNeighborChanged(glm::ivec3 blockPos, glm::ivec3 chunkCoord,
                              uint64_t triggerTick, uint64_t localOrder);
  void PublishSupportLost(glm::ivec3 blockPos, glm::ivec3 chunkCoord,
                          uint64_t triggerTick, uint64_t localOrder);
  void PublishFluid(glm::ivec3 blockPos);
  void WakeNearbyFluids(const UBlockWorld &blockWorld,
                        const UBlockDefinitionStorage &definitions,
                        glm::ivec3 center, int radius_blocks);

  void TickBlockPhysics(UWorld &world) override;
  void RetireBlockWork(std::optional<glm::ivec3> section);
  void ResetRuntimeState();
  void ClearFluidQueue();
  uint64_t GetFluidStepTick() const { return FluidClock.tick; }
  const BlockUpdateQueueStats &GetBlockQueueStats() const
  {
    return BlockQueue.GetStats();
  }
  const FluidUpdateSetStats &GetFluidQueueStats() const
  {
    return FluidQueue.GetStats();
  }
  size_t GetDeferredBlockSectionCount() const { return DeferredBlockSections.size(); }

private:
  static constexpr int DeferredSide = CHUNK_SIZE + 2;
  static constexpr int DeferredVolume = DeferredSide * DeferredSide * DeferredSide;
  struct DeferredBlockSection
  {
    glm::ivec3 Coord;
    uint64_t Incarnation;
    std::bitset<DeferredVolume> Cells;
    std::bitset<DeferredVolume> FallingOnly;
    size_t NextCell{0};
  };
  struct DeferredBlockEvent
  {
    BlockUpdateEvent Event;
    bool FallingOnly;
  };

  static bool ShouldCheckFalling(const BlockUpdateEvent &event);
  uint64_t GetTerrainIncarnation(glm::ivec3 section) const;
  void PublishBlockEvent(BlockUpdateEvent event);
  void DeferBlockEvent(const BlockUpdateEvent &event, bool falling_only = false);
  DeferredBlockEvent PopDeferredBlockEvent();
  void PublishFluidChange(UWorld &world, const FluidSpreadChange &change);

  const UBlockWorld &Terrain;
  PhysicsFeatureFlags Flags;
  PhysicsBudgets Budgets;
  UBlockUpdateQueue BlockQueue;
  std::list<DeferredBlockSection> DeferredBlockSections;
  std::unordered_map<glm::ivec3, std::list<DeferredBlockSection>::iterator, IVec3Hash>
      DeferredBlockBySection;
  bool GiveDeferredBlockTurn{false};
  UFluidUpdateSet FluidQueue;
  UFluidTickGovernor FluidGovernor;
  FluidStepClock FluidClock;
  UFallingBlocksSystem FallingSystem;
  UFluidSpreadSystem FluidSystem;
  UMaterialReactionRules MaterialRules;
};

} // namespace cutum

#endif // WORLDBLOCKPHYSICSSERVICE_H
