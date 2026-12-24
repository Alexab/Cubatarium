#include "Creatures/Stats/CreatureExposureSystem.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Stats/CreatureExposure.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include <vector>

namespace cutum
{

void CreatureExposureSystem::Tick(UWorld &world, float dt)
{
  constexpr float kIntervalSec = 1.f;
  std::vector<CreatureId> dead;
  world.ForEachCreature(
      [&](UCreature &creature)
      {
        if (creature.IsPlayerCharacter() || creature.IsPossessed() ||
            creature.NeedsNeedsTick())
        {
          return;
        }
        const float elapsed = creature.TakeExposureTime(dt, kIntervalSec);
        if (elapsed <= 0.f)
        {
          return;
        }
        const CreatureDefinition *def =
            world.GetCreatureDefinition(creature.GetTypeId());
        const glm::vec3 center = creature.GetCollisionVolume().center;
        // Terrain that is not loaded reads as dry air: a fish there is only
        // waiting for its chunk.
        if (!def || !world.GetBlockWorld().GetChunkManager().HasChunk(
                        UChunkManager::WorldToChunk(WorldPosToBlock(center))))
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
        // Armor does not help against water; ApplyDamage takes its share off.
        if (step.damage > 0.f &&
            CreatureVitalsSystem::ApplyDamage(
                world, creature, step.damage + vitals.armor * 0.5f,
                world.GetGameMode(), "exposure"))
        {
          dead.push_back(creature.GetId());
        }
      });
  for (const CreatureId id : dead)
  {
    world.RemoveCreature(id);
  }
}

} // namespace cutum
