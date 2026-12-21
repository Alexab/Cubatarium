// Stage 5.4: fluid writes against terrain residency.
//
// `--hypothesis` asserts the behaviour reported by the audit (run it on a
// build without the fix to confirm the defect); the default mode asserts the
// fixed behaviour:
//   1. A known-air section of a resident column accepts fluid and gets a
//      chunk object, but never outside the vertical profile or in a column
//      the owner does not admit.
//   2. A stray chunk of a column that is not resident/complete (an edge
//      fragment) refuses fluid.
//   3. Retiring a terrain section removes its cells from the fluid queue.

#include "Test/FluidTestHelpers.h"

#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidFillPolicy.h"
#include "World/Physics/FluidUpdateSet.h"

// The fix publishes CUBATARIUM_FLUID_TERRAIN_ADMISSION from FluidUpdateSet.h;
// without it this file still builds against the original code (hypothesis).
#include <algorithm>
#include <cstring>
#include <iostream>
#include <set>

namespace
{
constexpr const char *kTestName = "fluid_terrain_guard_test";
constexpr cutum::BlockId kStone = 8;
constexpr cutum::BlockId kWater = 9;

bool Hypothesis = false;

void Check(bool fixed_expectation, const char *message)
{
  // In hypothesis mode every assertion is inverted: the defect must show.
  FluidTest::Expect(Hypothesis ? !fixed_expectation : fixed_expectation, kTestName, message);
}

struct AdmittedColumns
{
  std::set<std::pair<int, int>> columns;
  static bool Admit(const void *context, glm::ivec3 column)
  {
    const auto &self = *static_cast<const AdmittedColumns *>(context);
    return self.columns.count({column.x, column.z}) != 0;
  }
};

#ifdef CUBATARIUM_FLUID_TERRAIN_ADMISSION
void InstallAdmission(cutum::UBlockWorld &world, const AdmittedColumns &admitted)
{
  world.SetTerrainColumnWriteAdmission(&AdmittedColumns::Admit, &admitted);
}
#else
void InstallAdmission(cutum::UBlockWorld &, const AdmittedColumns &) {}
#endif

void TestKnownAirSectionReceivesFluid()
{
  auto definitions = FluidTest::MakeTestFluidDecorDefinitions();
  cutum::UBlockWorld world;
  AdmittedColumns admitted;
  admitted.columns = {{0, 0}, {1, 0}};
  InstallAdmission(world, admitted);
  // Every absent section at or above y=1 is proven air (open sky).
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3 c) { return c.y >= 1; });
  for (int x = 0; x < 2 * cutum::CHUNK_SIZE; ++x)
    for (int z = 0; z < cutum::CHUNK_SIZE; ++z)
      world.SetBlock(glm::ivec3(x, 0, z), kStone);
  const glm::ivec3 above(1, 16, 1);
  const glm::ivec3 section = cutum::UChunkManager::WorldToChunk(above);
  FluidTest::Expect(world.IsKnownAbsentAirChunk(section), kTestName,
                    "setup: the section above the floor is known air");
  FluidTest::Expect(!world.GetChunkManager().HasChunk(section), kTestName,
                    "setup: a known-air section has no chunk object");

  Check(cutum::UFluidFillPolicy::CanReceiveFluid(world, *definitions, above),
        "known-air section of a resident column receives fluid");
  cutum::UFluidFillPolicy::ApplyFluidFill(world, *definitions, above, kWater,
                                          cutum::FluidCellState::Source());
  Check(world.GetChunkManager().HasChunk(section) && world.GetBlock(above) == kWater,
        "fluid creates the chunk object of a known-air section");

  // Outside the vertical profile "known air" is only a bound, never storage.
  const glm::ivec3 sky(1, world.GetVerticalProfile().MaxY + 40, 1);
  FluidTest::Expect(!cutum::UFluidFillPolicy::CanReceiveFluid(world, *definitions, sky),
                    kTestName, "fluid never creates chunks above the vertical profile");
  cutum::UFluidFillPolicy::ApplyFluidFill(world, *definitions, sky, kWater,
                                          cutum::FluidCellState::Source());
  FluidTest::Expect(!world.GetChunkManager().HasChunk(cutum::UChunkManager::WorldToChunk(sky)),
                    kTestName, "no chunk object above the vertical profile");
}

void TestKnownAirOfUnadmittedColumnStaysEmpty()
{
  auto definitions = FluidTest::MakeTestFluidDecorDefinitions();
  cutum::UBlockWorld world;
  AdmittedColumns admitted; // Nothing is resident.
  InstallAdmission(world, admitted);
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3 c) { return c.y >= 1; });
  const glm::ivec3 above(1, 16, 1);
  FluidTest::Expect(!cutum::UFluidFillPolicy::CanReceiveFluid(world, *definitions, above),
                    kTestName, "known air of an unloaded column never receives fluid");
  cutum::UFluidFillPolicy::ApplyFluidFill(world, *definitions, above, kWater,
                                          cutum::FluidCellState::Source());
  FluidTest::Expect(!world.GetChunkManager().HasChunk(cutum::UChunkManager::WorldToChunk(above)),
                    kTestName, "no chunk object in an unloaded column");
}

void TestStrayChunkOfUnloadedColumnRefusesFluid()
{
  auto definitions = FluidTest::MakeTestFluidDecorDefinitions();
  cutum::UBlockWorld world;
  AdmittedColumns admitted;
  admitted.columns = {{0, 0}};
  InstallAdmission(world, admitted);
  // Column (5,0) only has one stray slice (e.g. a light fallback chunk or a
  // fragment left while the column streams in/out).
  const glm::ivec3 stray_section(5, 2, 0);
  world.GetChunkManager().EnsureChunk(stray_section);
  const glm::ivec3 cell = stray_section * cutum::CHUNK_SIZE + glm::ivec3(3, 3, 3);
  FluidTest::Expect(world.GetChunkManager().HasChunk(stray_section) && world.IsAir(cell),
                    kTestName, "setup: stray chunk with air");
  Check(!cutum::UFluidFillPolicy::CanReceiveFluid(world, *definitions, cell),
        "a stray chunk of an unloaded column refuses fluid");
  cutum::UFluidFillPolicy::ApplyFluidFill(world, *definitions, cell, kWater,
                                          cutum::FluidCellState::Source());
  Check(world.GetBlock(cell) != kWater, "no fluid is written into the fragment");
}

void TestRetiredSectionLeavesFluidQueue()
{
  cutum::UBlockWorld world;
  cutum::UFluidUpdateSet queue;
  cutum::PhysicsBudgets budgets;
  budgets.FluidBlocksPerTickMax = 64;
  queue.SetBudgets(budgets);
#ifdef CUBATARIUM_FLUID_TERRAIN_ADMISSION
  // Production wiring: UWorld -> UWorldBlockPhysicsService::RetireBlockWork.
  world.GetChunkManager().OnTerrainRetired = [&queue](std::optional<glm::ivec3> section) {
    if (section)
      queue.RemoveSection(*section);
    else
      queue.Clear();
  };
#endif
  const glm::ivec3 retired_cell(4, 20, 4);  // section (0,1,0)
  const glm::ivec3 kept_cell(4, 4, 4);      // section (0,0,0)
  world.SetBlock(retired_cell, kWater);
  world.SetBlock(kept_cell, kWater);
  queue.Enqueue(retired_cell);
  queue.Enqueue(kept_cell);
  world.GetChunkManager().RemoveChunk(cutum::UChunkManager::WorldToChunk(retired_cell));
  // A later incarnation of the section must not inherit the stale cell.
  world.SetBlock(retired_cell + glm::ivec3(1, 0, 0), kStone);
  const auto popped = queue.PopBudgeted();
  const bool stale = std::find(popped.begin(), popped.end(), retired_cell) != popped.end();
  const bool kept = std::find(popped.begin(), popped.end(), kept_cell) != popped.end();
  FluidTest::Expect(kept, kTestName, "cells of resident sections stay queued");
  Check(!stale, "retiring a section removes its cells from the fluid queue");

#ifdef CUBATARIUM_FLUID_TERRAIN_ADMISSION
  // Re-enqueuing the same coordinates before the first pop must not revive
  // stale FIFO entries at the front of the queue.
  budgets.FluidBlocksPerTickMax = 1;
  budgets.LiquidQueueHardLimit = 2;
  budgets.LiquidQueueSoftLimit = 2;
  queue.SetBudgets(budgets);
  queue.Enqueue(retired_cell);
  queue.Enqueue(kept_cell);
  const auto retry = retired_cell + glm::ivec3(0, 0, 1);
  FluidTest::Expect(!queue.Enqueue(retry), kTestName, "full queue defers another retired cell");
  FluidTest::Expect(queue.RemoveSection({0, 1, 0}) == 2, kTestName,
                    "both queued work and deferred retries are retired");
  queue.Enqueue(retired_cell);
  FluidTest::Expect(queue.PopBudgeted() == std::vector<glm::ivec3>{kept_cell}, kTestName,
                    "a new incarnation cannot jump ahead in the queue");
  FluidTest::Expect(queue.PopBudgeted() == std::vector<glm::ivec3>{retired_cell} &&
                        queue.PopBudgeted().empty(), kTestName,
                    "the replacement runs exactly once and has no stale retry");
#endif
}
} // namespace

int main(int argc, char **argv)
{
  Hypothesis = argc > 1 && std::strcmp(argv[1], "--hypothesis") == 0;
  TestKnownAirSectionReceivesFluid();
  TestKnownAirOfUnadmittedColumnStaysEmpty();
  TestStrayChunkOfUnloadedColumnRefusesFluid();
  TestRetiredSectionLeavesFluidQueue();
  std::cout << kTestName << (Hypothesis ? ": hypothesis confirmed" : ": PASS") << std::endl;
  return 0;
}
