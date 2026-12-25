#ifndef CREATURE_H
#define CREATURE_H

#include "Creatures/Core/HumanAppearance.h"
#include "Items/ItemActionPulse.h"
#include "Pose/HumanMotionTypes.h"

#include "Creatures/Bonds/CreatureBond.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureIntent.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Influence/InfluenceTypes.h"
#include "Creatures/Influence/StatusEffectTypes.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Stats/CreatureAttributes.h"
#include "Creatures/Stats/CreatureVitals.h"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cutum
{

class UWorld;
class IUCreatureVisual;
struct CreatureDefinition;

class UCreature
{
public:
  UCreature(CreatureId Id, std::string typeId, glm::vec3 bodyOrigin,
            glm::vec3 eyeOffset);
  virtual ~UCreature();

  bool ExternalMotion{false};
  int CarryHandCount{0};
  float ThrowCharge{0.f};
  float BowCharge{0.f};
  ItemActionPulse
      ItemAction;          // Transient successful-use visual, never serialized.
  ItemUseProgress ItemUse; // Transient hold; controller owns duration/cancel.
  uint64_t ItemVisualSelection() const
  {
    return uint64_t(GetInventory().GetActiveBarIndex() * 10 +
                    GetInventory().GetActiveSlotIndex()) |
           (uint64_t(GetInventory().IsCreative()) << 32);
  }
  float ActiveItemUsePhase() const
  {
    const auto *e = GetInventory().GetActiveEntryRef();
    if (!e || e->empty || e->broken || CarryHandCount > 0)
      return 0.f;
    const auto selection = ItemVisualSelection();
    const float held = ItemUse.Phase(e->Id, e->instanceId, selection);
    return held > 0 ? held : ItemAction.Phase(e->Id, e->instanceId, selection);
  }
  mutable HumanMotionState HumanMotion; // Transient; never serialized.
  void SetHumanMotionFacts(glm::vec3 velocity, bool swimming,
                           const UWorld *world, float dt);
  CreatureId GetId() const { return Id; }
  const std::string &GetTypeId() const { return TypeId; }
  CreatureSpawnSource GetSpawnSource() const { return SpawnSource; }
  void SetSpawnSource(CreatureSpawnSource source) { SpawnSource = source; }
  const std::string &GetSkinId() const { return SkinId; }
  void SetSkinId(const std::string &Id) { SkinId = Id; }
  glm::vec3 GetBodyOrigin() const { return BodyOrigin; }
  void SetBodyOrigin(const glm::vec3 &v) { BodyOrigin = v; }
  glm::vec3 GetEyeOffset() const { return EyeOffset; }
  /// Feet on ground (collision / rig root). Same as body origin.
  glm::vec3 GetFeetPosition() const { return BodyOrigin; }
  glm::vec3 GetEyePosition() const;
  /// Eye used by locomotion (feet + view eye height when grounded).
  glm::vec3 GetLocomotionEye() const;
  float GetYaw() const { return Yaw; }
  float GetPitch() const { return Pitch; }
  float GetModelYawOffsetDeg() const { return ModelYawOffsetDeg; }
  void SetModelYawOffsetDeg(float degrees) { ModelYawOffsetDeg = degrees; }
  void SetOrientation(float yaw, float pitch);

  const CreatureBoundsState &GetBounds() const { return Bounds; }
  CreatureBoundsState &GetBoundsMutable() { return Bounds; }
  /// The young: box, eye height and model are this much of the species' own.
  float GetBodyScale() const { return BodyScale; }
  void SetBodyScale(const CreatureDefinition &def, float scale);
  void SyncBoundsFromStance();
  void SyncFeetFromLocomotion(const UWorld &world,
                              glm::vec3 &eyeAfterLocomotion);

  /// The one size creature collision uses (rest size, turned with the body);
  /// diagnostics and probes about collision must read this, not
  /// Bounds.currentSizeBlocks (the stance-blended visual size).
  const glm::vec3 &GetCollisionSize() const
  {
    return Bounds.profile.restSizeBlocks;
  }
  CollisionVolume GetCollisionVolume() const;
  UCreatureLocomotionController &GetLocomotion() { return Locomotion; }
  const UCreatureLocomotionController &GetLocomotion() const
  {
    return Locomotion;
  }
  UCreatureInventory &GetInventory() { return Inventory; }
  const UCreatureInventory &GetInventory() const { return Inventory; }

  CreatureVitals &GetVitals() { return Vitals; }
  const CreatureVitals &GetVitals() const { return Vitals; }
  CreatureAttributes &GetAttributes() { return Attributes; }
  const CreatureAttributes &GetAttributes() const { return Attributes; }
  void ApplyStatsFromDefinition(const CreatureDefinition &def);
  bool NeedsNeedsTick() const { return NeedsTick; }
  void SetNeedsNeedsTick(bool v) { NeedsTick = v; }

  ArmorGroups &GetArmorGroups() { return Armor; }
  /// Total includes equipped armor contributions (pre-aggregated in
  /// CreatureInventory) plus offhand shield armor_groups. By value: the old
  /// const overload aggregated into a mutable cache member (audit 5.3).
  ArmorGroups GetArmorGroups() const;
  int GetArmorRating(const std::string &group) const;
  void SetArmorGroups(const ArmorGroups &g) { Armor = g; }
  /// -1 = use strength formula for bare-hand fleshy damage.
  int GetBareHandFleshyOverride() const { return BareHandFleshyOverride; }
  float GetBareHandIntervalOverride() const { return BareHandIntervalOverride; }

  float GetTimeSinceLastInfluenceSec() const
  {
    return TimeSinceLastInfluenceSec;
  }
  void AdvanceInfluenceCooldown(float dt)
  {
    TimeSinceLastInfluenceSec += std::max(0.f, dt);
  }
  void ResetInfluenceCooldown() { TimeSinceLastInfluenceSec = 0.f; }

  /// Body time owed from frames where the step was put off (out of view),
  /// plus this frame's.
  float TakeStepTime(float dt)
  {
    const float step = DeferredStepSec + std::max(0.f, dt);
    DeferredStepSec = 0.f;
    return step;
  }
  void DeferStepTime(float sec) { DeferredStepSec = std::max(0.f, sec); }
  /// Zero until `interval` has gathered, then all of the gathered time. The
  /// start is spread by id, so a herd is not probed on one frame.
  float TakeExposureTime(float dt, float interval)
  {
    if (ExposureSec < 0.f)
    {
      ExposureSec = interval * static_cast<float>(Id % 16) / 16.f;
    }
    ExposureSec += std::max(0.f, dt);
    if (ExposureSec < interval)
    {
      return 0.f;
    }
    return std::exchange(ExposureSec, 0.f);
  }

  CreatureBond &GetBond() { return Bond; }
  const CreatureBond &GetBond() const { return Bond; }

  bool IsBlocking() const { return Blocking; }
  void SetBlocking(bool v) { Blocking = v; }

  void AddHitFlash(float strength)
  {
    HitFlash01 = std::min(1.f, HitFlash01 + std::max(0.f, strength));
  }
  float GetHitFlash01() const { return HitFlash01; }
  void TickHitFlash(float dt)
  {
    HitFlash01 = std::max(0.f, HitFlash01 - dt * 4.f);
  }

  void NotifyDamaged(CreatureId attacker = 0)
  {
    HealthBarVisibleSec = 2.f;
    if (attacker != 0)
    {
      LastAttackerId = attacker;
      DamageMemorySec = 8.f;
    }
  }
  void TickHealthBar(float dt)
  {
    HealthBarVisibleSec =
        std::max(0.f, HealthBarVisibleSec - std::max(0.f, dt));
    DamageMemorySec = std::max(0.f, DamageMemorySec - std::max(0.f, dt));
  }
  float GetHealthBarVisibleSec() const { return HealthBarVisibleSec; }
  /// Recent attacker for AI reactions (flee / aggro); valid while
  /// GetDamageMemorySec() > 0.
  CreatureId GetLastAttackerId() const { return LastAttackerId; }
  float GetDamageMemorySec() const { return DamageMemorySec; }

  std::vector<StatusEffectInstance> &GetStatusEffects()
  {
    return StatusEffects;
  }
  const std::vector<StatusEffectInstance> &GetStatusEffects() const
  {
    return StatusEffects;
  }

  CreatureIntent GetIntent() const { return Intent; }
  void SetIntent(const CreatureIntent &intent) { Intent = intent; }
  void ClearIntent() { Intent = CreatureIntent{}; }

  LocomotionState GetLocomotionState() const { return LocomotionFacts.state; }
  const CreatureLocomotionFacts &GetLocomotionFacts() const
  {
    return LocomotionFacts;
  }
  /// Audio footstep tracking (phase crossings / landing), updated by the
  /// world tick after locomotion facts rebuild.
  CreatureFootstepAudioState &GetFootstepAudioState()
  {
    return FootstepAudioState;
  }
  CreatureMovementMode GetMovementMode() const { return Locomotion.GetMode(); }
  LocomotionArchetype GetLocomotionArchetype() const
  {
    return LocomotionArchetype;
  }
  void SetLocomotionArchetype(LocomotionArchetype archetype)
  {
    LocomotionArchetype = archetype;
  }
  void SetWalkCycleHz(float hz) { WalkCycleHz = hz; }
  /// Not simulated this frame (terrain chunk unloaded): present standing.
  void SettleFrozenLocomotion()
  {
    SettleFrozenLocomotionFacts(LocomotionFacts);
  }
  void RebuildLocomotionFacts(const CreatureLocomotionRawInput &input,
                              const CreatureLocomotionCapabilities &caps,
                              const UWorld *world = nullptr);
  void RebuildLocomotionFactsFromController(
      const UCreatureLocomotionController &controller,
      const CreatureLocomotionCapabilities &caps, float dt,
      float horizontalSpeedOverride = -1.0f, const UWorld *world = nullptr);

  /// Role flags (audit 5.2: the ICreatureRoleHandler strategy layer stored
  /// nothing but copies of these two bits and is gone).
  bool IsPlayerCharacter() const { return PlayerCharacter; }
  void SetPlayerCharacter(bool v);
  bool IsPossessed() const { return Possessed; }
  void SetPossessed(bool v);

  virtual bool IsPlayer() const { return PlayerCharacter; }

  virtual void ExecuteIntent(UWorld &world, float dt);

  // ExecuteIntent stages (audit 4.2): idle fast path, mode switch, wish
  // shaping, motor step, post-move habitat gate with recovery, idle fluid
  // sink, travel-facing yaw, facts/diagnostics finish.
  bool TryIdleIntentFastPath(UWorld &world, float dt,
                             const glm::vec3 &bodyOriginBefore,
                             CreatureHabitat habitat, bool airMobility);
  void UpdateMovementModeForHabitat(CreatureHabitat habitat, bool airMobility);
  void ShapeMovementWishAndSpeed(const UWorld &world, CreatureHabitat habitat,
                                 bool airMobility, glm::vec3 &wish,
                                 float &speed);
  void RunMotorStep(UWorld &world, glm::vec3 &eye,
                    const CreatureInput &verticalInput, const glm::vec3 &wish,
                    float speed, float dt);
  void
  EnforceHabitatAfterMove(UWorld &world, CreatureHabitat habitat,
                          const glm::vec3 &bodyOriginBefore,
                          const UCreatureLocomotionController &locomotionBefore,
                          const glm::vec3 &diagIntentDir, float diagIntentSpeed,
                          const glm::vec3 &wish);
  void ApplyIdleFluidSink(UWorld &world, CreatureHabitat habitat,
                          const glm::vec3 &wish, float dt,
                          const CreatureInput &verticalInput);
  void FaceTravelDirection(const glm::vec3 &bodyOriginBefore,
                           const glm::vec3 &wish);
  /// Turn the collision box with the body in 90-degree steps (long bodies
  /// only); the swap waits until the turned box fits where the body stands.
  void UpdateFootprintOrientation(const UWorld &world);
  void SwapFootprintSizes();
  bool IsFootprintSwapped() const { return FootprintSwapped; }
  /// Restore the persisted footprint orientation at load (see
  /// UpdateFootprintOrientation; the runtime path re-derives it from yaw).
  void ApplyFootprintSwapForLoad(bool swapped);
  void FinishIntentFrame(UWorld &world, float dt,
                         const glm::vec3 &bodyOriginBefore,
                         const glm::vec3 &diagIntentDir, float diagIntentSpeed);

  IUCreatureVisual *GetVisual() { return Visual.get(); }
  const IUCreatureVisual *GetVisual() const { return Visual.get(); }
  void SetVisual(std::unique_ptr<IUCreatureVisual> visual);

  void SetCapabilities(const CreatureLocomotionCapabilities &caps)
  {
    Locomotion.SetCapabilities(caps);
  }

  const HumanAppearance &GetHumanAppearance() const { return HumanLook; }
  void SetHumanAppearance(HumanAppearance value)
  {
    value.Normalize();
    HumanLook = std::move(value);
  }

protected:
  const ArmorGroups *GetActiveOffhandArmor() const;
  HumanAppearance HumanLook;
  CreatureId Id;
  std::string TypeId;
  CreatureSpawnSource SpawnSource{CreatureSpawnSource::CreativeManual};
  std::string SkinId;
  glm::vec3 BodyOrigin;
  glm::vec3 EyeOffset;
  float Yaw{0.0f};
  float Pitch{0.0f};
  float ModelYawOffsetDeg{0.0f};
  CreatureBoundsState Bounds;
  float BodyScale{1.f};
  bool FootprintSwapped{false};
  /// Swim-up "jump" sent last frame (amphibious): re-pressed every other
  /// frame on the bottom / at the bank, where only a press makes a jump.
  bool SwimUpHeldLastFrame{false};
  UCreatureLocomotionController Locomotion;
  UCreatureInventory Inventory;
  CreatureVitals Vitals{};
  CreatureAttributes Attributes{};
  ArmorGroups Armor{ArmorGroups::DefaultFleshy()};
  int BareHandFleshyOverride{-1};
  float BareHandIntervalOverride{-1.f};
  float TimeSinceLastInfluenceSec{1000.f};
  float HitFlash01{0.f};
  float HealthBarVisibleSec{0.f};
  CreatureId LastAttackerId{0};
  float DamageMemorySec{0.f};
  float DeferredStepSec{0.f};
  float ExposureSec{-1.f};
  CreatureBond Bond;
  bool Blocking{false};
  std::vector<StatusEffectInstance> StatusEffects;
  bool NeedsTick{false};
  CreatureIntent Intent{};
  bool PlayerCharacter{false};
  bool Possessed{false};
  std::unique_ptr<IUCreatureVisual> Visual;
  LocomotionArchetype LocomotionArchetype{
      LocomotionArchetype::TerrestrialBiped};
  CreatureLocomotionFacts LocomotionFacts{};
  /// Audio footstep tracking state; accessed via GetFootstepAudioState().
  CreatureFootstepAudioState FootstepAudioState{};
  glm::vec3 LastBodyOrigin{0.0f};
  float WalkCycleHz{2.0f};
};

} // namespace cutum

#endif
