#ifndef CREATURESPAWNSOURCE_H
#define CREATURESPAWNSOURCE_H

#include <cstdint>
#include <string>

namespace cutum
{

/// Who requested creation. LegacySave identifies entities written before
/// source tracking existed (a stray "persistence" string from dead old code
/// also reads back as LegacySave).
enum class CreatureSpawnSource : uint8_t
{
  CreativeManual,
  NaturalPopulation,
  DebugCommand,
  Qa,
  LegacySave,
  /// Tamed, fed by hand or born to such parents: stays when the player leaves
  /// and takes no room from wild animals.
  Kept,
  /// Resident NPC belonging to a registered settlement/POI (managed by
  /// UWorldPoiRegistry & Chunk-Dormant offload, never consumes wildlife cap).
  Settlement,
  /// Dynamic traveling encounter NPC (wandering trader, hunter, bandit patrol).
  Encounter,
};

inline bool IsBotManagedSpawnSource(CreatureSpawnSource source)
{
  return source == CreatureSpawnSource::Settlement ||
         source == CreatureSpawnSource::Encounter;
}

inline bool CountsTowardNaturalPopulationLimit(CreatureSpawnSource source)
{
  // Saves written before source tracking cannot distinguish natural animals
  // from other entities. Count them conservatively so upgrading an old world
  // cannot silently overfill the natural-population budget.
  return source == CreatureSpawnSource::NaturalPopulation ||
         source == CreatureSpawnSource::LegacySave;
}

inline const char *CreatureSpawnSourceToString(CreatureSpawnSource source)
{
  switch (source)
  {
  case CreatureSpawnSource::CreativeManual:
    return "creative_manual";
  case CreatureSpawnSource::NaturalPopulation:
    return "natural_population";
  case CreatureSpawnSource::DebugCommand:
    return "debug_command";
  case CreatureSpawnSource::Qa:
    return "qa";
  case CreatureSpawnSource::Kept:
    return "kept";
  case CreatureSpawnSource::Settlement:
    return "settlement";
  case CreatureSpawnSource::Encounter:
    return "encounter";
  case CreatureSpawnSource::LegacySave:
  default:
    return "legacy_save";
  }
}

inline CreatureSpawnSource
CreatureSpawnSourceFromString(const std::string &source)
{
  if (source == "creative_manual")
  {
    return CreatureSpawnSource::CreativeManual;
  }
  if (source == "natural_population" || source == "survival_natural")
  {
    return CreatureSpawnSource::NaturalPopulation;
  }
  if (source == "debug_command")
  {
    return CreatureSpawnSource::DebugCommand;
  }
  if (source == "kept")
  {
    return CreatureSpawnSource::Kept;
  }
  if (source == "settlement")
  {
    return CreatureSpawnSource::Settlement;
  }
  if (source == "encounter")
  {
    return CreatureSpawnSource::Encounter;
  }
  if (source == "qa")
  {
    return CreatureSpawnSource::Qa;
  }
  return CreatureSpawnSource::LegacySave;
}

} // namespace cutum

#endif
