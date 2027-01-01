#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Factions/FactionTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct FactionAlarm
{
  FactionId Faction{FactionId::Villagers};
  glm::vec3 Origin{0.f};
  CreatureId AggressorId{0};
  float Radius{28.f};
  float RemainingSec{0.f};
};

/// World-owned faction relation, per-player reputation (MP-0 #1 & #2), and
/// regional allied alarm system. Zero global state.
class UFactionSystem
{
public:
  static constexpr int kMinReputation = -100;
  static constexpr int kMaxReputation = 100;
  static constexpr int kHostileRepThreshold = -25;
  static constexpr int kAlliedRepThreshold = 25;

  /// Base static relation between two factions (ignoring player reputation).
  static FactionRelation BaseRelation(FactionId a, FactionId b) noexcept;

  /// Effective relation between `actorFaction` and `otherFaction`, taking into
  /// account per-(playerId, faction/settlement) reputation when one side is
  /// `FactionId::Player`.
  FactionRelation GetRelation(FactionId actorFaction, FactionId otherFaction,
                              CreatureId playerId = 0,
                              uint64_t settlementId = 0) const;

  /// True when `actorFaction` should treat `otherFaction` as hostile,
  /// respecting Peaceful/Creative safety when `otherIsPlayer && !allowHostileAggro`.
  bool IsHostile(FactionId actorFaction, FactionId otherFaction,
                 CreatureId playerId = 0, uint64_t settlementId = 0,
                 bool otherIsPlayer = false,
                 bool allowHostileAggro = true) const;

  /// Per-(playerId, faction) reputation in [-100, +100] (MP-0 #2).
  int GetReputation(CreatureId playerId, FactionId faction) const;
  void SetReputation(CreatureId playerId, FactionId faction, int value);
  int AdjustReputation(CreatureId playerId, FactionId faction, int delta);

  /// Per-(playerId, settlementId) reputation in [-100, +100] (MP-0 #2).
  int GetSettlementReputation(CreatureId playerId, uint64_t settlementId) const;
  void SetSettlementReputation(CreatureId playerId, uint64_t settlementId,
                               int value);
  int AdjustSettlementReputation(CreatureId playerId, uint64_t settlementId,
                                 int delta);

  /// Combined effective reputation for a settlement-affiliated faction.
  int GetEffectiveReputation(CreatureId playerId, FactionId faction,
                             uint64_t settlementId = 0) const;

  /// Raise a temporary allied alarm (24..32 block radius) so nearby allies
  /// converge on an aggressor.
  void RaiseAlarm(FactionId faction, const glm::vec3 &origin,
                  CreatureId aggressorId, float radius = 28.f,
                  float durationSec = 20.f);

  /// Find the nearest active alarm relevant to `faction` (including allied
  /// Villagers<->Traders) whose radius reaches `listenerPos`.
  std::optional<FactionAlarm>
  FindActiveAlarm(FactionId faction, const glm::vec3 &listenerPos) const;

  void Tick(float dt);
  void Clear();

  void Serialize(nlohmann::json &root) const;
  void Deserialize(const nlohmann::json &root);

private:
  struct PlayerFactionKey
  {
    CreatureId PlayerId{0};
    uint8_t Faction{0};
    bool operator==(const PlayerFactionKey &o) const noexcept
    {
      return PlayerId == o.PlayerId && Faction == o.Faction;
    }
  };
  struct PlayerFactionKeyHash
  {
    size_t operator()(const PlayerFactionKey &k) const noexcept
    {
      return static_cast<size_t>((k.PlayerId * 11400714819323198485ULL) ^
                                 k.Faction);
    }
  };

  struct PlayerSettlementKey
  {
    CreatureId PlayerId{0};
    uint64_t SettlementId{0};
    bool operator==(const PlayerSettlementKey &o) const noexcept
    {
      return PlayerId == o.PlayerId && SettlementId == o.SettlementId;
    }
  };
  struct PlayerSettlementKeyHash
  {
    size_t operator()(const PlayerSettlementKey &k) const noexcept
    {
      return static_cast<size_t>((k.PlayerId * 11400714819323198485ULL) ^
                                 (k.SettlementId * 14029467366897019727ULL));
    }
  };

  std::unordered_map<PlayerFactionKey, int, PlayerFactionKeyHash>
      FactionReputation;
  std::unordered_map<PlayerSettlementKey, int, PlayerSettlementKeyHash>
      SettlementReputation;
  std::vector<FactionAlarm> ActiveAlarms;
};

} // namespace cutum
