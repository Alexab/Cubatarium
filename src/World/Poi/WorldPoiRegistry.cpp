#include "World/Poi/WorldPoiRegistry.h"
#include "Core/PortableHash.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace
{

uint64_t HashCell(uint32_t worldSeed, int cellX, int cellZ, uint64_t salt = 0)
{
  const int64_t payload[4] = {static_cast<int64_t>(worldSeed),
                              static_cast<int64_t>(cellX),
                              static_cast<int64_t>(cellZ),
                              static_cast<int64_t>(salt)};
  return Fnv1a64(std::string_view(reinterpret_cast<const char *>(payload),
                                  sizeof(payload)));
}

nlohmann::json Vec3Json(const glm::vec3 &v) { return {v.x, v.y, v.z}; }
nlohmann::json IVec3Json(const glm::ivec3 &v) { return {v.x, v.y, v.z}; }

bool ReadVec3Json(const nlohmann::json &j, glm::vec3 &out)
{
  if (!j.is_array() || j.size() < 3)
    return false;
  out = glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
  return true;
}

bool ReadIVec3Json(const nlohmann::json &j, glm::ivec3 &out)
{
  if (!j.is_array() || j.size() < 3)
    return false;
  out = glm::ivec3(j[0].get<int>(), j[1].get<int>(), j[2].get<int>());
  return true;
}

} // namespace

const char *PoiKindToString(PoiKind kind) noexcept
{
  switch (kind)
  {
  case PoiKind::Village:
    return "village";
  case PoiKind::FishingDock:
    return "fishing_dock";
  case PoiKind::HunterLodge:
    return "hunter_lodge";
  case PoiKind::LumberCamp:
    return "lumber_camp";
  case PoiKind::QuarryCamp:
    return "quarry_camp";
  case PoiKind::BanditCamp:
    return "bandit_camp";
  }
  return "village";
}

std::optional<PoiKind> PoiKindFromString(const std::string &name) noexcept
{
  if (name == "village")
    return PoiKind::Village;
  if (name == "fishing_dock" || name == "dock")
    return PoiKind::FishingDock;
  if (name == "hunter_lodge" || name == "hunter")
    return PoiKind::HunterLodge;
  if (name == "lumber_camp" || name == "lumber")
    return PoiKind::LumberCamp;
  if (name == "quarry_camp" || name == "quarry")
    return PoiKind::QuarryCamp;
  if (name == "bandit_camp" || name == "bandit")
    return PoiKind::BanditCamp;
  return std::nullopt;
}

uint64_t UWorldPoiRegistry::ComputePoiId(PoiKind kind,
                                         const glm::ivec3 &anchor) noexcept
{
  const int32_t data[4] = {static_cast<int32_t>(kind), anchor.x, anchor.y,
                           anchor.z};
  const uint64_t h = Fnv1a64(
      std::string_view(reinterpret_cast<const char *>(data), sizeof(data)));
  return h == 0 ? 1ULL : h;
}

std::string UWorldPoiRegistry::GeneratePoiName(PoiKind kind, uint64_t seed)
{
  static constexpr std::array<const char *, 8> kPrefix = {
      "Oak", "River", "Stone", "Pine", "Ash", "Amber", "Briar", "Frost"};
  static constexpr std::array<const char *, 6> kVillageSuffix = {
      "stead", "brook", "haven", "ford", "vale", "hollow"};
  const std::string pre = kPrefix[seed % kPrefix.size()];
  switch (kind)
  {
  case PoiKind::Village:
    return pre + kVillageSuffix[(seed >> 8) % kVillageSuffix.size()];
  case PoiKind::FishingDock:
    return pre + " Pier";
  case PoiKind::HunterLodge:
    return pre + " Lodge";
  case PoiKind::LumberCamp:
    return pre + " Mill";
  case PoiKind::QuarryCamp:
    return pre + " Quarry";
  case PoiKind::BanditCamp:
    return pre + " Ravine Camp";
  }
  return pre + " Outpost";
}

std::optional<glm::ivec3>
UWorldPoiRegistry::ComputeCellAnchorXZ(uint32_t worldSeed, int cellX,
                                       int cellZ) noexcept
{
  const uint64_t h = HashCell(worldSeed, cellX, cellZ, 0x5E771EULL);
  if ((h % 100) >= 35)
    return std::nullopt;
  const int offsetX = static_cast<int>((h >> 12) % 160) - 80;
  const int offsetZ = static_cast<int>((h >> 24) % 160) - 80;
  const int wx =
      cellX * kSettlementCellBlocks + kSettlementCellBlocks / 2 + offsetX;
  const int wz =
      cellZ * kSettlementCellBlocks + kSettlementCellBlocks / 2 + offsetZ;
  return glm::ivec3(wx, 0, wz);
}

WorldPoiRecord UWorldPoiRegistry::CreatePoiTemplate(PoiKind kind,
                                                    const glm::ivec3 &anchor,
                                                    uint64_t seed)
{
  WorldPoiRecord poi;
  poi.Kind = kind;
  poi.Anchor = anchor;
  poi.Id = ComputePoiId(kind, anchor);
  poi.Name = GeneratePoiName(kind, seed != 0 ? seed : poi.Id);
  const float baseY = static_cast<float>(anchor.y) + 1.0f;
  const glm::vec3 center(static_cast<float>(anchor.x), baseY,
                         static_cast<float>(anchor.z));

  auto addSlot = [&](const std::string &role, const glm::vec3 &spawnOff,
                     const glm::vec3 &homeOff, const glm::vec3 &workOff,
                     std::optional<glm::vec3> bedOff, uint64_t idx)
  {
    PoiSlot slot;
    slot.RoleId = role;
    slot.SpawnPos = center + spawnOff;
    slot.HomePos = center + homeOff;
    slot.WorkPos = center + workOff;
    if (bedOff)
      slot.BedPos = center + *bedOff;
    slot.Seed = Fnv1a64(role + "#" + std::to_string(poi.Id) + "#" +
                        std::to_string(idx));
    poi.Slots.push_back(std::move(slot));
  };

  switch (kind)
  {
  case PoiKind::Village:
    poi.RadiusBlocks = 28;
    poi.Faction = FactionId::Villagers;
    // 5 beds across cottages, smithy, and stall so all 5 non-guard residents
    // have dedicated beds; BedPos stands 1 block adjacent to each solid bed.
    poi.BedBlocks = {anchor + glm::ivec3(-12, 1, -2),
                     anchor + glm::ivec3(-8, 1, 2),
                     anchor + glm::ivec3(10, 1, -2),
                     anchor + glm::ivec3(14, 1, 2),
                     anchor + glm::ivec3(-2, 1, -12)};
    poi.ChestBlocks = {anchor + glm::ivec3(-8, 1, -2),
                       anchor + glm::ivec3(2, 1, -12),
                       anchor + glm::ivec3(-1, 1, 9)};
    poi.CampfireBlocks = {anchor + glm::ivec3(0, 1, 0)};
    poi.PatrolPoints = {center + glm::vec3(-14, 0, -14),
                        center + glm::vec3(14, 0, -14),
                        center + glm::vec3(14, 0, 14),
                        center + glm::vec3(-14, 0, 14)};
    addSlot("villager", {-9, 0, 4}, {-10, 0, 0}, {0, 0, 2},
            glm::vec3{-11, 0, -2}, 1);
    addSlot("farmer", {-6, 0, 8}, {-10, 0, 0}, {-8, 0, 11},
            glm::vec3{-9, 0, 2}, 2);
    addSlot("shepherd", {8, 0, 10}, {12, 0, 0}, {10, 0, 11},
            glm::vec3{11, 0, -2}, 3);
    addSlot("blacksmith", {0, 0, -6}, {0, 0, -10}, {0, 0, -11},
            glm::vec3{-1, 0, -12}, 4);
    addSlot("trader", {0, 0, 8}, {0, 0, 10}, {0, 0, 10},
            glm::vec3{13, 0, 2}, 5);
    addSlot("guard", {-5, 0, 0}, {0, 0, 0}, {-14, 0, -14}, std::nullopt, 6);
    addSlot("guard", {5, 0, 0}, {0, 0, 0}, {14, 0, 14}, std::nullopt, 7);
    break;

  case PoiKind::FishingDock:
    poi.RadiusBlocks = 14;
    poi.Faction = FactionId::Villagers;
    poi.ChestBlocks = {anchor + glm::ivec3(-1, 1, -3)};
    poi.CampfireBlocks = {anchor + glm::ivec3(0, 1, -6)};
    addSlot("fisherman", {0, 0, 2}, {0, 0, -2}, {0, 0, 3}, std::nullopt, 1);
    addSlot("fisherman", {1, 0, -1}, {0, 0, -2}, {1, 0, 3}, std::nullopt, 2);
    break;

  case PoiKind::HunterLodge:
    poi.RadiusBlocks = 18;
    poi.Faction = FactionId::Villagers;
    poi.BedBlocks = {anchor + glm::ivec3(-2, 1, -2),
                     anchor + glm::ivec3(2, 1, 1)};
    poi.ChestBlocks = {anchor + glm::ivec3(2, 1, -2)};
    poi.CampfireBlocks = {anchor + glm::ivec3(0, 1, 5)};
    poi.PatrolPoints = {center + glm::vec3(-12, 0, 8),
                        center + glm::vec3(12, 0, 8),
                        center + glm::vec3(0, 0, 14)};
    addSlot("hunter", {-2, 0, 4}, {0, 0, 0}, {-10, 0, 10},
            glm::vec3{-1, 0, -2}, 1);
    addSlot("hunter", {2, 0, 4}, {0, 0, 0}, {10, 0, 10},
            glm::vec3{1, 0, 1}, 2);
    break;

  case PoiKind::LumberCamp:
    poi.RadiusBlocks = 20;
    poi.Faction = FactionId::Villagers;
    poi.BedBlocks = {anchor + glm::ivec3(-2, 1, -2),
                     anchor + glm::ivec3(2, 1, 1)};
    poi.ChestBlocks = {anchor + glm::ivec3(2, 1, -2)};
    poi.CampfireBlocks = {anchor + glm::ivec3(0, 1, 5)};
    addSlot("woodcutter", {-2, 0, 5}, {0, 0, 0}, {12, 0, 12},
            glm::vec3{-1, 0, -2}, 1);
    addSlot("woodcutter", {2, 0, 5}, {0, 0, 0}, {-12, 0, 12},
            glm::vec3{1, 0, 1}, 2);
    break;

  case PoiKind::QuarryCamp:
    poi.RadiusBlocks = 20;
    poi.Faction = FactionId::Villagers;
    poi.ChestBlocks = {anchor + glm::ivec3(2, 1, -2)};
    poi.CampfireBlocks = {anchor + glm::ivec3(0, 1, 5)};
    addSlot("miner", {-2, 0, 5}, {0, 0, 0}, {11, 0, 11}, std::nullopt, 1);
    addSlot("miner", {2, 0, 5}, {0, 0, 0}, {-11, 0, 11}, std::nullopt, 2);
    break;

  case PoiKind::BanditCamp:
    poi.RadiusBlocks = 22;
    poi.Faction = FactionId::Bandits;
    poi.ChestBlocks = {anchor + glm::ivec3(-5, 1, -1),
                       anchor + glm::ivec3(5, 1, -1)};
    poi.CampfireBlocks = {anchor + glm::ivec3(0, 1, 0)};
    poi.PatrolPoints = {center + glm::vec3(-10, 0, -8),
                        center + glm::vec3(10, 0, -8),
                        center + glm::vec3(10, 0, 10),
                        center + glm::vec3(-10, 0, 10)};
    addSlot("bandit_leader", {0, 0, 2}, {0, 0, 0}, {0, 0, 0}, std::nullopt, 1);
    addSlot("bandit_raider", {-4, 0, 3}, {-5, 0, 0}, {-10, 0, 10}, std::nullopt,
            2);
    addSlot("bandit_raider", {4, 0, 3}, {5, 0, 0}, {10, 0, 10}, std::nullopt,
            3);
    addSlot("bandit_archer", {-3, 0, -4}, {-5, 0, 0}, {-10, 0, -8},
            std::nullopt, 4);
    addSlot("bandit_archer", {3, 0, -4}, {5, 0, 0}, {10, 0, -8}, std::nullopt,
            5);
    break;
  }
  return poi;
}

std::optional<WorldPoiRecord> UWorldPoiRegistry::PlanProceduralPoiForCell(
    uint32_t worldSeed, int cellX, int cellZ, int surfaceY,
    const std::string &biomeId, int seaLevel)
{
  const uint64_t h = HashCell(worldSeed, cellX, cellZ, 0x5E771EULL);
  // Roughly 35% of 256x256 macro-cells receive a structured POI.
  if ((h % 100) >= 35)
    return std::nullopt;

  const int offsetX = static_cast<int>((h >> 12) % 160) - 80;
  const int offsetZ = static_cast<int>((h >> 24) % 160) - 80;
  const int wx = cellX * kSettlementCellBlocks + kSettlementCellBlocks / 2 + offsetX;
  const int wz = cellZ * kSettlementCellBlocks + kSettlementCellBlocks / 2 + offsetZ;
  const float distSpawn =
      std::hypot(static_cast<float>(wx), static_cast<float>(wz));

  PoiKind kind = PoiKind::Village;
  if (surfaceY <= seaLevel + 2)
  {
    kind = PoiKind::FishingDock;
  }
  else if (biomeId.find("mountain") != std::string::npos ||
           biomeId.find("hills") != std::string::npos ||
           biomeId.find("rock") != std::string::npos)
  {
    kind = ((h >> 36) % 2 == 0) ? PoiKind::QuarryCamp : PoiKind::BanditCamp;
  }
  else if (biomeId.find("forest") != std::string::npos ||
           biomeId.find("taiga") != std::string::npos ||
           biomeId.find("pine") != std::string::npos)
  {
    const uint64_t pick = (h >> 36) % 3;
    kind = (pick == 0)   ? PoiKind::HunterLodge
           : (pick == 1) ? PoiKind::LumberCamp
                         : PoiKind::BanditCamp;
  }
  else
  {
    const uint64_t pick = (h >> 36) % 4;
    kind = (pick == 0) ? PoiKind::BanditCamp : PoiKind::Village;
  }

  // Safety rule: Bandit camps must stay >= 120 blocks away from world spawn.
  if (kind == PoiKind::BanditCamp && distSpawn < kMinBanditDistanceFromSpawn)
  {
    kind = PoiKind::Village;
  }

  return CreatePoiTemplate(kind, glm::ivec3(wx, surfaceY, wz), h);
}

uint64_t UWorldPoiRegistry::RegisterPoi(WorldPoiRecord poi)
{
  if (poi.Id == 0)
    poi.Id = ComputePoiId(poi.Kind, poi.Anchor);
  if (const auto it = IndexById.find(poi.Id); it != IndexById.end())
  {
    Pois[it->second] = std::move(poi);
    return Pois[it->second].Id;
  }
  const uint64_t id = poi.Id;
  IndexById[id] = Pois.size();
  Pois.push_back(std::move(poi));
  return id;
}

WorldPoiRecord *UWorldPoiRegistry::FindPoi(uint64_t poiId) noexcept
{
  const auto it = IndexById.find(poiId);
  return it == IndexById.end() ? nullptr : &Pois[it->second];
}

const WorldPoiRecord *UWorldPoiRegistry::FindPoi(uint64_t poiId) const noexcept
{
  const auto it = IndexById.find(poiId);
  return it == IndexById.end() ? nullptr : &Pois[it->second];
}

const WorldPoiRecord *UWorldPoiRegistry::FindNearestPoi(
    const glm::vec3 &pos, std::optional<PoiKind> kind,
    float maxRadius) const noexcept
{
  const WorldPoiRecord *best = nullptr;
  float bestDistSq = maxRadius * maxRadius;
  for (const auto &poi : Pois)
  {
    if (kind && poi.Kind != *kind)
      continue;
    const float dx = static_cast<float>(poi.Anchor.x) - pos.x;
    const float dz = static_cast<float>(poi.Anchor.z) - pos.z;
    const float d2 = dx * dx + dz * dz;
    if (d2 <= bestDistSq)
    {
      bestDistSq = d2;
      best = &poi;
    }
  }
  return best;
}

bool UWorldPoiRegistry::HasPoiInCell(int cellX, int cellZ) const noexcept
{
  const int minX = cellX * kSettlementCellBlocks;
  const int maxX = minX + kSettlementCellBlocks;
  const int minZ = cellZ * kSettlementCellBlocks;
  const int maxZ = minZ + kSettlementCellBlocks;
  for (const auto &poi : Pois)
  {
    if (poi.Anchor.x >= minX && poi.Anchor.x < maxX && poi.Anchor.z >= minZ &&
        poi.Anchor.z < maxZ)
    {
      return true;
    }
  }
  return false;
}

bool UWorldPoiRegistry::IsInsideAnyBuildingFootprint(
    const glm::ivec3 &pos) const noexcept
{
  auto inBox = [&](const glm::ivec3 &center, int halfXZ, int minDy, int maxDy)
  {
    return std::abs(pos.x - center.x) <= halfXZ &&
           std::abs(pos.z - center.z) <= halfXZ &&
           pos.y >= center.y + minDy && pos.y <= center.y + maxDy;
  };
  for (const auto &poi : Pois)
  {
    const glm::ivec3 &a = poi.Anchor;
    switch (poi.Kind)
    {
    case PoiKind::Village:
      if (inBox(a + glm::ivec3(-10, 0, 0), 5, -1, 8) ||
          inBox(a + glm::ivec3(12, 0, 0), 5, -1, 8) ||
          inBox(a + glm::ivec3(0, 0, -10), 5, -1, 8) ||
          inBox(a + glm::ivec3(0, 0, 10), 4, -1, 6) ||
          inBox(a + glm::ivec3(10, 0, 11), 5, -1, 5) ||
          inBox(a, 3, -1, 4))
        return true;
      break;
    case PoiKind::FishingDock:
      if (inBox(a, 5, -1, 6) || inBox(a + glm::ivec3(0, 0, -6), 3, -1, 4))
        return true;
      break;
    case PoiKind::HunterLodge:
    case PoiKind::LumberCamp:
    case PoiKind::QuarryCamp:
      if (inBox(a, 6, -1, 8) || inBox(a + glm::ivec3(0, 0, 5), 3, -1, 4))
        return true;
      break;
    case PoiKind::BanditCamp:
      if (inBox(a + glm::ivec3(-5, 0, 0), 4, -1, 6) ||
          inBox(a + glm::ivec3(5, 0, 0), 4, -1, 6) ||
          inBox(a, 3, -1, 4))
        return true;
      break;
    }
  }
  return false;
}

std::optional<glm::ivec3>
UWorldPoiRegistry::FindNearestChestForSettlement(
    uint64_t poiId, const glm::vec3 &fromPos) const noexcept
{
  const WorldPoiRecord *poi = FindPoi(poiId);
  if (!poi || poi->ChestBlocks.empty())
    return std::nullopt;
  glm::ivec3 best = poi->ChestBlocks.front();
  float bestDistSq = std::numeric_limits<float>::max();
  for (const auto &c : poi->ChestBlocks)
  {
    const float dx = static_cast<float>(c.x) + 0.5f - fromPos.x;
    const float dz = static_cast<float>(c.z) + 0.5f - fromPos.z;
    const float d2 = dx * dx + dz * dz;
    if (d2 < bestDistSq)
    {
      bestDistSq = d2;
      best = c;
    }
  }
  return best;
}

void UWorldPoiRegistry::ReleaseCreature(CreatureId creatureId)
{
  if (creatureId == 0)
    return;
  for (auto &poi : Pois)
  {
    for (auto &slot : poi.Slots)
    {
      if (slot.AssignedCreatureId == creatureId)
        slot.AssignedCreatureId = 0;
    }
  }
}

void UWorldPoiRegistry::MarkCreatureKilled(CreatureId creatureId,
                                           float respawnCooldownSec)
{
  if (creatureId == 0)
    return;
  for (auto &poi : Pois)
  {
    for (auto &slot : poi.Slots)
    {
      if (slot.AssignedCreatureId == creatureId)
      {
        slot.AssignedCreatureId = 0;
        slot.RespawnCooldownSec = std::max(0.f, respawnCooldownSec);
      }
    }
  }
}

void UWorldPoiRegistry::Tick(float dt)
{
  if (dt <= 0.f)
    return;
  for (auto &poi : Pois)
  {
    for (auto &slot : poi.Slots)
    {
      if (slot.RespawnCooldownSec > 0.f)
        slot.RespawnCooldownSec = std::max(0.f, slot.RespawnCooldownSec - dt);
    }
  }
}

void UWorldPoiRegistry::Clear()
{
  Pois.clear();
  IndexById.clear();
}

void UWorldPoiRegistry::Serialize(nlohmann::json &root) const
{
  if (Pois.empty())
    return;
  nlohmann::json arr = nlohmann::json::array();
  for (const auto &poi : Pois)
  {
    nlohmann::json j = {
        {"id", poi.Id},
        {"kind", PoiKindToString(poi.Kind)},
        {"name", poi.Name},
        {"anchor", IVec3Json(poi.Anchor)},
        {"radius", poi.RadiusBlocks},
        {"faction", FactionIdToString(poi.Faction)},
        {"built", poi.Built},
    };
    nlohmann::json beds = nlohmann::json::array();
    for (const auto &b : poi.BedBlocks)
      beds.push_back(IVec3Json(b));
    j["beds"] = std::move(beds);

    nlohmann::json chests = nlohmann::json::array();
    for (const auto &c : poi.ChestBlocks)
      chests.push_back(IVec3Json(c));
    j["chests"] = std::move(chests);

    nlohmann::json campfires = nlohmann::json::array();
    for (const auto &f : poi.CampfireBlocks)
      campfires.push_back(IVec3Json(f));
    j["campfires"] = std::move(campfires);

    nlohmann::json patrol = nlohmann::json::array();
    for (const auto &p : poi.PatrolPoints)
      patrol.push_back(Vec3Json(p));
    j["patrol"] = std::move(patrol);

    nlohmann::json slots = nlohmann::json::array();
    for (const auto &s : poi.Slots)
    {
      nlohmann::json sj = {{"role", s.RoleId},
                           {"spawn", Vec3Json(s.SpawnPos)},
                           {"home", Vec3Json(s.HomePos)},
                           {"work", Vec3Json(s.WorkPos)},
                           {"assigned", s.AssignedCreatureId},
                           {"respawn_sec", s.RespawnCooldownSec},
                           {"seed", s.Seed}};
      if (s.BedPos)
        sj["bed"] = Vec3Json(*s.BedPos);
      slots.push_back(std::move(sj));
    }
    j["slots"] = std::move(slots);
    arr.push_back(std::move(j));
  }
  root["world_pois"] = std::move(arr);
}

void UWorldPoiRegistry::Deserialize(const nlohmann::json &root)
{
  Clear();
  const auto it = root.find("world_pois");
  if (it == root.end() || !it->is_array())
    return;
  for (const auto &j : *it)
  {
    if (!j.is_object())
      continue;
    WorldPoiRecord poi;
    poi.Id = j.value("id", uint64_t{0});
    if (const auto k = PoiKindFromString(j.value("kind", std::string{"village"})))
      poi.Kind = *k;
    poi.Name = j.value("name", std::string{});
    if (j.contains("anchor"))
      ReadIVec3Json(j["anchor"], poi.Anchor);
    poi.RadiusBlocks = j.value("radius", 24);
    poi.Faction = ParseFactionId(j.value("faction", std::string{"villagers"}),
                                 FactionId::Villagers);
    poi.Built = j.value("built", false);

    if (j.contains("beds") && j["beds"].is_array())
    {
      for (const auto &b : j["beds"])
      {
        glm::ivec3 p;
        if (ReadIVec3Json(b, p))
          poi.BedBlocks.push_back(p);
      }
    }
    if (j.contains("chests") && j["chests"].is_array())
    {
      for (const auto &c : j["chests"])
      {
        glm::ivec3 p;
        if (ReadIVec3Json(c, p))
          poi.ChestBlocks.push_back(p);
      }
    }
    if (j.contains("campfires") && j["campfires"].is_array())
    {
      for (const auto &f : j["campfires"])
      {
        glm::ivec3 p;
        if (ReadIVec3Json(f, p))
          poi.CampfireBlocks.push_back(p);
      }
    }
    if (j.contains("patrol") && j["patrol"].is_array())
    {
      for (const auto &p : j["patrol"])
      {
        glm::vec3 v;
        if (ReadVec3Json(p, v))
          poi.PatrolPoints.push_back(v);
      }
    }
    if (j.contains("slots") && j["slots"].is_array())
    {
      for (const auto &sj : j["slots"])
      {
        if (!sj.is_object())
          continue;
        PoiSlot s;
        s.RoleId = sj.value("role", std::string{"villager"});
        if (sj.contains("spawn"))
          ReadVec3Json(sj["spawn"], s.SpawnPos);
        if (sj.contains("home"))
          ReadVec3Json(sj["home"], s.HomePos);
        if (sj.contains("work"))
          ReadVec3Json(sj["work"], s.WorkPos);
        if (sj.contains("bed"))
        {
          glm::vec3 bp;
          if (ReadVec3Json(sj["bed"], bp))
            s.BedPos = bp;
        }
        s.AssignedCreatureId = sj.value("assigned", CreatureId{0});
        s.RespawnCooldownSec = sj.value("respawn_sec", 0.f);
        s.Seed = sj.value("seed", uint64_t{0});
        poi.Slots.push_back(std::move(s));
      }
    }
    RegisterPoi(std::move(poi));
  }
}

} // namespace cutum
