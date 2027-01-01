#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Core/HumanAppearance.h"
#include "Creatures/Core/NpcProfile.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace cutum
{

class UWorld;

struct DormantBotRecord
{
  CreatureId OriginalId{0};
  std::string TypeId{"bot"};
  std::string SkinId;
  HumanAppearance Appearance;
  NpcProfile Profile;
  CreatureSpawnSource SpawnSource{CreatureSpawnSource::Settlement};
  glm::vec3 LastBodyOrigin{0.f};
  float Yaw{0.f};
  float Health{20.f};
  float MaxHealth{20.f};
  float Satiety{100.f};
  float Thirst{100.f};
  float Fatigue{0.f};
  nlohmann::json InventoryJson;
  float OffloadedAtDayTime{0.f};
};

/// World-owned Chunk-Dormant store for out-of-range scenario bots (MP-0 #1 & #5).
/// Offloads bots farther than kOffloadDistanceBlocks from ALL live player anchors
/// and restores them with time-of-day schedule catch-up when ANY player enters
/// kRestoreDistanceBlocks.
class UChunkDormantBotStore
{
public:
  static constexpr float kOffloadDistanceBlocks = 160.f;
  static constexpr float kRestoreDistanceBlocks = 144.f;

  /// Pure distance helper evaluating nearest anchor across all players (MP-0 #5).
  static float MinDistanceXZToAnyAnchor(
      const glm::vec3 &pos, const std::vector<glm::vec3> &playerAnchors) noexcept;

  /// Computes restored position based on current normalized day time (0..1):
  /// night -> BedPos/HomePos, daytime work -> WorkPos, fallback -> LastBodyOrigin.
  static glm::vec3 ComputeScheduleCatchUpPosition(
      const DormantBotRecord &rec, float timeOfDayNormalized) noexcept;

  /// Pure offload decision predicate (for deterministic unit tests and runtime).
  static bool ShouldOffload(const glm::vec3 &botPos,
                            const std::vector<glm::vec3> &playerAnchors) noexcept;

  /// Pure restore decision predicate (hysteresis <= 144 blocks from ANY player).
  static bool ShouldRestore(const glm::vec3 &botPos,
                            const std::vector<glm::vec3> &playerAnchors) noexcept;

  void AddDormantRecord(DormantBotRecord rec);
  /// Runs offload + restore against live `world` using all active player anchors.
  void EvaluateOffloadAndRestore(UWorld &world,
                                 const std::vector<glm::vec3> &playerAnchors,
                                 float timeOfDayNormalized);

  const std::vector<DormantBotRecord> &GetRecords() const noexcept
  {
    return Records;
  }
  size_t Count() const noexcept { return Records.size(); }
  void Clear() { Records.clear(); }

  void Serialize(nlohmann::json &root) const;
  void Deserialize(const nlohmann::json &root);

private:
  std::vector<DormantBotRecord> Records;
};

} // namespace cutum
