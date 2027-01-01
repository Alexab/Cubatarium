#ifndef CREATURE_POPULATION_RULES_H
#define CREATURE_POPULATION_RULES_H

#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Game/ModePolicy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <string>
#include <vector>

namespace cutum
{

/// Kinds of wildlife that do not take each other's room.
enum class PopulationClass : uint8_t
{
  Land,
  Water,
  Air,
  Predator,
  Monster
};
inline constexpr std::size_t kPopulationClasses = 5;

inline PopulationClass PopulationClassOf(const std::vector<std::string> &tags,
                                         CreatureHabitat habitat)
{
  if (HasCreatureTag(tags, "hostile"))
  {
    return PopulationClass::Monster;
  }
  if (HasCreatureTag(tags, "predator"))
  {
    return PopulationClass::Predator;
  }
  switch (habitat)
  {
  case CreatureHabitat::Aquatic:
  case CreatureHabitat::Amphibious:
    return PopulationClass::Water;
  case CreatureHabitat::Aerial:
    return PopulationClass::Air;
  default:
    return PopulationClass::Land;
  }
}

struct CreaturePopulationCounts
{
  std::size_t naturalWorld{0};
  /// Around the player and everywhere, by class.
  std::array<std::size_t, kPopulationClasses> local{};
  std::array<std::size_t, kPopulationClasses> world{};

  std::size_t &Local(PopulationClass kind)
  {
    return local[static_cast<std::size_t>(kind)];
  }
  std::size_t Local(PopulationClass kind) const
  {
    return local[static_cast<std::size_t>(kind)];
  }
  std::size_t &World(PopulationClass kind)
  {
    return world[static_cast<std::size_t>(kind)];
  }
  std::size_t World(PopulationClass kind) const
  {
    return world[static_cast<std::size_t>(kind)];
  }
  std::size_t LocalAnimals() const
  {
    return std::accumulate(local.begin(), local.end(), std::size_t{0}) -
           Local(PopulationClass::Monster);
  }
};

struct CreaturePopulationRules
{
  static constexpr std::size_t NaturalWorldLimit = 64;
  /// Separate active-bot quota (Settlement + Encounter + scenario NPCs) so
  /// wildlife and scenario bots never starve each other.
  static constexpr std::size_t ActiveBotWorldLimit = 64;
  /// Raised hard cap covering wildlife + active bots + kept pets + players.
  static constexpr std::size_t AbsoluteCreatureLimit = 256;
  /// Room around the player: Land, Water, Air, Predator. Monsters have their
  /// own below: animals that filled the surroundings by day used to leave no
  /// place for them at night, and fish none for birds.
  static constexpr std::array<std::size_t, 4> AnimalLocalLimits = {12, 10, 8, 3};
  /// Their shares of the whole world, PassiveWorldLimit together: insects and
  /// birds that had flown off used to fill it and leave no room for a herd.
  static constexpr std::array<std::size_t, 4> AnimalWorldLimits = {20, 14, 12, 6};
  /// One room for all animals, while the ecology is switched off.
  static constexpr std::size_t SharedLocalLimit = 12;
  static constexpr float LocalRadiusBlocks = 40.f;
  static constexpr std::size_t HostileWorldLimitBase = 12;
  static constexpr std::size_t HostileLocalLimitBase = 4;
  static constexpr std::size_t PassiveWorldLimit =
      NaturalWorldLimit - HostileWorldLimitBase;

  static void Accumulate(CreaturePopulationCounts &counts,
                         CreatureSpawnSource source, PopulationClass kind,
                         bool local)
  {
    // A pen of hand-placed animals (or a monster collection) is the player's
    // business and takes no room from the wild population.
    if (!CountsTowardNaturalPopulationLimit(source))
    {
      return;
    }
    ++counts.naturalWorld;
    ++counts.World(kind);
    if (local)
    {
      ++counts.Local(kind);
    }
  }

  static bool CanAddNaturalCreature(const CreaturePopulationCounts &counts,
                                    PopulationClass kind,
                                    WorldDifficulty difficulty,
                                    WorldGameMode mode =
                                        WorldGameMode::Survival,
                                    bool separateRooms = true)
  {
    if (counts.naturalWorld >= NaturalWorldLimit)
    {
      return false;
    }
    if (kind != PopulationClass::Monster)
    {
      const bool room =
          separateRooms
              ? counts.Local(kind) <
                        AnimalLocalLimits[static_cast<std::size_t>(kind)] &&
                    counts.World(kind) <
                        AnimalWorldLimits[static_cast<std::size_t>(kind)]
              : counts.LocalAnimals() < SharedLocalLimit;
      return room &&
             counts.naturalWorld < PassiveWorldLimit + counts.World(PopulationClass::Monster);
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
    return counts.Local(PopulationClass::Monster) < localLimit &&
           counts.World(PopulationClass::Monster) < worldLimit;
  }
};

} // namespace cutum

#endif
