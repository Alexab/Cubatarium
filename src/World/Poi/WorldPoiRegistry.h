#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Factions/FactionTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UWorld;

enum class PoiKind : uint8_t
{
  Village = 0,
  FishingDock = 1,
  HunterLodge = 2,
  LumberCamp = 3,
  QuarryCamp = 4,
  BanditCamp = 5
};

const char *PoiKindToString(PoiKind kind) noexcept;
std::optional<PoiKind> PoiKindFromString(const std::string &name) noexcept;

struct PoiSlot
{
  std::string RoleId;
  glm::vec3 SpawnPos{0.f};
  glm::vec3 HomePos{0.f};
  glm::vec3 WorkPos{0.f};
  std::optional<glm::vec3> BedPos;
  CreatureId AssignedCreatureId{0};
  float RespawnCooldownSec{0.f};
  uint64_t Seed{0};
};

struct WorldPoiRecord
{
  uint64_t Id{0};
  PoiKind Kind{PoiKind::Village};
  std::string Name;
  glm::ivec3 Anchor{0};
  int RadiusBlocks{24};
  FactionId Faction{FactionId::Villagers};
  std::vector<glm::ivec3> BedBlocks;
  std::vector<glm::ivec3> ChestBlocks;
  std::vector<glm::ivec3> CampfireBlocks;
  std::vector<glm::vec3> PatrolPoints;
  std::vector<PoiSlot> Slots;
  bool Built{false};
};

/// World-owned settlement & POI registry (MP-0 #1 & #3).
/// Tracks deterministic procedural settlements, resident role slots, beds,
/// chests, campfires, patrol routes, and replenishment timers.
class UWorldPoiRegistry
{
public:
  static constexpr int kSettlementCellBlocks = 256;
  static constexpr float kMinBanditDistanceFromSpawn = 120.f;

  static uint64_t ComputePoiId(PoiKind kind, const glm::ivec3 &anchor) noexcept;
  static std::string GeneratePoiName(PoiKind kind, uint64_t seed);
  /// Returns the deterministic `(wx, 0, wz)` anchor for macro-cell `(cellX, cellZ)`
  /// when that cell rolls a POI, or nullopt when the cell has no POI.
  static std::optional<glm::ivec3>
  ComputeCellAnchorXZ(uint32_t worldSeed, int cellX, int cellZ) noexcept;

  /// Deterministically plans a settlement layout for macro-cell (cellX, cellZ)
  /// using Fnv1a64 (MP-0 #3). Returns nullopt if the cell has no POI or fails
  /// safety constraints (e.g. BanditCamp < 120 blocks from spawn).
  static std::optional<WorldPoiRecord>
  PlanProceduralPoiForCell(uint32_t worldSeed, int cellX, int cellZ,
                           int surfaceY, const std::string &biomeId,
                           int seaLevel = 62);

  /// Builds an explicit settlement record centered at `anchor` with standard
  /// role slots, beds, chests, campfires, and patrol waypoints.
  static WorldPoiRecord CreatePoiTemplate(PoiKind kind,
                                          const glm::ivec3 &anchor,
                                          uint64_t seed);

  /// Places the settlement's Phase 4 enterable prefabs into `world` and
  /// registers its beds, supply chests, and campfires in `BlockStates`.
  static bool BuildSettlementInWorld(UWorld &world, WorldPoiRecord &poi);

  uint64_t RegisterPoi(WorldPoiRecord poi);
  WorldPoiRecord *FindPoi(uint64_t poiId) noexcept;
  const WorldPoiRecord *FindPoi(uint64_t poiId) const noexcept;
  const WorldPoiRecord *FindNearestPoi(const glm::vec3 &pos,
                                       std::optional<PoiKind> kind = std::nullopt,
                                       float maxRadius = 10000.f) const noexcept;
  bool HasPoiInCell(int cellX, int cellZ) const noexcept;
  /// True when `pos` falls inside any registered POI building footprint
  /// (prevents woodcutters/miners from dismantling settlement structures).
  bool IsInsideAnyBuildingFootprint(const glm::ivec3 &pos) const noexcept;
  std::optional<glm::ivec3>
  FindNearestChestForSettlement(uint64_t poiId,
                                const glm::vec3 &fromPos) const noexcept;

  void ReleaseCreature(CreatureId creatureId);
  void MarkCreatureKilled(CreatureId creatureId,
                          float respawnCooldownSec = 300.f);
  void Tick(float dt);
  void Clear();

  const std::vector<WorldPoiRecord> &GetPois() const noexcept { return Pois; }
  std::vector<WorldPoiRecord> &GetPoisMutable() noexcept { return Pois; }
  size_t Count() const noexcept { return Pois.size(); }

  void Serialize(nlohmann::json &root) const;
  void Deserialize(const nlohmann::json &root);

private:
  std::vector<WorldPoiRecord> Pois;
  std::unordered_map<uint64_t, size_t> IndexById;
};

} // namespace cutum
