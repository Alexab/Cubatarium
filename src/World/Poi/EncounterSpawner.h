#pragma once

#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace cutum
{

class UWorld;

enum class EncounterKind : uint8_t
{
  WanderingTrader = 0,
  LoneHunter = 1,
  BanditPatrol = 2
};

/// World-owned dynamic encounter & POI resident spawner (MP-0 #1 & #5).
/// Always evaluates distances against ALL live player anchors.
class UEncounterSpawner
{
public:
  static constexpr float kPoiActivationRadiusBlocks = 144.f;
  static constexpr float kEncounterMinDistBlocks = 36.f;
  static constexpr float kEncounterMaxDistBlocks = 64.f;
  static constexpr float kMinBanditPatrolFromSpawn = 120.f;
  static constexpr float kTickIntervalSec = 4.0f;
  static constexpr float kEncounterCooldownSec = 90.0f;

  /// Pure helper selecting an encounter kind respecting spawn distance and
  /// Peaceful safety.
  static EncounterKind ChooseEncounterKind(uint64_t roll,
                                           const glm::vec3 &anchor,
                                           bool allowHostiles) noexcept
  {
    const float distFromSpawn =
        std::sqrt(anchor.x * anchor.x + anchor.z * anchor.z);
    const bool canBandit =
        allowHostiles && distFromSpawn >= kMinBanditPatrolFromSpawn;
    const uint64_t bucket = roll % 10;
    if (bucket < 4)
      return EncounterKind::WanderingTrader;
    if (bucket < 7 || !canBandit)
      return EncounterKind::LoneHunter;
    return EncounterKind::BanditPatrol;
  }

  /// Gathers all live player anchors in `world` (MP-0 #5 multi-player safe).
  static std::vector<glm::vec3> CollectPlayerAnchors(const UWorld &world);

  /// Evaluates procedural POI discovery (when `EnableSettlements == true`),
  /// POI resident filling, Chunk-Dormant offload/restore, and periodic dynamic
  /// encounters.
  void Tick(UWorld &world, float dt);

  /// Immediately populates empty ready slots for a specific POI.
  int PopulatePoiResidents(UWorld &world, uint64_t poiId);

  /// Immediately spawns one encounter near `anchor`.
  int SpawnEncounterNear(UWorld &world, const glm::vec3 &anchor,
                         EncounterKind kind, uint64_t seed);

  void Reset(uint64_t seed = 0xB075EEDULL);

private:
  float TickAccumulator{0.f};
  float EncounterCooldown{30.f};
  uint64_t RngState{0xB075EEDULL};
};

} // namespace cutum
