#include "Creatures/Factions/FactionSystem.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>

namespace cutum
{

FactionRelation UFactionSystem::BaseRelation(FactionId a, FactionId b) noexcept
{
  if (a == b)
    return FactionRelation::Allied;

  // Symmetric lookup via ordered pair
  const FactionId lo = static_cast<uint8_t>(a) < static_cast<uint8_t>(b) ? a : b;
  const FactionId hi = static_cast<uint8_t>(a) < static_cast<uint8_t>(b) ? b : a;

  if (lo == FactionId::Player)
  {
    if (hi == FactionId::Villagers || hi == FactionId::Traders)
      return FactionRelation::Friendly;
    if (hi == FactionId::Bandits || hi == FactionId::Monsters)
      return FactionRelation::Hostile;
    return FactionRelation::Neutral;
  }
  if (lo == FactionId::Villagers)
  {
    if (hi == FactionId::Traders)
      return FactionRelation::Allied;
    if (hi == FactionId::Bandits || hi == FactionId::Monsters)
      return FactionRelation::Hostile;
    return FactionRelation::Neutral;
  }
  if (lo == FactionId::Traders)
  {
    if (hi == FactionId::Bandits || hi == FactionId::Monsters)
      return FactionRelation::Hostile;
    return FactionRelation::Neutral;
  }
  if (lo == FactionId::Bandits)
  {
    if (hi == FactionId::Monsters)
      return FactionRelation::Hostile;
    return FactionRelation::Neutral;
  }
  // Wildlife vs Monsters -> Neutral (predators hunt via ecology, not faction)
  return FactionRelation::Neutral;
}

int UFactionSystem::GetReputation(CreatureId playerId, FactionId faction) const
{
  if (playerId == 0)
    return 0;
  const auto it = FactionReputation.find(
      {playerId, static_cast<uint8_t>(faction)});
  return it == FactionReputation.end() ? 0 : it->second;
}

void UFactionSystem::SetReputation(CreatureId playerId, FactionId faction,
                                   int value)
{
  if (playerId == 0)
    return;
  FactionReputation[{playerId, static_cast<uint8_t>(faction)}] =
      std::clamp(value, kMinReputation, kMaxReputation);
}

int UFactionSystem::AdjustReputation(CreatureId playerId, FactionId faction,
                                     int delta)
{
  const int next = std::clamp(GetReputation(playerId, faction) + delta,
                              kMinReputation, kMaxReputation);
  SetReputation(playerId, faction, next);
  return next;
}

int UFactionSystem::GetSettlementReputation(CreatureId playerId,
                                            uint64_t settlementId) const
{
  if (playerId == 0 || settlementId == 0)
    return 0;
  const auto it = SettlementReputation.find({playerId, settlementId});
  return it == SettlementReputation.end() ? 0 : it->second;
}

void UFactionSystem::SetSettlementReputation(CreatureId playerId,
                                             uint64_t settlementId, int value)
{
  if (playerId == 0 || settlementId == 0)
    return;
  SettlementReputation[{playerId, settlementId}] =
      std::clamp(value, kMinReputation, kMaxReputation);
}

int UFactionSystem::AdjustSettlementReputation(CreatureId playerId,
                                               uint64_t settlementId, int delta)
{
  const int next =
      std::clamp(GetSettlementReputation(playerId, settlementId) + delta,
                 kMinReputation, kMaxReputation);
  SetSettlementReputation(playerId, settlementId, next);
  return next;
}

int UFactionSystem::GetEffectiveReputation(CreatureId playerId,
                                           FactionId faction,
                                           uint64_t settlementId) const
{
  const int fRep = GetReputation(playerId, faction);
  if (settlementId == 0)
    return fRep;
  const int sRep = GetSettlementReputation(playerId, settlementId);
  return std::clamp(fRep + sRep, kMinReputation, kMaxReputation);
}

FactionRelation UFactionSystem::GetRelation(FactionId actorFaction,
                                            FactionId otherFaction,
                                            CreatureId playerId,
                                            uint64_t settlementId) const
{
  const FactionRelation base = BaseRelation(actorFaction, otherFaction);
  if (playerId == 0)
    return base;

  const bool actorIsPlayer = actorFaction == FactionId::Player;
  const bool otherIsPlayer = otherFaction == FactionId::Player;
  if (actorIsPlayer == otherIsPlayer)
    return base;

  const FactionId npcFaction = actorIsPlayer ? otherFaction : actorFaction;
  if (npcFaction == FactionId::Villagers || npcFaction == FactionId::Traders)
  {
    const int rep = GetEffectiveReputation(playerId, npcFaction, settlementId);
    if (rep <= kHostileRepThreshold)
      return FactionRelation::Hostile;
    if (rep <= -5)
      return FactionRelation::Wary;
    if (rep >= kAlliedRepThreshold)
      return FactionRelation::Allied;
    return FactionRelation::Friendly;
  }
  return base;
}

bool UFactionSystem::IsHostile(FactionId actorFaction, FactionId otherFaction,
                               CreatureId playerId, uint64_t settlementId,
                               bool otherIsPlayer,
                               bool allowHostileAggro) const
{
  if (otherIsPlayer && !allowHostileAggro)
    return false;
  return GetRelation(actorFaction, otherFaction, playerId, settlementId) ==
         FactionRelation::Hostile;
}

void UFactionSystem::RaiseAlarm(FactionId faction, const glm::vec3 &origin,
                                CreatureId aggressorId, float radius,
                                float durationSec)
{
  if (aggressorId == 0 || durationSec <= 0.f)
    return;
  const float clampedRadius = std::clamp(radius, 8.f, 48.f);
  for (auto &alarm : ActiveAlarms)
  {
    if (alarm.Faction == faction && alarm.AggressorId == aggressorId)
    {
      alarm.Origin = origin;
      alarm.Radius = std::max(alarm.Radius, clampedRadius);
      alarm.RemainingSec = std::max(alarm.RemainingSec, durationSec);
      return;
    }
  }
  if (ActiveAlarms.size() >= 64)
  {
    ActiveAlarms.erase(ActiveAlarms.begin());
  }
  ActiveAlarms.push_back(
      FactionAlarm{faction, origin, aggressorId, clampedRadius, durationSec});
}

std::optional<FactionAlarm>
UFactionSystem::FindActiveAlarm(FactionId faction,
                                const glm::vec3 &listenerPos) const
{
  const FactionAlarm *best = nullptr;
  float bestDistSq = (std::numeric_limits<float>::max)();
  for (const auto &alarm : ActiveAlarms)
  {
    if (alarm.RemainingSec <= 0.f || alarm.AggressorId == 0)
      continue;
    const bool sharesAlert =
        alarm.Faction == faction ||
        (BaseRelation(faction, alarm.Faction) == FactionRelation::Allied);
    if (!sharesAlert)
      continue;
    const glm::vec3 delta = alarm.Origin - listenerPos;
    const float distSq = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
    if (distSq <= alarm.Radius * alarm.Radius && distSq < bestDistSq)
    {
      bestDistSq = distSq;
      best = &alarm;
    }
  }
  if (!best)
    return std::nullopt;
  return *best;
}

void UFactionSystem::Tick(float dt)
{
  if (dt <= 0.f || ActiveAlarms.empty())
    return;
  for (auto &alarm : ActiveAlarms)
    alarm.RemainingSec -= dt;
  ActiveAlarms.erase(
      std::remove_if(ActiveAlarms.begin(), ActiveAlarms.end(),
                     [](const FactionAlarm &a) { return a.RemainingSec <= 0.f; }),
      ActiveAlarms.end());
}

void UFactionSystem::Clear()
{
  FactionReputation.clear();
  SettlementReputation.clear();
  ActiveAlarms.clear();
}

void UFactionSystem::Serialize(nlohmann::json &root) const
{
  nlohmann::json factions = nlohmann::json::object();
  nlohmann::json repArr = nlohmann::json::array();
  for (const auto &[key, value] : FactionReputation)
  {
    if (value == 0)
      continue;
    repArr.push_back({{"player_id", key.PlayerId},
                      {"faction", FactionIdToString(static_cast<FactionId>(key.Faction))},
                      {"value", value}});
  }
  nlohmann::json settleArr = nlohmann::json::array();
  for (const auto &[key, value] : SettlementReputation)
  {
    if (value == 0)
      continue;
    settleArr.push_back({{"player_id", key.PlayerId},
                         {"settlement_id", key.SettlementId},
                         {"value", value}});
  }
  factions["reputation"] = std::move(repArr);
  factions["settlement_reputation"] = std::move(settleArr);
  root["factions"] = std::move(factions);
}

void UFactionSystem::Deserialize(const nlohmann::json &root)
{
  Clear();
  const auto it = root.find("factions");
  if (it == root.end() || !it->is_object())
    return;
  const auto &factions = *it;
  if (const auto repIt = factions.find("reputation");
      repIt != factions.end() && repIt->is_array())
  {
    for (const auto &row : *repIt)
    {
      if (!row.is_object())
        continue;
      const CreatureId pid = row.value("player_id", CreatureId{0});
      const std::string fname = row.value("faction", std::string{});
      const int val = row.value("value", 0);
      if (pid != 0 && !fname.empty())
        SetReputation(pid, ParseFactionId(fname), val);
    }
  }
  if (const auto setIt = factions.find("settlement_reputation");
      setIt != factions.end() && setIt->is_array())
  {
    for (const auto &row : *setIt)
    {
      if (!row.is_object())
        continue;
      const CreatureId pid = row.value("player_id", CreatureId{0});
      const uint64_t sid = row.value("settlement_id", uint64_t{0});
      const int val = row.value("value", 0);
      if (pid != 0 && sid != 0)
        SetSettlementReputation(pid, sid, val);
    }
  }
}

} // namespace cutum
