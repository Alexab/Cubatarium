#ifndef WORLDMETADATAJSON_H
#define WORLDMETADATAJSON_H

#include "Game/WorldDifficulty.h"
#include "Game/WorldGameMode.h"

#include <nlohmann/json.hpp>

namespace cutum
{

inline WorldDifficulty ReadWorldDifficulty(const nlohmann::json &data)
{
  if (data.contains("difficulty") && data["difficulty"].is_string())
  {
    return WorldDifficultyFromString(data["difficulty"].get<std::string>());
  }
  return WorldDifficulty::Normal;
}

inline bool ReadHardcoreWorldCompleted(const nlohmann::json &data)
{
  return data.contains("hardcore_dead") && data["hardcore_dead"].is_boolean() &&
         data["hardcore_dead"].get<bool>();
}

struct WorldDeathState
{
  bool PlayerDead{false};
  bool HardcoreCompleted{false};
};

inline WorldDeathState ReadWorldDeathState(const nlohmann::json &data)
{
  const bool hardcoreCompleted = ReadHardcoreWorldCompleted(data);
  const bool playerDead =
      hardcoreCompleted ||
      (data.contains("player_dead") && data["player_dead"].is_boolean() &&
       data["player_dead"].get<bool>());
  return {playerDead, hardcoreCompleted};
}

inline bool ReadAllowCheats(const nlohmann::json &data, WorldGameMode mode)
{
  if (data.contains("allow_cheats") && data["allow_cheats"].is_boolean())
  {
    return data["allow_cheats"].get<bool>();
  }
  return mode == WorldGameMode::Creative;
}

inline bool ReadKeepInventory(const nlohmann::json &data)
{
  if (data.contains("keep_inventory") && data["keep_inventory"].is_boolean())
  {
    return data["keep_inventory"].get<bool>();
  }
  return true;
}

inline void WriteWorldDifficulty(nlohmann::json &data,
                                 WorldDifficulty difficulty)
{
  data["difficulty"] = WorldDifficultyToString(difficulty);
}

inline void WriteHardcoreWorldCompleted(nlohmann::json &data, bool completed)
{
  data["hardcore_dead"] = completed;
}

inline void WritePlayerDeadState(nlohmann::json &data, bool playerDead)
{
  data["player_dead"] = playerDead;
}

inline void WriteAllowCheats(nlohmann::json &data, bool allowCheats)
{
  data["allow_cheats"] = allowCheats;
}

inline void WriteKeepInventory(nlohmann::json &data, bool keepInventory)
{
  data["keep_inventory"] = keepInventory;
}

} // namespace cutum

#endif
