#pragma once

#include "Creatures/Core/NpcProfile.h"
#include <cstdint>
#include <string>

namespace cutum
{

enum class NpcScheduleSlot : uint8_t
{
  Wake = 0,
  Work = 1,
  Socialize = 2,
  Rest = 3,
  Sleep = 4,
  Patrol = 5,
  Raid = 6
};

inline const char *NpcScheduleSlotToString(NpcScheduleSlot slot) noexcept
{
  switch (slot)
  {
  case NpcScheduleSlot::Wake:
    return "wake";
  case NpcScheduleSlot::Work:
    return "work";
  case NpcScheduleSlot::Socialize:
    return "socialize";
  case NpcScheduleSlot::Rest:
    return "rest";
  case NpcScheduleSlot::Sleep:
    return "sleep";
  case NpcScheduleSlot::Patrol:
    return "patrol";
  case NpcScheduleSlot::Raid:
    return "raid";
  default:
    return "work";
  }
}

/// Maps world time-of-day [0, 1), storm flag, and roleId into an NPC schedule
/// slot. Convention in UWorldAtmosphere: ~0.25 dawn, 0.50 noon, ~0.75 dusk,
/// 0.80..1.0 and 0.0..0.22 night.
inline NpcScheduleSlot ResolveNpcScheduleSlot(float timeOfDay01, bool isNight,
                                              bool isStormy,
                                              const std::string &roleId) noexcept
{
  if (roleId == "companion")
    return NpcScheduleSlot::Work;

  if (IsBanditRole(roleId))
  {
    if (isNight)
      return NpcScheduleSlot::Raid;
    return NpcScheduleSlot::Patrol;
  }

  if (roleId == "guard")
  {
    if (isNight)
      return NpcScheduleSlot::Patrol;
    return NpcScheduleSlot::Patrol;
  }

  if (isNight || timeOfDay01 >= 0.82f || timeOfDay01 < 0.22f)
    return NpcScheduleSlot::Sleep;

  if (isStormy && IsCivilianRole(roleId))
    return NpcScheduleSlot::Rest;

  if (timeOfDay01 < 0.28f)
    return NpcScheduleSlot::Wake;
  if (timeOfDay01 < 0.70f)
    return NpcScheduleSlot::Work;
  if (timeOfDay01 < 0.78f)
    return NpcScheduleSlot::Socialize;
  return NpcScheduleSlot::Rest;
}

} // namespace cutum
