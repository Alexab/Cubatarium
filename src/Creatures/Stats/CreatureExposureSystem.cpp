#include "Creatures/Stats/CreatureExposureSystem.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Stats/CreatureExposure.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Game/WorldGameMode.h"
#include "World/Core/World.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"
#include <vector>

namespace cutum
{

void CreatureExposureSystem::Tick(UWorld &world, float dt)
{
  constexpr float kIntervalSec = 1.f;
  std::vector<CreatureId> dead;
  const WorldGameMode mode = world.GetGameMode();
  world.ForEachCreature(
      [&](UCreature &creature)
      {
        const float elapsed = creature.TakeExposureTime(dt, kIntervalSec);
        if (elapsed <= 0.f)
        {
          return;
        }
        const glm::vec3 center = creature.GetCollisionVolume().center;
        if (!world.GetBlockWorld().GetChunkManager().HasChunk(
                UChunkManager::WorldToChunk(WorldPosToBlock(center))))
        {
          return;
        }

        // Player contact hazards in Survival: lava, fire, and wall suffocation.
        if (creature.IsPlayerCharacter() || creature.IsPossessed() ||
            creature.NeedsNeedsTick())
        {
          if (mode != WorldGameMode::Survival || world.IsPlayerDead())
          {
            return;
          }
          const CreatureSurroundings at = world.SampleSurroundings(
              creature.GetBodyOrigin(), creature.GetCollisionSize());
          if (at.inLava)
          {
            CreatureVitalsSystem::ApplyDamage(world, creature, 12.f * elapsed,
                                              mode, "lava");
            return;
          }
          const glm::ivec3 feetBlock = WorldPosToBlock(creature.GetBodyOrigin() +
                                                       glm::vec3(0, 0.2f, 0));
          const glm::ivec3 eyeBlock = WorldPosToBlock(creature.GetEyePosition());
          const auto &reg = world.GetBlockRegistry();
          const std::string feetName =
              reg.GetTypeNameById(world.GetBlockWorld().GetBlock(feetBlock));
          const std::string eyeName =
              reg.GetTypeNameById(world.GetBlockWorld().GetBlock(eyeBlock));
          if (feetName == "fire" || eyeName == "fire")
          {
            CreatureVitalsSystem::ApplyDamage(world, creature, 4.f * elapsed,
                                              mode, "fire");
            return;
          }
          const BlockId eyeId = world.GetBlockWorld().GetBlock(eyeBlock);
          if (eyeId != BLOCK_AIR && reg.BlocksMovement(eyeId) &&
              !reg.IsLiquid(eyeId) && !reg.IsTransparent(eyeId))
          {
            CreatureVitalsSystem::ApplyDamage(
                world, creature, 5.f * elapsed, mode, "suffocate");
          }
          return;
        }

        const CreatureDefinition *def =
            world.GetCreatureDefinition(creature.GetTypeId());
        if (!def)
        {
          return;
        }
        CreatureVitals &vitals = creature.GetVitals();
        const CreatureSurroundings at = world.SampleSurroundings(
            creature.GetBodyOrigin(), creature.GetCollisionSize());
        const CreatureExposure::Result step = CreatureExposure::Step(
            def->habitat, def->ecology, at, vitals.breath, vitals.maxBreath,
            vitals.maxHealth, elapsed);
        vitals.breath = step.breath;
        if (step.damage > 0.f &&
            CreatureVitalsSystem::ApplyDamage(world, creature, step.damage,
                                              mode, "exposure"))
        {
          dead.push_back(creature.GetId());
        }
      });
  for (const CreatureId id : dead)
  {
    if (UCreature *victim = world.GetCreature(id))
    {
      world.NoteCreatureKilled(0, *victim);
    }
    world.RemoveCreature(id);
  }
}

} // namespace cutum
