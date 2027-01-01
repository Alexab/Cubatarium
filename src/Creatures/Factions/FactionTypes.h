#pragma once

#include <cstdint>
#include <string>

namespace cutum
{

enum class FactionId : uint8_t
{
  Player = 0,
  Villagers = 1,
  Traders = 2,
  Bandits = 3,
  Wildlife = 4,
  Monsters = 5,
  Count = 6
};

enum class FactionRelation : uint8_t
{
  Allied = 0,
  Friendly = 1,
  Neutral = 2,
  Wary = 3,
  Hostile = 4
};

inline const char *FactionIdToString(FactionId f) noexcept
{
  switch (f)
  {
  case FactionId::Player:
    return "player";
  case FactionId::Villagers:
    return "villagers";
  case FactionId::Traders:
    return "traders";
  case FactionId::Bandits:
    return "bandits";
  case FactionId::Wildlife:
    return "wildlife";
  case FactionId::Monsters:
    return "monsters";
  default:
    return "wildlife";
  }
}

inline FactionId ParseFactionId(const std::string &s,
                                FactionId fallback = FactionId::Wildlife) noexcept
{
  if (s == "player")
    return FactionId::Player;
  if (s == "villagers" || s == "villager")
    return FactionId::Villagers;
  if (s == "traders" || s == "trader")
    return FactionId::Traders;
  if (s == "bandits" || s == "bandit")
    return FactionId::Bandits;
  if (s == "wildlife" || s == "animals")
    return FactionId::Wildlife;
  if (s == "monsters" || s == "monster" || s == "hostile")
    return FactionId::Monsters;
  return fallback;
}

inline const char *FactionRelationToString(FactionRelation r) noexcept
{
  switch (r)
  {
  case FactionRelation::Allied:
    return "allied";
  case FactionRelation::Friendly:
    return "friendly";
  case FactionRelation::Neutral:
    return "neutral";
  case FactionRelation::Wary:
    return "wary";
  case FactionRelation::Hostile:
    return "hostile";
  default:
    return "neutral";
  }
}

inline FactionId DefaultFactionForRole(const std::string &roleId) noexcept
{
  if (roleId == "companion")
    return FactionId::Player;
  if (roleId == "trader" || roleId == "wandering_trader")
    return FactionId::Traders;
  if (roleId == "bandit" || roleId == "bandit_raider" ||
      roleId == "bandit_archer" || roleId == "bandit_leader")
    return FactionId::Bandits;
  if (!roleId.empty())
    return FactionId::Villagers;
  return FactionId::Wildlife;
}

} // namespace cutum
