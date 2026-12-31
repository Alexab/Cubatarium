#ifndef WORLD_ITEM_SYSTEM_H
#define WORLD_ITEM_SYSTEM_H

#include "Game/Inventory/InventoryDomain.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Game/Physics/ThrowMath.h"
#include "World/Lighting/SceneLightSample.h"
#include <functional>
#include <glm/mat4x4.hpp>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UWorld;
class UCreature;
struct PlayerAimRay;

struct WorldItem
{
  int id{0};
  InventoryEntryRef stack;
  uint64_t creatureId{0}, carrierId{0}, throwerId{0}, lastContact{0};
  glm::vec3 position{}, velocity{};
  PhysicalProfile physical;
  float contactCooldown{0.f};
  float age{0.f}, heldTime{0.f}, charge{0.f}, damage{0.f};
  /// Impact speed multiplier fixed at release (ThrowTuning
  /// NormalizeImpactDamage); 1 for anything not thrown.
  float impactSpeedScale{1.f};
  bool flying{false}, arrow{false}, pickupSeparated{true},
      physicalInitialized{false};
  InventoryDomain domain{InventoryDomain::Survival};
  InventoryDomain ActionDomain{InventoryDomain::Survival},
      CarrierDomain{InventoryDomain::Survival};
};

struct WorldItemDrawLight
{
  glm::ivec3 Cell{};
  bool RoundedCellSolid{false};
  SceneLightSample Sample;
};

/// World-owned physical item and carried-entity store. Simulation steps live in
/// UWorldItemPhysics, actor interactions live in UWorldItemActions, and visual
/// submission/culling lives in UWorldItemDrawPass.
class UWorldItemSystem
{
  friend class UWorldItemPhysics;
  friend class UWorldItemActions;

public:
  /// Arrow gravity (unchanged); thrown items use ThrowTuning::ItemGravity.
  static constexpr float Gravity = -20.0f;

  /// Signed gravity for a flying body: arrows keep -20, items -ItemGravity.
  static float FlightGravity(const WorldItem &item)
  {
    const ThrowTuning &t = GetThrowTuning();
    return -(item.arrow ? t.ArrowGravity : t.ItemGravity);
  }

  int Spawn(const glm::vec3 &position, const std::string &itemId, int count,
            bool isBlock, InventoryDomain domain = InventoryDomain::Survival);
  int SpawnStack(glm::vec3 position, InventoryEntryRef stack,
                 InventoryDomain domain = InventoryDomain::Survival,
                 uint64_t thrower = 0);
  void HandleDeath(UWorld &world, UCreature &creature);

  std::optional<InventoryDomain> DamageDomain;

  struct DamageScope
  {
    UWorldItemSystem &System;
    std::optional<InventoryDomain> Previous;

    DamageScope(UWorldItemSystem &system,
                std::optional<InventoryDomain> domain)
        : System(system), Previous(system.DamageDomain)
    {
      System.DamageDomain = domain;
    }

    ~DamageScope() { System.DamageDomain = Previous; }
  };

  void ReconcileOwnership(UWorld &world);
  void ReleaseCarrier(UWorld &world, uint64_t carrier);
  bool ReserveDrops(size_t count);
  bool DropFromActor(UWorld &world, UCreature &actor,
                     const InventoryEntryRef &entry, std::string &reason);
  bool CanActivate() const { return Items.size() < 512; }
  void Tick(UWorld &world, float dt);
  void Clear();
  const std::string &GetFeedback() const { return Feedback; }

  size_t Count() const
  {
    return Items.size() + Pending.size() + Dormant.size();
  }
  const std::vector<WorldItem> &GetActiveItems() const { return Items; }
  const std::vector<WorldItem> &GetDormantItems() const { return Dormant; }
  const std::vector<WorldItem> &GetPendingItems() const { return Pending; }

  /// Potential loose-item draw consumers, including sleeping saved bodies.
  /// Read-only: callers must not mutate item storage from this callback.
  void ForEachRenderItemMotion(
      const std::function<void(glm::vec3, glm::vec3, float)> &visit) const;

  std::vector<WorldItem> GetItems() const
  {
    auto rows = Items;
    rows.insert(rows.end(), Dormant.begin(), Dormant.end());
    rows.insert(rows.end(), Pending.begin(), Pending.end());
    return rows;
  }

  PhysicalProfile Profile(const UWorld &world,
                          const InventoryEntryRef &stack) const;
  PhysicalProfile Profile(const UWorld &world, const UCreature &creature) const;

  bool Grab(UWorld &world, UCreature &actor, glm::vec3 eye, glm::vec3 direction,
            std::string &reason);
  /// Grab along the shared aim ray; GrabReach is measured from `ray.Eye`.
  bool Grab(UWorld &world, UCreature &actor, const PlayerAimRay &ray,
            std::string &reason);
  bool CanThrow(UWorld &world, const InventoryEntryRef &entry,
                std::string &reason) const;
  bool BeginThrow(UWorld &world, UCreature &actor, std::string &reason);
  bool Release(UWorld &world, UCreature &actor, glm::vec3 direction,
               bool gentle = false);
  void CancelCharge(UCreature &actor);
  void SetThrowCharge(UCreature &actor, float charge);
  bool HasCargo(uint64_t carrier) const;
  bool FireArrow(UWorld &world, UCreature &actor, glm::vec3 eye,
                 glm::vec3 direction, float charge);

  void Serialize(nlohmann::json &root) const;
  void Deserialize(const nlohmann::json &root);

  static nlohmann::json SerializeBody(const WorldItem &item);
  static std::string PickupDisplayName(const UWorld &world,
                                       const InventoryEntryRef &stack);

private:
  int Add(WorldItem item);

  std::vector<WorldItem> Items;
  std::vector<WorldItem> Pending;
  std::vector<WorldItem> Dormant;
  nlohmann::json PhysicalRecovery = nlohmann::json::array();
  std::unordered_set<uint64_t> Deaths;
  int NextId{1};
  std::string Feedback;
  float FeedbackTime{0.f};
  float SleepProbeClock{0.f};
  float Accumulator{0.f};
  float MaxTargetSpeed{0.f};
  bool Ticking{false};
  bool DormantDirty{true};
};

} // namespace cutum

#endif
