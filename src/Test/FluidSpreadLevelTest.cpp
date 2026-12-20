#include "Blocks/BlockDefinitionStorage.h"
#include "World/Core/BlockWorld.h"
#include "World/Physics/FluidSpreadSystem.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <unordered_map>

static void Expect(bool cond, const char *message)
{
  if (!cond)
  {
    std::cerr << "fluid_spread_level_test: " << message << std::endl;
    std::exit(1);
  }
}

static std::shared_ptr<cutum::UBlockDefinitionStorage> MakeDefinitions()
{
  auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();
  constexpr cutum::BlockId kStone = 8;
  constexpr cutum::BlockId kWater = 9;
  constexpr cutum::BlockId kLava = 11;
  cutum::BlockDefinition stone;
  stone.Name = "stone";
  stone.Physics = cutum::BlockPhysicsProfile::Solid();
  cutum::BlockDefinition water;
  water.Name = "water";
  water.Physics.IsLiquid = true;
  water.Physics.Floodable = true;
  water.Physics.FluidSpreadPeriodTicks = 5;
  water.Physics.FluidMaxLevel = 7;
  cutum::BlockDefinition lava;
  lava.Name = "lava";
  lava.Physics.IsLiquid = true;
  lava.Physics.Floodable = true;
  lava.Physics.FluidSpreadPeriodTicks = 30;
  lava.Physics.FluidMaxLevel = 3;
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  by_id[kStone] = stone;
  by_id[kWater] = water;
  by_id[kLava] = lava;
  std::unordered_map<std::string, cutum::BlockId> name_to_id;
  name_to_id["stone"] = kStone;
  name_to_id["water"] = kWater;
  name_to_id["lava"] = kLava;
  definitions->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return definitions;
}

static void RunTicks(cutum::UBlockWorld &world,
                     const cutum::UBlockDefinitionStorage &definitions,
                     cutum::UFluidSpreadSystem &fluid, uint64_t ticks,
                     int min_world_y = 0)
{
  for (uint64_t tick = 0; tick < ticks; ++tick)
  {
    world.ForEachBlock([&](glm::ivec3 pos, cutum::BlockId id)
                       {
                         (void)id;
                         fluid.TickBlock(world, definitions, tick, pos, -1,
                                         min_world_y);
                       });
  }
}

static void CheckColumnSchedule(const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  UFluidSpreadSystem fluid;
  fluid.ShadowMode = false;
  const glm::ivec3 focus(0);
  const glm::ivec3 a(-3 * CHUNK_SIZE, 10, 0);
  const glm::ivec3 b(-2 * CHUNK_SIZE - 1, 44, CHUNK_SIZE - 1);
  const glm::ivec3 near(-2 * CHUNK_SIZE, 180, 0);
  const auto column = FluidSpreadPhase::Column;
  Expect(fluid.PhaseForSource(a, focus, 2) == column &&
             fluid.PhaseForSource(b, focus, 2) == column,
         "negative source column uses floor division");
  Expect(fluid.PhaseForSource(near, focus, 1) == FluidSpreadPhase::Cell &&
             fluid.PhaseForSource(a, focus, 3) == FluidSpreadPhase::Cell &&
             fluid.PhaseForSource(a, {-1, 0, 0}, 2) == FluidSpreadPhase::Cell,
         "near columns keep cell cadence at every height and after movement");
  for (const int period : {1, 5, 30})
  {
    int due = 0;
    for (int tick = 0; tick < period; ++tick)
    {
      const bool ready = fluid.ShouldProcessFluidTick(tick, a, period, column);
      Expect(ready == fluid.ShouldProcessFluidTick(tick, b, period, column),
             "distant column uses one phase");
      due += ready;
    }
    Expect(due == 1, "one turn per viscosity period");
  }
  for (uint64_t tick = 0; tick < 5; ++tick)
  {
    UBlockWorld world;
    world.SetBlock(a, 9);
    world.SetFluidState(a, FluidCellState::Source());
    const bool ready = fluid.ShouldProcessFluidTick(tick, a, 5, column);
    const bool admit = fluid.ShouldProcessFluidTick(tick, a, 5);
    Expect(fluid.HasSpreadTargetForTick(world, definitions, a, tick, 0) == admit,
           "speculative wakes retain their individual cell phase");
    if (ready)
      Expect(!admit, "this source distinguishes admission from execution");
    const auto stats = fluid.TickBlock(world, definitions, tick, a, -1, 0, column);
    Expect(stats.NeedsReschedule == !ready && stats.Changes.empty() == !ready &&
               (world.GetBlock(a - glm::ivec3(0, 1, 0)) == 9) == ready,
           "defer the mutation itself and keep the source queued");
  }
}

int main()
{
  const auto definitions = MakeDefinitions();
  CheckColumnSchedule(*definitions);
  cutum::UBlockWorld world;
  cutum::UFluidSpreadSystem fluid;
  fluid.ShadowMode = false;

  constexpr cutum::BlockId kStone = 8;
  constexpr cutum::BlockId kWater = 9;
  for (int x = 0; x <= 3; ++x)
  {
    for (int z = 0; z <= 3; ++z)
    {
      world.SetBlock(glm::ivec3(x, 9, z), kStone);
    }
  }
  world.SetBlock(glm::ivec3(1, 10, 1), kWater);
  world.SetFluidState(glm::ivec3(1, 10, 1), cutum::FluidCellState::Source());
  RunTicks(world, *definitions, fluid, 200);

  const cutum::FluidCellState source =
      world.GetFluidState(glm::ivec3(1, 10, 1));
  Expect(source.IsSource(), "water source stable after spread ticks");

  cutum::UBlockWorld negative_world;
  negative_world.GetChunkManager().EnsureChunk(glm::ivec3(0, -1, 0));
  negative_world.SetBlock(glm::ivec3(0, 0, 0), kWater);
  negative_world.SetFluidState(glm::ivec3(0, 0, 0),
                               cutum::FluidCellState::Source());
  Expect(fluid.HasSpreadTarget(negative_world, *definitions,
                               glm::ivec3(0, 0, 0)),
         "default fluid target lookup uses the world profile floor");
  bool has_spread_tick = false;
  for (uint64_t tick = 0; tick < 100; ++tick)
  {
    has_spread_tick = has_spread_tick ||
                      fluid.HasSpreadTargetForTick(
                          negative_world, *definitions, glm::ivec3(0, 0, 0),
                          tick);
    fluid.TickBlock(negative_world, *definitions, tick,
                    glm::ivec3(0, 0, 0));
  }
  Expect(has_spread_tick,
         "default fluid tick lookup uses the world profile floor");
  Expect(negative_world.GetBlock(glm::ivec3(0, -1, 0)) == kWater,
         "water flows across Y=0 into the negative world range");

  std::cout << "fluid_spread_level_test: OK" << std::endl;
  return 0;
}
