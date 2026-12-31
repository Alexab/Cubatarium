#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureFacing.h"
#include "Creatures/Core/CreatureFeetSnap.h"
#include "Creatures/Core/CreatureIntentExecutor.h"
#include "Creatures/Core/IUCreatureWorldQuery.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Locomotion/CreatureMotor.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/FluidColumnSurfaceQuery.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace cutum
{

namespace
{

/// Highest ground under the body footprint (center, edges and corners) at or
/// below referenceFeetY + 0.25. Matches HasBodySupport: a body wider than a
/// hole rests on its rim, so the center column alone snapped it down into
/// the hole and left it embedded in the rim.
std::optional<float> QueryFootprintGroundFeetY(const UWorld &world,
                                               const glm::vec3 &bodyOrigin,
                                               const glm::vec3 &sizeBlocks,
                                               float referenceFeetY)
{
  const float hx = std::max(0.0f, sizeBlocks.x * 0.5f - 0.05f);
  const float hz = std::max(0.0f, sizeBlocks.z * 0.5f - 0.05f);
  std::optional<float> best;
  for (const float dx : {0.0f, -hx, hx})
  {
    for (const float dz : {0.0f, -hz, hz})
    {
      if (const std::optional<float> groundY = world.QueryGroundFeetYUnder(
              WorldCoordToBlockIndex(bodyOrigin.x + dx),
              WorldCoordToBlockIndex(bodyOrigin.z + dz), referenceFeetY))
      {
        if (!best || *groundY > *best)
        {
          best = groundY;
        }
      }
    }
  }
  return best;
}

} // namespace

const ArmorGroups *UCreature::GetActiveOffhandArmor() const
{
  const auto &offhand = Inventory.GetEquippedOffhand();
  return CarryHandCount == 0 && BowCharge <= 0 && !offhand.empty &&
                 !offhand.broken && offhand.kind == InventoryEntryKind::Item
             ? &Inventory.GetOffhandArmorGroups() : nullptr;
}

namespace
{
int ApplyEquippedArmorRating(int base, int equipment)
{
  return base * equipment / 100;
}

int ApplyOffhandArmorRating(int base, int equipment)
{
  return base * (100 - std::clamp(equipment, 0, 100)) / 100;
}
}

ArmorGroups UCreature::GetArmorGroups() const
{
  ArmorGroups total = Armor;
  for (const auto &rating : Inventory.GetEquippedArmorGroups().Ratings)
    total.Ratings[rating.first] = ApplyEquippedArmorRating(total.Get(rating.first), rating.second);
  if (const auto *offhand = GetActiveOffhandArmor())
    for (const auto &rating : offhand->Ratings)
      total.Ratings[rating.first] = ApplyOffhandArmorRating(total.Get(rating.first), rating.second);
  return total;
}

int UCreature::GetArmorRating(const std::string &group) const
{
  int value = Armor.Get(group);
  const auto &equipped = Inventory.GetEquippedArmorGroups().Ratings;
  if (const auto it = equipped.find(group); it != equipped.end())
    value = ApplyEquippedArmorRating(value, it->second);
  if (const auto *offhand = GetActiveOffhandArmor())
    if (const auto it = offhand->Ratings.find(group); it != offhand->Ratings.end())
      value = ApplyOffhandArmorRating(value, it->second);
  return value;
}

UCreature::UCreature(CreatureId Id, std::string typeId, glm::vec3 bodyOrigin,
                     glm::vec3 eyeOffset)
    : Id(Id), TypeId(std::move(typeId)), BodyOrigin(bodyOrigin),
      EyeOffset(eyeOffset)
{
  Bounds.profile.restSizeBlocks = glm::vec3(0.6f, 1.8f, 0.6f);
  Bounds.profile.minSizeBlocks = glm::vec3(0.6f, 1.5f, 0.6f);
  Bounds.profile.maxSizeBlocks = glm::vec3(0.6f, 1.8f, 0.6f);
  Bounds.currentSizeBlocks = Bounds.profile.restSizeBlocks;
  Locomotion.Reset();
  LastBodyOrigin = BodyOrigin;
}

UCreature::~UCreature() = default;

void UCreature::SetPlayerCharacter(bool v) { PlayerCharacter = v; }

void UCreature::SetPossessed(bool v) { Possessed = v; }

void UCreature::ApplyStatsFromDefinition(const CreatureDefinition &def)
{
  Vitals = def.stats.vitalsTemplate;
  Attributes = def.stats.attributes;
  NeedsTick = def.stats.needsTick;
  Armor = def.stats.armorGroups;
  BareHandFleshyOverride =
      def.stats.bareHand.hasOverride ? def.stats.bareHand.fleshyDamage : -1;
  BareHandIntervalOverride = def.stats.bareHand.hasOverride
                                 ? def.stats.bareHand.fullPunchInterval
                                 : -1.f;
  Attributes.ClampAll();
  Vitals.FillFull();
}

void UCreature::SetVisual(std::unique_ptr<IUCreatureVisual> visual)
{
  Visual = std::move(visual);
}

glm::vec3 UCreature::GetEyePosition() const { return GetLocomotionEye(); }

glm::vec3 UCreature::GetLocomotionEye() const
{
  return glm::vec3(BodyOrigin.x, BodyOrigin.y + Locomotion.GetViewEyeHeight(),
                   BodyOrigin.z);
}

void UCreature::SetOrientation(float yaw, float pitch)
{
  Yaw = yaw;
  Pitch = pitch;
}

void UCreature::SetBodyScale(const CreatureDefinition &def, float scale)
{
  BodyScale = scale;
  Bounds.profile.restSizeBlocks = def.bounds.restSizeBlocks * scale;
  Bounds.profile.minSizeBlocks = def.bounds.minSizeBlocks * scale;
  Bounds.profile.maxSizeBlocks = def.bounds.maxSizeBlocks * scale;
  EyeOffset.y = def.eyeHeight * scale;
  if (FootprintSwapped)
  {
    FootprintSwapped = false;
    SwapFootprintSizes();
  }
  SyncBoundsFromStance();
}

void UCreature::SyncBoundsFromStance()
{
  Bounds = LerpBoundsStance(Bounds, Locomotion.GetStanceBlend());
  Locomotion.SetCollisionProfile(Bounds.profile.restSizeBlocks, EyeOffset.y);
}

CollisionVolume UCreature::GetCollisionVolume() const
{
  return CollisionVolumeFromBody(BodyOrigin, GetCollisionSize());
}

void UCreature::SyncFeetFromLocomotion(const UWorld &world,
                                       glm::vec3 &eyeAfterLocomotion)
{
  BodyOrigin.x = eyeAfterLocomotion.x;
  BodyOrigin.z = eyeAfterLocomotion.z;

  // A free swimmer passes over the bottom; pulling its "feet" down to it
  // dropped fish a whole block at a time and kept them there.
  const bool freeSwim = Locomotion.IsSwimming() &&
                        Locomotion.GetCapabilities().neutralBuoyancy;
  const bool walking = Locomotion.GetMode() == CreatureMovementMode::Walking;
  if (walking && !freeSwim && !Locomotion.IsHopping())
  {
    const float refFeetY = FeetYFromEye(eyeAfterLocomotion, EyeOffset.y);
    const float maxSnap =
        std::max(0.25f, Locomotion.GetCapabilities().jumpHeightBlocks);
    if (const std::optional<float> groundY = QueryFootprintGroundFeetY(
            world, BodyOrigin, Bounds.profile.restSizeBlocks, refFeetY))
    {
      const bool anchoredGround =
          Locomotion.IsFeetAnchored() && Locomotion.IsOnGround();
      const bool clearAtGround =
          !world.CheckBlockCollisionVolume(CollisionVolumeFromBody(
              glm::vec3(BodyOrigin.x, *groundY, BodyOrigin.z),
              Bounds.profile.restSizeBlocks));
      if (ShouldSnapFeetToGround(refFeetY, *groundY, maxSnap, anchoredGround,
                                 clearAtGround))
      {
        BodyOrigin.y = *groundY;
        eyeAfterLocomotion.y = BodyOrigin.y + Locomotion.GetViewEyeHeight();
        Locomotion.SyncFeetAnchorFromView(*groundY, true);
        return;
      }
    }
  }

  BodyOrigin.y = FeetYFromEye(eyeAfterLocomotion, EyeOffset.y);
  if (Locomotion.IsFeetAnchored())
  {
    Locomotion.SyncFeetAnchorFromView(BodyOrigin.y, true);
  }
}

void UCreature::RebuildLocomotionFacts(
    const CreatureLocomotionRawInput &input,
    const CreatureLocomotionCapabilities &caps, const UWorld *world)
{
  const float prevPhase = LocomotionFacts.animPhase;
  CreatureLocomotionFacts raw;
  FillTerrestrialRawFacts(raw, input, LocomotionArchetype, Yaw, Pitch);
  if (LocomotionArchetype == LocomotionArchetype::Aquatic && input.dt > 1e-6f)
  {
    const glm::vec3 delta = input.bodyOriginAfter - input.bodyOriginBefore;
    raw.horizontalSpeed = glm::length(delta) / input.dt;
  }
  raw.animPhase = prevPhase;
  if (Intent.lookAtWeight > 0.0f)
  {
    raw.lookAtWorld = Intent.lookAtWorld;
    raw.lookAtWeight = Intent.lookAtWeight;
  }
  if (world)
  {
    ApplyEnvironmentLocomotionFacts(*world, BodyOrigin,
                                    Bounds.profile.restSizeBlocks, raw);
    // Amphibious: land uses terrestrial archetype; in fluid present as aquatic.
    if (raw.inFluid)
    {
      if (const CreatureDefinition *def = world->GetCreatureDefinition(TypeId))
      {
        if (def->habitat == CreatureHabitat::Amphibious)
        {
          raw.archetype = LocomotionArchetype::Aquatic;
          if (input.dt > 1e-6f)
          {
            const glm::vec3 delta =
                input.bodyOriginAfter - input.bodyOriginBefore;
            raw.horizontalSpeed = glm::length(delta) / input.dt;
          }
        }
      }
    }
  }
  const LocomotionState previousState = LocomotionFacts.state;
  LocomotionFacts = raw;
  CreatureLocomotionRawInput deriveInput = input;
  deriveInput.previousState = previousState;
  if (Intent.suggestedAnim != LocomotionState::Idle)
  {
    deriveInput.suggestedAnim = Intent.suggestedAnim;
    deriveInput.hasSuggestedAnim = true;
    deriveInput.intentMoveSpeed = Intent.moveSpeed;
  }
  FinalizeLocomotionFacts(LocomotionFacts, caps, deriveInput, WalkCycleHz,
                          input.dt);
}

void UCreature::RebuildLocomotionFactsFromController(
    const UCreatureLocomotionController &controller,
    const CreatureLocomotionCapabilities &caps, float dt,
    float horizontalSpeedOverride, const UWorld *world)
{
  const float prevPhase = LocomotionFacts.animPhase;
  CreatureLocomotionRawInput input;
  input.locomotion = &controller;
  input.bodyOriginBefore = BodyOrigin;
  input.bodyOriginAfter = BodyOrigin;
  input.dt = dt;
  // Camera controller already resolved Walk/Run; speed-only derive can miss
  // sprint when multiplier sits near the run threshold.
  input.hasSuggestedAnim = true;
  input.suggestedAnim = controller.GetLocomotionState();
  CreatureLocomotionFacts raw;
  FillTerrestrialRawFacts(raw, input, LocomotionArchetype, Yaw, Pitch);
  raw.animPhase = prevPhase;
  if (horizontalSpeedOverride >= 0.0f)
  {
    raw.horizontalSpeed = horizontalSpeedOverride;
  }
  if (Intent.lookAtWeight > 0.0f)
  {
    raw.lookAtWorld = Intent.lookAtWorld;
    raw.lookAtWeight = Intent.lookAtWeight;
  }
  if (world)
  {
    ApplyEnvironmentLocomotionFacts(*world, BodyOrigin,
                                    Bounds.profile.restSizeBlocks, raw);
  }
  LocomotionFacts = raw;
  FinalizeLocomotionFacts(LocomotionFacts, caps, input, WalkCycleHz, dt);
}

namespace
{

class UWorldCreatureQueryAdapter final : public IUCreatureWorldQuery
{
public:
  explicit UWorldCreatureQueryAdapter(UWorld &world)
      : World(world), MutableWorld(&world)
  {
  }
  explicit UWorldCreatureQueryAdapter(const UWorld &world)
      : World(world), MutableWorld(nullptr)
  {
  }

  const CreatureDefinition *
  GetCreatureDefinition(const std::string &typeId) const override
  {
    return World.GetCreatureDefinition(typeId);
  }

  bool IsCreatureHabitatSurvivalEnabled() const override
  {
    return World.IsCreatureHabitatSurvivalEnabled();
  }

  bool IsStepUpEnabled() const override { return World.IsStepUpEnabled(); }

  bool IsCameraInsideFluid(const glm::vec3 &pos) const override
  {
    return World.IsCameraInsideFluid(pos);
  }

  bool HasBodySupport(const CollisionVolume &vol) const override
  {
    return World.HasBodySupport(vol);
  }

  bool DepenetrateBlockBodyXZ(glm::vec3 &bodyOrigin,
                              const glm::vec3 &size) const override
  {
    return World.DepenetrateBlockBodyXZ(bodyOrigin, size);
  }

  bool CheckBlockCollisionVolume(const CollisionVolume &vol) const override
  {
    return World.CheckBlockCollisionVolume(vol);
  }

  bool CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                    CreatureId ignoreId) const override
  {
    return World.CheckCreatureCollisionVolume(vol, ignoreId);
  }

  SampledFluidState
  SampleFluidPhysicsVolume(const CollisionVolume &vol) const override
  {
    return World.SampleFluidPhysicsVolume(vol);
  }

  EnvironmentSample
  ProbeEnvironmentMemoized(const glm::vec3 &bodyOrigin,
                           const glm::vec3 &size) const override
  {
    return ProbeEnvironmentAtMemoized(World, bodyOrigin, size);
  }

  bool HabitatAllowsMovementAt(CreatureHabitat habitat,
                               const glm::vec3 &bodyOrigin,
                               const glm::vec3 &size,
                               float maxClimbDropBlocks) const override
  {
    return cutum::HabitatAllowsMovementAt(World, habitat, bodyOrigin, size,
                                          maxClimbDropBlocks);
  }

  glm::vec3 ResolveTerrestrialMobMovement(const glm::vec3 &bodyOrigin,
                                          const glm::vec3 &xzMove,
                                          const glm::vec3 &size, CreatureId id,
                                          float maxClimb,
                                          float maxDrop) const override
  {
    return cutum::ResolveTerrestrialMobMovement(World, bodyOrigin, xzMove, size,
                                                id, maxClimb, maxDrop);
  }

  void ApplyMotorStep(glm::vec3 &eye, UCreatureLocomotionController &locomotion,
                      const CreatureInput &verticalInput, const glm::vec3 &wish,
                      float speed, float dt, CreatureId id,
                      bool stepUp) override
  {
    if (!MutableWorld)
    {
      return;
    }
    ApplyCreatureMotorStep(*MutableWorld, eye, locomotion, verticalInput, wish,
                           speed, dt, id, stepUp);
  }

  void SyncFeetFromLocomotion(UCreature &creature,
                              glm::vec3 &eyeAfterLocomotion) const override
  {
    creature.SyncFeetFromLocomotion(World, eyeAfterLocomotion);
  }

  void RebuildLocomotionFacts(
      UCreature &creature, const CreatureLocomotionRawInput &rawInput,
      const CreatureLocomotionCapabilities &caps) const override
  {
    creature.RebuildLocomotionFacts(rawInput, caps, &World);
  }

private:
  const UWorld &World;
  UWorld *MutableWorld;
};

} // namespace

void UCreature::ExecuteIntent(UWorld &world, float dt)
{
  UWorldCreatureQueryAdapter query(world);
  UCreatureIntentExecutor::Execute(*this, query, dt);
}

void UCreature::UpdateFootprintOrientation(const UWorld &world)
{
  UWorldCreatureQueryAdapter query(world);
  UCreatureIntentExecutor::UpdateFootprintOrientation(*this, query);
}

void UCreature::SwapFootprintSizes()
{
  Bounds.profile.restSizeBlocks =
      SwapFootprintXZ(Bounds.profile.restSizeBlocks);
  Bounds.profile.minSizeBlocks = SwapFootprintXZ(Bounds.profile.minSizeBlocks);
  Bounds.profile.maxSizeBlocks = SwapFootprintXZ(Bounds.profile.maxSizeBlocks);
  Bounds.currentSizeBlocks = SwapFootprintXZ(Bounds.currentSizeBlocks);
  Locomotion.SetCollisionProfile(Bounds.profile.restSizeBlocks, EyeOffset.y);
  FootprintSwapped = !FootprintSwapped;
}

void UCreature::ApplyFootprintSwapForLoad(bool swapped)
{
  // Restore the persisted orientation without the free-space check: at
  // construction the creature is not in the spatial index yet and the box
  // was swapped when it was saved; TickCreaturePositionRecovery mends
  // any overlap the changed world introduced since.
  const glm::vec3 rest = Bounds.profile.restSizeBlocks;
  if (swapped != FootprintSwapped && std::abs(rest.x - rest.z) >= 0.05f)
  {
    SwapFootprintSizes();
  }
}

} // namespace cutum

namespace cutum
{
void UCreature::SetHumanMotionFacts(glm::vec3 velocity, bool swimming,
                                    const UWorld *world, float dt)
{
  auto &f = LocomotionFacts;
  ItemAction.Tick(dt);
  HumanMotion.actionRemaining =
      std::max(0.f, HumanMotion.actionRemaining - std::max(0.f, dt));
  f.actualVelocity = velocity;
  f.horizontalSpeed = glm::length(glm::vec2(velocity.x, velocity.z));
  f.verticalSpeed = velocity.y;
  f.swimming = swimming;
  if (f.mode != CreatureMovementMode::Flying)
  {
    if (swimming)
      f.state = f.horizontalSpeed > .05f ? LocomotionState::Swim
                                         : LocomotionState::Tread;
    else if (f.onGround)
    {
      if (f.stanceBlend > .5f)
        f.state = LocomotionState::Crouch;
      else if (f.horizontalSpeed < .05f)
        f.state = LocomotionState::Idle;
    }
    else
      f.state =
          velocity.y > .2f ? LocomotionState::Jump : LocomotionState::Fall;
  }
  f.animPhase = HumanMotion.audioPhase + 1.57079633f;
  if (world)
    for (int side = 0; side < 2; ++side)
    {
      const float x = (side ? .1125f : -.1125f);
      const float yaw = glm::radians(Yaw);
      const glm::vec3 foot =
          BodyOrigin + glm::vec3(std::cos(yaw) * x, 0, -std::sin(yaw) * x);
      const auto cell = WorldPosToBlock(foot);
      const auto support =
          world->QueryGroundFeetYUnder(cell.x, cell.z, BodyOrigin.y + .15f);
      f.supportValid[side] =
          support.has_value() && std::abs(*support - BodyOrigin.y) < .4f;
      f.supportY[side] = support.value_or(BodyOrigin.y);
    }
  if (world && swimming)
  {
    const auto cell = WorldPosToBlock(BodyOrigin);
    const auto water = FindFluidColumnSurfaceAt(world->GetBlockWorld(),
                                                world->GetBlockRegistry(),
                                                cell.x, cell.z, cell.y);
    f.liquidKind = water.fluidId;
    f.swimClearance = 1.f;
    const float yaw = glm::radians(Yaw);
    for (float distance : {-.6f, .6f, .9f})
    {
      CollisionVolume volume;
      volume.center = BodyOrigin + glm::vec3(std::sin(yaw) * distance, 1.2f,
                                             std::cos(yaw) * distance);
      volume.halfExtents = glm::vec3(.24f);
      if (world->CheckBlockCollisionVolume(volume))
        f.swimClearance = .15f;
    }
    f.waterSurfaceY = water.valid ? water.surfaceY : BodyOrigin.y;
    const float eyes = GetLocomotionEye().y;
    // 8cm hysteresis around the physical eye, not the animated head.
    f.headSubmerged =
        water.valid &&
        eyes < water.surfaceY + (HumanMotion.submerged ? .04f : -.04f);
    HumanMotion.submerged = f.headSubmerged;
  }
  else
  {
    f.headSubmerged = false;
    HumanMotion.submerged = false;
  }
}
} // namespace cutum
