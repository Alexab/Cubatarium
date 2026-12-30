#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Textures/TextureBase.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Lighting/TerrainRelightCoordinator.h"
#include "World/Lighting/TerrainRelightQueue.h"
#include "World/Math/GridMath.h"
#include "World/Persistence/WorldPersistence.h"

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
    std::cerr << "FAIL [relight_queue]: " << msg << "\n";
    ++Failures;
  }
}

std::shared_ptr<cutum::UWorld> CreateRelightQueueWorld()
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
  return world;
}

void TestPriorityAndFarEnqueueDedupAndPromote()
{
  auto world = CreateRelightQueueWorld();
  auto *queue = world->GetRelightCoordinator().Queue(*world);
  Check(queue != nullptr, "Coordinator exposes UTerrainRelightQueue");
  if (!queue)
  {
    return;
  }
  queue->ClearPendingRelights("test_start");

  const glm::ivec2 far_key(22 * cutum::CHUNK_SIZE, 0);
  const glm::ivec2 prio_key(1 * cutum::CHUNK_SIZE, 0);

  queue->EnqueueTerrainColumnRelight(far_key.x, far_key.y, /*priority=*/false,
                                     0, 31, "test");
  Check(queue->GetPendingTerrainColumnRelightCount() == 1,
        "Single far enqueue adds 1 FIFO entry");
  Check(queue->IsTerrainColumnRelightQueued(far_key),
        "Far column is reported queued");
  const auto initial_far_info = queue->GetTerrainColumnRelightQueueInfo(far_key);
  Check(initial_far_info.keyed && initial_far_info.in_deque &&
            !initial_far_info.priority,
        "Initial far enqueue sits in ordinary FIFO");

  queue->EnqueueTerrainColumnRelight(far_key.x, far_key.y, /*priority=*/false,
                                     16, 63, "test");
  Check(queue->GetPendingTerrainColumnRelightCount() == 1,
        "Duplicate far enqueue coalesces into 1 FIFO entry");
  const auto far_info = queue->GetTerrainColumnRelightQueueInfo(far_key);
  Check(far_info.keyed && far_info.in_deque && far_info.priority,
        "Coalesced enqueue promotes entry to priority queue");
  Check(far_info.y_band_defined && far_info.min_world_y == 0 &&
            far_info.max_world_y == 63,
        "Coalesced enqueue merges Y bands [0,31] U [16,63] -> [0,63]");

  queue->EnqueueTerrainColumnRelight(prio_key.x, prio_key.y, /*priority=*/true,
                                     0, 47, "test");
  Check(queue->GetPendingTerrainColumnRelightCount() == 2,
        "Priority enqueue adds second distinct column");

  // Promote far_key into priority queue
  queue->PromoteTerrainColumnRelight(far_key);
  const auto promoted_info = queue->GetTerrainColumnRelightQueueInfo(far_key);
  Check(promoted_info.keyed && promoted_info.in_deque && promoted_info.priority,
        "PromoteTerrainColumnRelight moves column into priority queue");

  // Prioritize moves far_key to head (index 0)
  const bool moved = queue->PrioritizeTerrainColumnRelight(far_key, false);
  Check(moved, "PrioritizeTerrainColumnRelight succeeds for queued column");
  const auto head_info = queue->GetTerrainColumnRelightQueueInfo(far_key);
  Check(head_info.priority && head_info.queue_index == 0,
        "Prioritized column is placed at priority head (index 0)");
}

void TestTrimPinAndDeferredFarRoundTrip()
{
  auto world = CreateRelightQueueWorld();
  auto *queue = world->GetRelightCoordinator().Queue(*world);
  if (!queue)
  {
    return;
  }
  queue->ClearPendingRelights("test_trim");

  // Enqueue 5 far columns at cx=20..24 plus a distant pinned column at cx=40
  const std::vector<int> test_cols = {20, 21, 22, 23, 24, 40};
  for (int cx : test_cols)
  {
    queue->EnqueueTerrainColumnRelight(cx * cutum::CHUNK_SIZE, 0,
                                       /*priority=*/false, 0, 63, "test_trim");
  }
  Check(queue->GetPendingTerrainColumnRelightCount() == 6,
        "6 far columns enqueued");

  // Pin column (40,0) — farthest — so trimming to soft_cap=3 MUST preserve (40,0)
  queue->SetRelightFifoPin(glm::ivec2(40, 0), true);
  const int dropped =
      queue->TrimFarRelightFifoFarthest(glm::ivec3(0, 0, 0), /*soft_cap=*/3,
                                        /*protect_horiz=*/20);
  Check(dropped == 3, "TrimFarRelightFifoFarthest trims 6 -> 3");
  Check(queue->GetPendingTerrainColumnRelightCount() == 3,
        "Pending count after trim equals soft_cap=3");
  Check(queue->IsTerrainColumnRelightQueued(glm::ivec2(40 * cutum::CHUNK_SIZE, 0)),
        "Pinned column (40,0) survives farthest trim");
  Check(queue->IsTerrainColumnRelightQueued(glm::ivec2(20 * cutum::CHUNK_SIZE, 0)),
        "Protected column (20,0) survives trim");

  // Evicted columns must be preserved in DeferredFarRelightColumns
  const auto sizes = queue->GetTerrainRelightQueueSizes();
  Check(sizes.deferred_columns == 3,
        "Trimmed victims are preserved in DeferredFarRelightColumns");

  // Clear pin and clear FIFO so deferred columns can be admitted back
  queue->SetRelightFifoPin(glm::ivec2(0, 0), false);
  for (int cx : test_cols)
  {
    const glm::ivec2 key(cx * cutum::CHUNK_SIZE, 0);
    if (queue->IsTerrainColumnRelightQueued(key))
    {
      queue->CancelTerrainColumnRelight(key);
    }
  }
  Check(queue->GetPendingTerrainColumnRelightCount() == 0,
        "CancelTerrainColumnRelight empties remaining queued entries");

  // Re-admit deferred columns within radius 25 of focus (0,0)
  const int admitted = queue->AdmitDeferredFarRelightColumns(
      *world, glm::ivec3(0, 0, 0), /*pin_horiz=*/25);
  Check(admitted == 3, "AdmitDeferredFarRelightColumns re-admits all 3 deferred victims");
  Check(queue->GetPendingTerrainColumnRelightCount() == 3,
        "Re-admitted deferred columns enter FIFO");
  Check(queue->GetTerrainRelightQueueSizes().deferred_columns == 0,
        "Deferred far map clears after admission");

  queue->ClearPendingRelights("test_end");
  Check(queue->GetPendingTerrainColumnRelightCount() == 0 &&
            queue->GetTerrainRelightQueueSizes().fifo_keys == 0,
        "ClearPendingRelights leaves empty queue and key index");
}

void TestPromoteNearAndCoordinatorReset()
{
  auto world = CreateRelightQueueWorld();
  auto &coord = world->GetRelightCoordinator();
  auto *queue = coord.Queue(*world);
  if (!queue)
  {
    return;
  }
  queue->ClearPendingRelights("test_promote_near");

  // 2 near columns (dist 1, 2) and 1 far column (dist 10)
  queue->EnqueueTerrainColumnRelight(1 * cutum::CHUNK_SIZE, 0, false, 0, 31,
                                     "near1");
  queue->EnqueueTerrainColumnRelight(2 * cutum::CHUNK_SIZE, 0, false, 0, 31,
                                     "near2");
  queue->EnqueueTerrainColumnRelight(10 * cutum::CHUNK_SIZE, 0, false, 0, 31,
                                     "far10");

  const int promoted =
      queue->PromoteNearTerrainColumnRelights(glm::ivec3(0, 0, 0), 2);
  Check(promoted == 2, "PromoteNearTerrainColumnRelights promotes 2 near columns");
  Check(queue->GetTerrainColumnRelightQueueInfo(glm::ivec2(1 * cutum::CHUNK_SIZE, 0))
            .priority,
        "Near column (1,0) promoted to priority");
  Check(!queue->GetTerrainColumnRelightQueueInfo(glm::ivec2(10 * cutum::CHUNK_SIZE, 0))
             .priority,
        "Far column (10,0) stays in ordinary FIFO");

  coord.Reset(*world);
  queue->ClearPendingRelights("cleanup");
}

} // namespace

int RunRelightQueueTests()
{
  Failures = 0;
  TestPriorityAndFarEnqueueDedupAndPromote();
  TestTrimPinAndDeferredFarRoundTrip();
  TestPromoteNearAndCoordinatorReset();
  return Failures;
}

} // namespace cutum_test
