#include <array>

#include "World/Physics/FluidReflowScan.h"

#include "Blocks/BlockDefinition.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Chunks/Chunk.h"
#include "World/Core/World.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidPermeabilityUtil.h"
#include "World/Physics/FluidSpreadSystem.h"
#include "World/Physics/MaterialReactionRules.h"

namespace cutum
{

namespace
{

constexpr std::array<glm::ivec3, 6> kNeighbors = {
    glm::ivec3(0, 1, 0),  glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
    glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1),  glm::ivec3(0, -1, 0)};

bool SuppressOceanSeed(const UWorld &world, const UBlockDefinitionStorage &defs,
                       glm::ivec3 pos, BlockId id)
{
  const auto &settings = world.GetProceduralSettings();
  if (!settings.FillWater || pos.y > settings.SeaLevel)
    return false;
  const auto *def = defs.GetById(id);
  // Calm sea sources and low-level liquids below the sea use the seal path.
  return def && def->Physics.IsLiquid &&
         (def->Physics.FluidMaxLevel < 7 || world.GetBlockWorld().GetFluidState(pos).IsSource());
}

bool CanSeedFluidCell(const UWorld &world, glm::ivec3 pos)
{
  if (!world.GetPhysicsFeatureFlags().EnableFluids)
    return false;
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const auto &terrain = world.GetBlockWorld();
  const UBlockDefinitionStorage *definitions = registry.GetDefinitions();
  const BlockId id = terrain.GetBlock(pos);
  return definitions && !SuppressOceanSeed(world, *definitions, pos, id) &&
         UFluidSpreadSystem::HasSpreadTarget(terrain, *definitions, pos,
                                             world.GetProceduralSettings().MinHeight);
}

bool TryEnqueueCell(UWorld &world, glm::ivec3 pos)
{
  if (!CanSeedFluidCell(world, pos))
    return false;

  // Let the transform tick reschedule a liquid cell that is off-phase.
  world.ForceEnqueueFluidAt(pos);
  return true;
}

int EnqueueLocalFrontier(UWorld &world, glm::ivec3 pos, int budget)
{
  if (budget <= 0)
    return 0;
  int enqueued = TryEnqueueCell(world, pos) ? 1 : 0;
  // Horizontal flow is computed by the receiving cell, even when the liquid
  // source is already stable. Check both sides of that frontier.
  for (const auto offset : kNeighbors)
  {
    if (enqueued == budget)
      break;
    enqueued += TryEnqueueCell(world, pos + offset) ? 1 : 0;
  }
  return enqueued;
}

} // namespace

void EnqueueFluidFrontierAt(UWorld &world, glm::ivec3 block_pos)
{
  EnqueueLocalFrontier(world, block_pos, 1 + static_cast<int>(kNeighbors.size()));
}

bool ScanChunkFluidFrontier(UWorld &world, glm::ivec3 chunk_coord,
                            FluidFrontierCursor &cursor, FluidFrontierBudget budget)
{
  const auto &flags = world.GetPhysicsFeatureFlags();
  const auto profile = world.GetPhysicsProfile();
  const bool scan_flow = flags.EnableFluids && profile != PhysicsProfile::Primitive;
  const bool scan_reactions = profile == PhysicsProfile::Advanced ||
      (profile == PhysicsProfile::Standard && flags.EnableMaterialRules);
  if (!scan_flow && !scan_reactions)
    return true;
  if (budget.Events <= 0)
    return false;

  const auto &terrain = world.GetBlockWorld();
  const auto &chunks = terrain.GetChunkManager();
  const auto &registry = world.GetBlockRegistry();
  const auto *definitions = registry.GetDefinitions();
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  if (!definitions || !catalog)
    return true;

  // Layout is fixed across resumes, even when clipping a partially valid Y band.
  const auto scan = [&](glm::ivec3 section, glm::ivec3 begin, glm::ivec3 end,
                         int first_cell)
  {
    const auto dims = end - begin;
    const int stop_cell = first_cell + dims.x * dims.y * dims.z;
    if (cursor.Cell >= stop_cell)
      return true;
    const auto *chunk = chunks.GetChunk(section);
    const auto &height = terrain.GetVerticalProfile();
    if (!chunk || chunk->IsAirOnly() || !height.SliceBounds(section.y, CHUNK_SIZE))
    {
      cursor = {stop_cell, 0};
      return true;
    }
    const auto origin = section * CHUNK_SIZE;
    const auto &blocks = chunk->GetData();
    for (; cursor.Cell < stop_cell; ++cursor.Cell, cursor.Action = 0)
    {
      const int index = cursor.Cell - first_cell;
      const glm::ivec3 local(begin.x + index % dims.x,
                             end.y - 1 - (index / dims.x) % dims.y,
                             begin.z + index / (dims.x * dims.y));
      const auto pos = origin + local;
      if (!height.ContainsY(pos.y))
        continue;
      const BlockId id = blocks[UChunk::LocalIndex(local)];
      if (id == BLOCK_AIR)
        continue;
      const auto found = catalog->ById.find(id);
      if (found == catalog->ById.end())
        continue;
      const auto &def = found->second;
      const bool liquid = def.Physics.IsLiquid;

      if (cursor.Action == 0)
      {
        if (liquid && scan_reactions && UMaterialReactionRules::HasLiquidContact(terrain, registry, pos))
        {
          if (budget.Events == 0 || budget.MaterialSlots == 0)
            return false;
          world.PublishBlockPhysicsEvent(pos);
          --budget.Events;
          --budget.MaterialSlots;
        }
        ++cursor.Action;
      }

      if (!scan_flow)
        continue;
      if (liquid ? SuppressOceanSeed(world, *definitions, pos, id)
                 : !(def.Physics.Floodable || IsFluidPermeableFromDefinition(id, &def, false)))
        continue;
      const int last_action = liquid ? 1 + static_cast<int>(kNeighbors.size()) : 1;
      for (; cursor.Action <= last_action; ++cursor.Action)
      {
        // Action 1 is the source cell, followed by its six neighbors.
        const auto target = cursor.Action == 1 ? pos : pos + kNeighbors[cursor.Action - 2];
        if (!CanSeedFluidCell(world, target))
          continue;
        if (budget.Events == 0 || budget.FluidSlots == 0)
          return false;
        world.ForceEnqueueFluidAt(target);
        --budget.Events;
        --budget.FluidSlots;
      }
    }
    return true;
  };

  // An arriving section can expose a resident liquid on any face. Use the
  // facing layer of each neighbor before scanning the arriving volume itself.
  int first_cell = 0;
  for (const auto offset : kNeighbors)
  {
    glm::ivec3 begin(0), end(CHUNK_SIZE);
    for (int axis = 0; axis < 3; ++axis)
      if (offset[axis] < 0)
        begin[axis] = CHUNK_SIZE - 1;
      else if (offset[axis] > 0)
        end[axis] = 1;
    if (!scan(chunk_coord + offset, begin, end, first_cell))
      return false;
    first_cell += CHUNK_SIZE * CHUNK_SIZE;
  }
  return scan(chunk_coord, glm::ivec3(0), glm::ivec3(CHUNK_SIZE), first_cell);
}

} // namespace cutum
