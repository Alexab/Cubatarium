#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Core/PortableHash.h"
#include "Creatures/Factions/FactionTypes.h"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace cutum
{

enum class CompanionOrder : uint8_t
{
  Follow = 0,
  Stay = 1,
  Patrol = 2,
  GuardArea = 3
};

inline const char *CompanionOrderToString(CompanionOrder order) noexcept
{
  switch (order)
  {
  case CompanionOrder::Follow:
    return "follow";
  case CompanionOrder::Stay:
    return "stay";
  case CompanionOrder::Patrol:
    return "patrol";
  case CompanionOrder::GuardArea:
    return "guard";
  default:
    return "follow";
  }
}

inline CompanionOrder ParseCompanionOrder(const std::string &s) noexcept
{
  if (s == "stay" || s == "wait" || s == "hold")
    return CompanionOrder::Stay;
  if (s == "patrol")
    return CompanionOrder::Patrol;
  if (s == "guard" || s == "guard_area" || s == "defend")
    return CompanionOrder::GuardArea;
  return CompanionOrder::Follow;
}

/// Persistent role, faction, home/work anchor, patrol route, and companion
/// configuration for scenario NPCs & bots.
struct NpcProfile
{
  std::string RoleId;
  FactionId Faction{FactionId::Wildlife};
  std::string DisplayName;
  uint64_t AppearanceSeed{0};
  uint64_t SettlementId{0};
  /// Owner player creature ID for companions/hired escorts (MP-0 #2).
  CreatureId OwnerId{0};
  glm::vec3 HomePos{0.f};
  bool HasHome{false};
  glm::vec3 BedPos{0.f};
  bool HasBed{false};
  glm::vec3 WorkPos{0.f};
  bool HasWork{false};
  std::vector<glm::vec3> PatrolRoute;
  uint64_t TradeSeed{0};
  int LastRestockDay{-1};
  CompanionOrder Order{CompanionOrder::Follow};
  bool CombatAssist{true};
  bool AutoPickup{true};
  bool DormantEligible{true};

  bool IsConfiguredNpc() const noexcept { return !RoleId.empty(); }
};

inline bool IsBanditRole(const std::string &roleId) noexcept
{
  return roleId == "bandit" || roleId == "bandit_raider" ||
         roleId == "bandit_archer" || roleId == "bandit_leader";
}

inline bool IsCombatCapableRole(const std::string &roleId) noexcept
{
  return roleId == "companion" || roleId == "guard" || roleId == "hunter" ||
         IsBanditRole(roleId);
}

inline bool IsCivilianRole(const std::string &roleId) noexcept
{
  return !roleId.empty() && !IsCombatCapableRole(roleId);
}

inline bool IsRangedPreferredRole(const std::string &roleId) noexcept
{
  return roleId == "hunter" || roleId == "bandit_archer" ||
         roleId == "companion";
}

inline std::string GenerateNpcDisplayName(const std::string &roleId,
                                          const std::string &bodyVariant,
                                          uint64_t seed)
{
  static constexpr std::array<const char *, 16> kMaleNames = {
      "Alden", "Bram", "Cedric", "Dorian", "Ewan", "Fenn", "Garrick", "Hal",
      "Ivor",  "Jory", "Kael",   "Lukas",  "Milo", "Orin", "Rowan",   "Torin"};
  static constexpr std::array<const char *, 16> kFemaleNames = {
      "Anya", "Bryn",  "Clara", "Dalia", "Elara", "Freya", "Greta", "Hana",
      "Iris", "Juna",  "Kira",  "Lyra",  "Mira",  "Nora",  "Sera",  "Tessa"};
  static constexpr std::array<const char *, 10> kBanditTitles = {
      "Red", "Ash", "Grim", "Crow", "Vex", "Flint", "Thorn", "Scar", "Krag", "Rusk"};

  const uint64_t h = Fnv1a64(roleId, seed ^ 0x9e3779b97f4a7c15ULL);
  if (IsBanditRole(roleId))
  {
    const char *nick = kBanditTitles[static_cast<size_t>(h % kBanditTitles.size())];
    if (roleId == "bandit_leader")
      return std::string(nick) + " the Chief";
    if (roleId == "bandit_archer")
      return std::string(nick) + " Bowman";
    return std::string(nick) + " Raider";
  }
  const auto &names = bodyVariant == "female" ? kFemaleNames : kMaleNames;
  return names[static_cast<size_t>(h % names.size())];
}

inline void to_json(nlohmann::json &j, const NpcProfile &p)
{
  j = nlohmann::json::object();
  if (!p.IsConfiguredNpc())
    return;
  j["role_id"] = p.RoleId;
  j["faction"] = FactionIdToString(p.Faction);
  if (!p.DisplayName.empty())
    j["display_name"] = p.DisplayName;
  if (p.AppearanceSeed != 0)
    j["appearance_seed"] = p.AppearanceSeed;
  if (p.SettlementId != 0)
    j["settlement_id"] = p.SettlementId;
  if (p.OwnerId != 0)
    j["owner_id"] = p.OwnerId;
  if (p.HasHome)
    j["home_pos"] = {p.HomePos.x, p.HomePos.y, p.HomePos.z};
  if (p.HasBed)
    j["bed_pos"] = {p.BedPos.x, p.BedPos.y, p.BedPos.z};
  if (p.HasWork)
    j["work_pos"] = {p.WorkPos.x, p.WorkPos.y, p.WorkPos.z};
  if (!p.PatrolRoute.empty())
  {
    nlohmann::json route = nlohmann::json::array();
    for (const auto &pt : p.PatrolRoute)
      route.push_back({pt.x, pt.y, pt.z});
    j["patrol_route"] = std::move(route);
  }
  if (p.TradeSeed != 0)
    j["trade_seed"] = p.TradeSeed;
  if (p.LastRestockDay >= 0)
    j["last_restock_day"] = p.LastRestockDay;
  j["companion_order"] = CompanionOrderToString(p.Order);
  j["combat_assist"] = p.CombatAssist;
  j["auto_pickup"] = p.AutoPickup;
  j["dormant_eligible"] = p.DormantEligible;
}

inline void from_json(const nlohmann::json &j, NpcProfile &p)
{
  p = NpcProfile{};
  if (!j.is_object())
    return;
  p.RoleId = j.value("role_id", std::string{});
  if (p.RoleId.empty())
    return;
  p.Faction = ParseFactionId(j.value("faction", std::string{}),
                             DefaultFactionForRole(p.RoleId));
  p.DisplayName = j.value("display_name", std::string{});
  p.AppearanceSeed = j.value("appearance_seed", uint64_t{0});
  p.SettlementId = j.value("settlement_id", uint64_t{0});
  p.OwnerId = j.value("owner_id", CreatureId{0});
  auto readVec3 = [&](const char *key, glm::vec3 &dst, bool &flag)
  {
    const auto it = j.find(key);
    if (it != j.end() && it->is_array() && it->size() >= 3 &&
        (*it)[0].is_number() && (*it)[1].is_number() && (*it)[2].is_number())
    {
      dst = glm::vec3((*it)[0].get<float>(), (*it)[1].get<float>(),
                      (*it)[2].get<float>());
      flag = true;
    }
  };
  readVec3("home_pos", p.HomePos, p.HasHome);
  readVec3("bed_pos", p.BedPos, p.HasBed);
  readVec3("work_pos", p.WorkPos, p.HasWork);
  if (const auto it = j.find("patrol_route"); it != j.end() && it->is_array())
  {
    for (const auto &pt : *it)
    {
      if (pt.is_array() && pt.size() >= 3 && pt[0].is_number() &&
          pt[1].is_number() && pt[2].is_number())
      {
        p.PatrolRoute.emplace_back(pt[0].get<float>(), pt[1].get<float>(),
                                   pt[2].get<float>());
      }
    }
  }
  p.TradeSeed = j.value("trade_seed", uint64_t{0});
  p.LastRestockDay = j.value("last_restock_day", -1);
  p.Order = ParseCompanionOrder(j.value("companion_order", std::string{"follow"}));
  p.CombatAssist = j.value("combat_assist", true);
  p.AutoPickup = j.value("auto_pickup", true);
  p.DormantEligible = j.value("dormant_eligible", true);
}

} // namespace cutum
