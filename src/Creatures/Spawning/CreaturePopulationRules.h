#ifndef CREATURE_POPULATION_RULES_H
#define CREATURE_POPULATION_RULES_H

#include "Game/ModePolicy.h"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace cutum
{

struct CreaturePopulationCounts
{
  std::size_t naturalWorld{0};
  std::size_t local{0};
  std::size_t hostileWorld{0};
  std::size_t hostileLocal{0};
};

struct CreaturePopulationRules
{
  static constexpr std::size_t NaturalWorldLimit = 64;
  /// Passives and hostiles have separate room: animals that filled the
  /// surroundings by day used to leave no place for hostiles at night.
  static constexpr std::size_t PassiveLocalLimit = 12;
  static constexpr float LocalRadiusBlocks = 40.f;
  static constexpr std::size_t HostileWorldLimitBase = 12;
  static constexpr std::size_t HostileLocalLimitBase = 4;
  static constexpr std::size_t PassiveWorldLimit =
      NaturalWorldLimit - HostileWorldLimitBase;

  static void Accumulate(CreaturePopulationCounts &counts,
                         CreatureSpawnSource source, bool hostile, bool local)
  {
    // A pen of hand-placed animals (or a monster collection) is the player's
    // business and takes no room from the wild population.
    if (!CountsTowardNaturalPopulationLimit(source))
    {
      return;
    }
    ++counts.naturalWorld;
    if (hostile)
    {
      ++counts.hostileWorld;
    }
    if (local)
    {
      ++counts.local;
      if (hostile)
      {
        ++counts.hostileLocal;
      }
    }
  }

  static bool CanAddNaturalCreature(const CreaturePopulationCounts &counts,
                                    bool hostile,
                                    WorldDifficulty difficulty,
                                    WorldGameMode mode =
                                        WorldGameMode::Survival)
  {
    if (counts.naturalWorld >= NaturalWorldLimit)
    {
      return false;
    }
    if (!hostile)
    {
      return counts.local < PassiveLocalLimit + counts.hostileLocal &&
             counts.naturalWorld < PassiveWorldLimit + counts.hostileWorld;
    }
    if (!ModePolicy::AllowsHostileSpawning(mode, difficulty))
    {
      return false;
    }
    const WorldDifficultyProfile profile = WorldDifficultyProfileFor(difficulty);
    const std::size_t localLimit = static_cast<std::size_t>(std::max(
        1.f, std::floor(HostileLocalLimitBase *
                        profile.HostileSpawnPressureMultiplier)));
    const std::size_t worldLimit = static_cast<std::size_t>(std::max(
        1.f, std::floor(HostileWorldLimitBase *
                        profile.HostileSpawnPressureMultiplier)));
    return counts.hostileLocal < localLimit &&
           counts.hostileWorld < worldLimit;
  }
};

} // namespace cutum

#endif
