#ifndef MODE_POLICY_H
#define MODE_POLICY_H

#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"

namespace cutum
{

enum class CommandPermission : uint8_t
{
  General = 0,          // Allowed in both Survival and Creative
  CreativeOrCheats = 1, // Creative mode, or Survival when world allow_cheats == true
  Debug = 2,            // Debug / developer commands (ui.debug_tools or Creative)
};

/// Single gate table for dig / combat / vitals / wear / aggro / economy / UI.
struct ModePolicy
{
  static bool AllowsCommand(WorldGameMode mode, bool allowCheats,
                            bool debugTools, CommandPermission perm)
  {
    switch (perm)
    {
    case CommandPermission::General:
      return true;
    case CommandPermission::CreativeOrCheats:
      return mode == WorldGameMode::Creative || allowCheats;
    case CommandPermission::Debug:
      return debugTools || mode == WorldGameMode::Creative;
    }
    return false;
  }

  static bool AllowsNeedsTick(WorldGameMode mode)
  {
    return mode == WorldGameMode::Survival;
  }

  static bool AllowsCombatDamage(WorldGameMode mode)
  {
    // Runtime issue 4: creative players must be able to hit creatures
    // (Minecraft parity). Creative immortality is enforced per-target in
    // CreatureVitalsSystem::ApplyDamage, not by this gate.
    return mode == WorldGameMode::Survival || mode == WorldGameMode::Creative;
  }

  static bool AllowsDigProgress(WorldGameMode mode, float hardness)
  {
    if (mode == WorldGameMode::Creative)
    {
      return true;
    }
    return hardness > 0.f;
  }

  static bool IsCreativeInstantDig(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }

  static bool AllowsToolWear(WorldGameMode mode, WorldDifficulty difficulty)
  {
    if (mode == WorldGameMode::Creative)
    {
      return false;
    }
    if (difficulty == WorldDifficulty::Peaceful)
    {
      return false;
    }
    return true;
  }

  static bool AllowsHostileAggro(WorldGameMode mode, WorldDifficulty difficulty)
  {
    if (mode != WorldGameMode::Survival)
    {
      return false;
    }
    return difficulty != WorldDifficulty::Peaceful;
  }

  static bool AllowsHostileSpawning(WorldGameMode mode,
                                    WorldDifficulty difficulty)
  {
    const bool knownMode =
        mode == WorldGameMode::Creative || mode == WorldGameMode::Survival;
    return knownMode && difficulty != WorldDifficulty::Peaceful;
  }

  static float HostileDamageMultiplier(WorldDifficulty difficulty)
  {
    return WorldDifficultyProfileFor(difficulty).HostileDamageMultiplier;
  }

  static bool AllowsCreatureSpawn(WorldGameMode mode,
                                  CreatureSpawnSource source)
  {
    switch (source)
    {
    case CreatureSpawnSource::CreativeManual:
    case CreatureSpawnSource::DebugCommand:
      return mode == WorldGameMode::Creative;
    case CreatureSpawnSource::NaturalPopulation:
    case CreatureSpawnSource::Kept:
    case CreatureSpawnSource::Settlement:
    case CreatureSpawnSource::Encounter:
      return mode == WorldGameMode::Creative || mode == WorldGameMode::Survival;
    case CreatureSpawnSource::Qa:
      return AllowsQaSpawner(mode);
    case CreatureSpawnSource::LegacySave:
    default:
      return false;
    }
  }

  static bool AllowsDifficultyCommand(WorldDifficulty current,
                                      WorldDifficulty requested)
  {
    if (current == requested)
    {
      return true;
    }
    return current != WorldDifficulty::Hardcore &&
           requested != WorldDifficulty::Hardcore;
  }

  static bool AllowsPlayerRespawn(WorldDifficulty difficulty)
  {
    return difficulty != WorldDifficulty::Hardcore;
  }

  static bool AllowsStatusDot(WorldGameMode mode)
  {
    return mode == WorldGameMode::Survival;
  }

  static bool AllowsFlight(WorldGameMode mode, CreatureHabitat habitat)
  {
    if (mode == WorldGameMode::Creative)
    {
      return true;
    }
    return habitat == CreatureHabitat::Aerial;
  }

  static bool AllowsCreativePalette(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }

  static bool AllowsInstantDelete(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }

  static bool AllowsFreePlacement(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }

  static bool ConsumesResourcesOnPlace(WorldGameMode mode)
  {
    return mode == WorldGameMode::Survival;
  }

  /// F8 weather and G world generation: creative, or survival with the
  /// `ui.debug_tools` developer switch.
  static bool AllowsWorldDebugKeys(WorldGameMode mode, bool debugTools)
  {
    return mode == WorldGameMode::Creative || debugTools;
  }

  static bool DropsBlocksOnBreak(WorldGameMode mode)
  {
    return mode == WorldGameMode::Survival;
  }

  static bool DropsFromCreatureDeath(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative || mode == WorldGameMode::Survival;
  }
  static bool AllowsWorldPickup(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative || mode == WorldGameMode::Survival;
  }

  static bool AllowsMobSpawnFromPalette(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }

  static bool AllowsQaSpawner(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }

  static bool ShouldInitCreativeDefaults(WorldGameMode mode)
  {
    return mode == WorldGameMode::Creative;
  }
};

} // namespace cutum

#endif
