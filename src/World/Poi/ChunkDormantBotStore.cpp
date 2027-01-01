#include "World/Poi/ChunkDormantBotStore.h"
#include "Activity/Npc/NpcSchedule.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace cutum
{

float UChunkDormantBotStore::MinDistanceXZToAnyAnchor(
    const glm::vec3 &pos,
    const std::vector<glm::vec3> &playerAnchors) noexcept
{
  if (playerAnchors.empty())
    return 0.f;
  float bestSq = std::numeric_limits<float>::max();
  for (const auto &a : playerAnchors)
  {
    const float dx = pos.x - a.x;
    const float dz = pos.z - a.z;
    const float d2 = dx * dx + dz * dz;
    if (d2 < bestSq)
      bestSq = d2;
  }
  return std::sqrt(bestSq);
}

bool UChunkDormantBotStore::ShouldOffload(
    const glm::vec3 &botPos,
    const std::vector<glm::vec3> &playerAnchors) noexcept
{
  if (playerAnchors.empty())
    return false;
  return MinDistanceXZToAnyAnchor(botPos, playerAnchors) >
         kOffloadDistanceBlocks;
}

bool UChunkDormantBotStore::ShouldRestore(
    const glm::vec3 &botPos,
    const std::vector<glm::vec3> &playerAnchors) noexcept
{
  if (playerAnchors.empty())
    return false;
  return MinDistanceXZToAnyAnchor(botPos, playerAnchors) <=
         kRestoreDistanceBlocks;
}

glm::vec3 UChunkDormantBotStore::ComputeScheduleCatchUpPosition(
    const DormantBotRecord &rec, float timeOfDayNormalized) noexcept
{
  const bool isNight =
      timeOfDayNormalized >= 0.82f || timeOfDayNormalized < 0.22f;
  const NpcScheduleSlot slot = ResolveNpcScheduleSlot(
      timeOfDayNormalized, isNight, false, rec.Profile.RoleId);
  if (slot == NpcScheduleSlot::Sleep)
  {
    if (rec.Profile.HasBed)
      return rec.Profile.BedPos;
    if (rec.Profile.HasHome)
      return rec.Profile.HomePos;
  }
  else if (slot == NpcScheduleSlot::Work || slot == NpcScheduleSlot::Wake)
  {
    if (rec.Profile.HasWork)
      return rec.Profile.WorkPos;
  }
  else if ((slot == NpcScheduleSlot::Rest ||
            slot == NpcScheduleSlot::Socialize) &&
           rec.Profile.HasHome)
  {
    return rec.Profile.HomePos;
  }
  return rec.LastBodyOrigin;
}

void UChunkDormantBotStore::AddDormantRecord(DormantBotRecord rec)
{
  Records.push_back(std::move(rec));
}

void UChunkDormantBotStore::Serialize(nlohmann::json &root) const
{
  if (Records.empty())
    return;
  nlohmann::json arr = nlohmann::json::array();
  for (const auto &r : Records)
  {
    arr.push_back({{"original_id", r.OriginalId},
                   {"type", r.TypeId},
                   {"skin_id", r.SkinId},
                   {"human_appearance", r.Appearance},
                   {"npc_profile", r.Profile},
                   {"spawn_source", CreatureSpawnSourceToString(r.SpawnSource)},
                   {"pos", {r.LastBodyOrigin.x, r.LastBodyOrigin.y, r.LastBodyOrigin.z}},
                   {"yaw", r.Yaw},
                   {"health", r.Health},
                   {"max_health", r.MaxHealth},
                   {"satiety", r.Satiety},
                   {"thirst", r.Thirst},
                   {"fatigue", r.Fatigue},
                   {"inventory", r.InventoryJson},
                   {"offloaded_day_time", r.OffloadedAtDayTime}});
  }
  root["dormant_bots"] = std::move(arr);
}

void UChunkDormantBotStore::Deserialize(const nlohmann::json &root)
{
  Clear();
  const auto it = root.find("dormant_bots");
  if (it == root.end() || !it->is_array())
    return;
  for (const auto &j : *it)
  {
    if (!j.is_object())
      continue;
    DormantBotRecord r;
    r.OriginalId = j.value("original_id", CreatureId{0});
    r.TypeId = j.value("type", std::string{"bot"});
    r.SkinId = j.value("skin_id", std::string{});
    if (j.contains("human_appearance"))
      r.Appearance = j["human_appearance"].get<HumanAppearance>();
    if (j.contains("npc_profile"))
      r.Profile = j["npc_profile"].get<NpcProfile>();
    r.SpawnSource = CreatureSpawnSourceFromString(
        j.value("spawn_source", std::string{"settlement"}));
    if (j.contains("pos") && j["pos"].is_array() && j["pos"].size() >= 3)
    {
      r.LastBodyOrigin = glm::vec3(j["pos"][0].get<float>(),
                                   j["pos"][1].get<float>(),
                                   j["pos"][2].get<float>());
    }
    r.Yaw = j.value("yaw", 0.f);
    r.Health = j.value("health", 20.f);
    r.MaxHealth = j.value("max_health", 20.f);
    r.Satiety = j.value("satiety", 100.f);
    r.Thirst = j.value("thirst", 100.f);
    r.Fatigue = j.value("fatigue", 0.f);
    if (j.contains("inventory"))
      r.InventoryJson = j["inventory"];
    r.OffloadedAtDayTime = j.value("offloaded_day_time", 0.f);
    Records.push_back(std::move(r));
  }
}

} // namespace cutum
