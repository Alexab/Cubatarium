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

bool TryEnqueueCell(UWorld &world, glm::ivec3 pos)
{
  if (!world.GetPhysicsFeatureFlags().EnableFluids)
    return false;
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const auto &terrain = world.GetBlockWorld();
  const UBlockDefinitionStorage *definitions = registry.GetDefinitions();
  const BlockId id = terrain.GetBlock(pos);
  if (!definitions || SuppressOceanSeed(world, *definitions, pos, id) ||
      !UFluidSpreadSystem::HasSpreadTarget(terrain, *definitions, pos,
                                          world.GetProceduralSettings().MinHeight))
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

void ScanChunkFluidFrontier(UWorld &world, glm::ivec3 chunk_coord,
                            int max_enqueue)
{
  const auto &flags = world.GetPhysicsFeatureFlags();
  const auto profile = world.GetPhysicsProfile();
  const bool scan_flow = flags.EnableFluids && profile != PhysicsProfile::Primitive;
  const bool scan_reactions = profile == PhysicsProfile::Advanced ||
      (profile == PhysicsProfile::Standard && flags.EnableMaterialRules);
  if (max_enqueue <= 0 || (!scan_flow && !scan_reactions))
    return;

  const auto &terrain = world.GetBlockWorld();
  const auto &chunks = terrain.GetChunkManager();
  const auto &registry = world.GetBlockRegistry();
  const auto *definitions = registry.GetDefinitions();
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  if (!definitions || !catalog)
    return;

  int enqueued = 0;
  const auto scan = [&](glm::ivec3 section, glm::ivec3 begin, glm::ivec3 end)
  {
    const auto *chunk = chunks.GetChunk(section);
    if (enqueued >= max_enqueue || !chunk || chunk->IsAirOnly())
      return;
    const auto y_bounds = terrain.GetVerticalProfile().SliceBounds(section.y, CHUNK_SIZE);
    if (!y_bounds)
      return;
    const auto origin = section * CHUNK_SIZE;
    begin.y = std::max(begin.y, y_bounds->first - origin.y);
    end.y = std::min(end.y, y_bounds->second - origin.y + 1);
    const auto &blocks = chunk->GetData();
    for (int z = begin.z; z < end.z; ++z)
      for (int y = end.y - 1; y >= begin.y; --y)
        for (int x = begin.x; x < end.x; ++x)
        {
          if (enqueued >= max_enqueue)
            return;
          const glm::ivec3 local(x, y, z);
          const BlockId id = blocks[UChunk::LocalIndex(local)];
          if (id == BLOCK_AIR)
            continue;
          const auto found = catalog->ById.find(id);
          if (found == catalog->ById.end())
            continue;
          const auto &def = found->second;
          const auto pos = origin + local;
          if (def.Physics.IsLiquid)
          {
            if (scan_reactions && UMaterialReactionRules::HasLiquidContact(terrain, registry, pos))
            {
              world.PublishBlockPhysicsEvent(pos);
              ++enqueued;
            }
            if (scan_flow && !SuppressOceanSeed(world, *definitions, pos, id))
              enqueued += EnqueueLocalFrontier(world, pos, max_enqueue - enqueued);
          }
          else if (scan_flow && (def.Physics.Floodable ||
                   IsFluidPermeableFromDefinition(id, &def, false)))
            enqueued += TryEnqueueCell(world, pos) ? 1 : 0;
        }
  };

  // An arriving section can expose a resident liquid on any face. Use the
  // facing layer of each neighbor before scanning the arriving volume itself.
  for (const auto offset : kNeighbors)
  {
    glm::ivec3 begin(0), end(CHUNK_SIZE);
    for (int axis = 0; axis < 3; ++axis)
      if (offset[axis] < 0)
        begin[axis] = CHUNK_SIZE - 1;
      else if (offset[axis] > 0)
        end[axis] = 1;
    scan(chunk_coord + offset, begin, end);
  }
  scan(chunk_coord, glm::ivec3(0), glm::ivec3(CHUNK_SIZE));
}

} // namespace cutum
