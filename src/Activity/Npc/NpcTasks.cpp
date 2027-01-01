#include "Activity/Npc/NpcTasks.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Creatures/Influence/InfluenceIntentUtil.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace cutum
{

float NpcBaseMoveSpeed(const CreatureBehaviorSnapshot &snapshot) noexcept
{
  return std::max(snapshot.behavior.moveSpeed, snapshot.locomotion.walkSpeed);
}

glm::vec3 SteerNpcToward(const NpcTickContext &ctx, const glm::vec3 &goal,
                         float arriveRadius, int searchDistance)
{
  NavigationQuery query;
  query.search_distance = searchDistance;
  query.body_height = NavigationBodyHeightForBounds(ctx.Snapshot.boundsSize.y);
  query.body_width = NavigationBodyWidthForBounds(ctx.Snapshot.boundsSize);
  query.max_jump = ctx.Snapshot.locomotion.jumpHeightBlocks;
  query.reject_fluid_nodes = ctx.Snapshot.habitat == CreatureHabitat::Terrestrial;
  query.can_open_doors = true;

  glm::vec3 dir = ctx.Sink.SteerAlongPath(
      ctx.Blackboard.Navigation, ctx.SelfId, ctx.View.typeId,
      ctx.View.bodyOrigin, goal, query, ctx.Dt, arriveRadius);
  if (glm::length(dir) < 1e-4f)
  {
    dir = XzDirectionFromTo(ctx.View.bodyOrigin, goal);
    PickApproachDirection(ctx.Perception, ctx.Snapshot.habitat,
                          ctx.View.bodyOrigin, dir, ctx.Snapshot.boundsSize,
                          ctx.SelfId, dir);
  }
  return ApplyWallFeelers(ctx.Perception, ctx.Snapshot.habitat,
                          ctx.View.bodyOrigin, dir, ctx.Snapshot.boundsSize,
                          ctx.SelfId);
}

namespace
{

struct ThreatQuery
{
  CreatureId Id{0};
  glm::vec3 Pos{0.f};
  float DistXZ{std::numeric_limits<float>::max()};
};

std::optional<ThreatQuery> FindNearestHostileThreat(const NpcTickContext &ctx,
                                                    float aggroRadius)
{
  const auto neighbors = ctx.Perception.QueryCreatureNeighborsInRadius(
      ctx.View.bodyOrigin, aggroRadius, ctx.SelfId);
  ThreatQuery best;
  bool stickyFound = false;

  auto consider = [&](CreatureId candId, const glm::vec3 &candPos)
  {
    if (candId == 0 || candId == ctx.SelfId)
      return;
    const float d = HorizontalDistanceXZ(ctx.View.bodyOrigin, candPos);
    if (candId == ctx.Blackboard.TargetId &&
        ctx.Sink.IsFactionHostile(ctx.SelfId, candId))
    {
      stickyFound = true;
      best = {candId, candPos, d};
      return;
    }
    if (!stickyFound && d < best.DistXZ &&
        ctx.Sink.IsFactionHostile(ctx.SelfId, candId))
    {
      best = {candId, candPos, d};
    }
  };

  for (const auto &n : neighbors)
    consider(n.Id, n.bodyOrigin);

  // Multi-player perception check (MP-0 #2): players may be hostile targets
  // for Bandits or low-reputation Villagers/Guards.
  for (const auto &p :
       ctx.Perception.QueryPlayersInRadius(ctx.View.bodyOrigin, aggroRadius))
  {
    consider(p.Id, p.bodyOrigin);
  }

  // Allied faction alarm fallback (within 24..32 blocks).
  if (best.Id == 0)
  {
    if (const auto alarm =
            ctx.Sink.FindFactionAlarmTarget(ctx.SelfId, ctx.View.bodyOrigin))
    {
      const float d = HorizontalDistanceXZ(ctx.View.bodyOrigin, alarm->second);
      best = {alarm->first, alarm->second, d};
    }
  }

  if (best.Id == 0)
    return std::nullopt;
  return best;
}

bool TryDepositSurplusWalk(const NpcTickContext &ctx, CreatureIntent &outIntent)
{
  if (!ctx.Sink.HasSurplusForChest(ctx.SelfId))
    return false;
  const auto chestPos = ctx.Sink.FindSettlementChestPos(ctx.SelfId);
  if (!chestPos)
    return false;
  if (HorizontalDistanceXZ(ctx.View.bodyOrigin, *chestPos) > 4.5f)
  {
    outIntent.moveDirWorld = SteerNpcToward(ctx, *chestPos, 1.5f, 32);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
  if (ctx.Blackboard.WorkCooldownSec <= 0.f)
  {
    ctx.Blackboard.WorkCooldownSec = 4.0f;
    ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
    outIntent.lookAtWorld = *chestPos;
    outIntent.lookAtWeight = 1.0f;
    outIntent.suggestedAnim = LocomotionState::Action;
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Base Task 1b: DialogPause (pause & face player during active trade/dialog)
// ---------------------------------------------------------------------------
class NpcTaskDialogPause final : public IUNpcTask
{
public:
  const char *GetName() const override { return "dialog_pause"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    return ctx.Sink.GetActiveDialogPartnerPos(ctx.SelfId).has_value() ? 85.f
                                                                      : 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const auto partnerPos = ctx.Sink.GetActiveDialogPartnerPos(ctx.SelfId);
    if (!partnerPos)
      return false;
    outIntent.moveDirWorld = glm::vec3(0.f);
    outIntent.moveSpeed = 0.f;
    outIntent.lookAtWorld = *partnerPos + glm::vec3(0.f, 1.3f, 0.f);
    outIntent.lookAtWeight = 1.0f;
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Base Task 1: EscapeHazard (lava / drowning)
// ---------------------------------------------------------------------------
class NpcTaskEscapeHazard final : public IUNpcTask
{
public:
  const char *GetName() const override { return "escape_hazard"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    const auto surr = ctx.Perception.SampleSurroundings(
        ctx.View.bodyOrigin, ctx.Snapshot.boundsSize);
    if (surr.inLava || surr.headInWater)
      return 100.f;
    if (surr.inWater && ctx.Snapshot.habitat == CreatureHabitat::Terrestrial)
      return 70.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const auto refuge = ctx.Perception.FindRefuge(
        ctx.Snapshot.habitat, ctx.View.bodyOrigin, ctx.Snapshot.boundsSize);
    if (refuge)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, *refuge, 0.5f, 16);
    }
    else
    {
      outIntent.moveDirWorld = glm::vec3(1.f, 0.f, 0.f);
    }
    outIntent.wantJump = true;
    outIntent.wantSprint = true;
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 1.15f;
    outIntent.suggestedAnim = LocomotionState::Swim;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Base Task 2: CombatOrFlee (faction-aware melee + ballistic ranged + flee)
// ---------------------------------------------------------------------------
class NpcTaskCombatOrFlee final : public IUNpcTask
{
public:
  const char *GetName() const override { return "combat_or_flee"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId == "companion" && !ctx.Profile.CombatAssist)
      return 0.f;
    const float radius = std::max(14.f, ctx.Snapshot.behavior.aggroRadius);
    const auto threat = FindNearestHostileThreat(ctx, radius);
    if (!threat)
      return 0.f;
    return IsCombatCapableRole(ctx.Profile.RoleId) ? 90.f : 92.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const float radius = std::max(14.f, ctx.Snapshot.behavior.aggroRadius);
    const auto threat = FindNearestHostileThreat(ctx, radius);
    if (!threat)
    {
      ctx.Blackboard.TargetId = 0;
      return false;
    }
    ctx.Blackboard.TargetId = threat->Id;
    const float hpFrac = ctx.Sink.GetCreatureHealthFraction(ctx.SelfId);
    const bool shouldFlee =
        IsCivilianRole(ctx.Profile.RoleId) || hpFrac < 0.22f;

    if (shouldFlee)
    {
      glm::vec3 goal = ctx.Profile.HasHome ? ctx.Profile.HomePos
                                           : ctx.View.bodyOrigin;
      if (!ctx.Profile.HasHome ||
          HorizontalDistanceXZ(ctx.View.bodyOrigin, goal) < 2.5f)
      {
        const glm::vec3 away =
            XzDirectionFromTo(threat->Pos, ctx.View.bodyOrigin);
        goal = ctx.View.bodyOrigin +
               (glm::length(away) > 1e-4f ? away : glm::vec3(1.f, 0.f, 0.f)) *
                   14.f;
      }
      outIntent.moveDirWorld = SteerNpcToward(ctx, goal, 0.6f, 24);
      outIntent.wantSprint = true;
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 1.15f;
      outIntent.suggestedAnim = LocomotionState::Run;
      return true;
    }

    const bool preferRanged =
        IsRangedPreferredRole(ctx.Profile.RoleId) &&
        ctx.Sink.HasReadyRangedWeapon(ctx.SelfId);
    const float verticalGap = std::abs(threat->Pos.y - ctx.View.bodyOrigin.y);

    // Ballistic ranged engagement (hunter, bandit_archer, or bow-equipped).
    if (preferRanged && threat->DistXZ >= 4.0f && threat->DistXZ <= 22.0f &&
        ctx.Sink.HasLineOfSightTo(ctx.SelfId, threat->Pos))
    {
      ctx.Sink.SelectCombatWeapon(ctx.SelfId, true);
      outIntent.lookAtWorld = threat->Pos + glm::vec3(0.f, 0.9f, 0.f);
      outIntent.lookAtWeight = 1.0f;
      if (threat->DistXZ < 7.5f)
      {
        // Backpedal to maintain archery standoff
        const glm::vec3 away =
            XzDirectionFromTo(threat->Pos, ctx.View.bodyOrigin);
        outIntent.moveDirWorld =
            ApplyWallFeelers(ctx.Perception, ctx.Snapshot.habitat,
                             ctx.View.bodyOrigin, away, ctx.Snapshot.boundsSize,
                             ctx.SelfId);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.75f;
        outIntent.suggestedAnim = LocomotionState::Walk;
      }
      else
      {
        outIntent.moveDirWorld = glm::vec3(0.f);
        outIntent.moveSpeed = 0.f;
        outIntent.suggestedAnim = LocomotionState::Idle;
      }
      if (ctx.Blackboard.AttackCooldownSec <= 0.f)
      {
        outIntent.Influence.Channel = InfluenceChannel::Ranged;
        outIntent.Influence.TargetId = threat->Id;
        outIntent.Influence.HasTargetPoint = true;
        outIntent.Influence.TargetPoint = threat->Pos + glm::vec3(0.f, 0.9f, 0.f);
        outIntent.suggestedAnim = LocomotionState::Action;
        ctx.Blackboard.AttackCooldownSec = 1.4f;
      }
      return true;
    }

    // Melee engagement
    ctx.Sink.SelectCombatWeapon(ctx.SelfId, false);
    const float attackRange = std::max(1.5f, ctx.Snapshot.behavior.attackRange);
    if (threat->DistXZ <= attackRange && verticalGap <= 1.5f)
    {
      outIntent.moveDirWorld = glm::vec3(0.f);
      outIntent.moveSpeed = 0.f;
      outIntent.lookAtWorld = threat->Pos + glm::vec3(0.f, 0.9f, 0.f);
      outIntent.lookAtWeight = 1.0f;
      if (ctx.Blackboard.AttackCooldownSec <= 0.f)
      {
        SetMeleeInfluenceIntent(outIntent, threat->Id);
        outIntent.suggestedAnim = LocomotionState::Action;
        ctx.Blackboard.AttackCooldownSec =
            std::max(0.55f, ctx.Snapshot.behavior.attackCooldown);
      }
      else if (hpFrac < 0.6f && ctx.Sink.HasOffhandShield(ctx.SelfId))
      {
        outIntent.wantBlocking = true;
      }
      return true;
    }

    outIntent.moveDirWorld = SteerNpcToward(ctx, threat->Pos, 0.5f, 32);
    outIntent.wantSprint = threat->DistXZ > 5.0f;
    outIntent.moveSpeed =
        NpcBaseMoveSpeed(ctx.Snapshot) * (outIntent.wantSprint ? 1.15f : 1.0f);
    outIntent.suggestedAnim = LocomotionState::Run;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Base Task 3: SelfCare (eat food when hungry or wounded)
// ---------------------------------------------------------------------------
class NpcTaskSelfCare final : public IUNpcTask
{
public:
  const char *GetName() const override { return "self_care"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Blackboard.EatCooldownSec > 0.f)
      return 0.f;
    const float hp = ctx.Sink.GetCreatureHealthFraction(ctx.SelfId);
    if (ctx.View.satiety < 0.55f || ctx.View.thirst < 0.45f || hp < 0.65f)
      return 75.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    ctx.Blackboard.EatCooldownSec = 6.0f;
    if (ctx.View.thirst < 0.45f && ctx.Sink.TryDrinkOrRefillWater(ctx.SelfId))
    {
      outIntent.suggestedAnim = LocomotionState::Idle;
      return true;
    }
    if (ctx.Sink.TryEatFoodFromInventory(ctx.SelfId))
    {
      outIntent.suggestedAnim = LocomotionState::Idle;
      return true;
    }
    return false;
  }
};

// ---------------------------------------------------------------------------
// Base Task 4: LootAndEquip (auto-equip armor/shield + collect nearby drops)
// ---------------------------------------------------------------------------
class NpcTaskLootAndEquip final : public IUNpcTask
{
public:
  const char *GetName() const override { return "loot_and_equip"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Blackboard.EquipCooldownSec <= 0.f)
    {
      ctx.Blackboard.EquipCooldownSec = 4.0f;
      ctx.Sink.TryEquipBestGear(ctx.SelfId);
    }
    if (!ctx.Profile.AutoPickup)
      return 0.f;
    if (ctx.Perception.FindNearestDroppedItem(ctx.View.bodyOrigin, 9.0f))
      return 55.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const auto drop =
        ctx.Perception.FindNearestDroppedItem(ctx.View.bodyOrigin, 9.0f);
    if (!drop)
      return false;
    outIntent.moveDirWorld = SteerNpcToward(ctx, *drop, 0.5f, 16);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.9f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Base Task 5: CraftAndCook (rest/evening opportunistic supply crafting)
// ---------------------------------------------------------------------------
class NpcTaskCraftAndCook final : public IUNpcTask
{
public:
  const char *GetName() const override { return "craft_and_cook"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Blackboard.CraftCooldownSec > 0.f)
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Rest ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 45.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    static const std::vector<std::string> kFire = {"fire"};
    if (const auto firePos = ctx.Perception.FindNearestBlockByName(
            ctx.View.bodyOrigin, 14, 3, kFire))
    {
      const glm::vec3 fireCenter(static_cast<float>(firePos->x) + 0.5f,
                                 static_cast<float>(firePos->y),
                                 static_cast<float>(firePos->z) + 0.5f);
      const float dist = HorizontalDistanceXZ(ctx.View.bodyOrigin, fireCenter);
      if (dist > 3.2f && ctx.Sink.HasRawFoodToCook(ctx.SelfId))
      {
        outIntent.moveDirWorld = SteerNpcToward(ctx, fireCenter, 1.4f, 24);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
      if (dist <= 3.5f && ctx.Sink.TryCookAtCampfire(ctx.SelfId, *firePos))
      {
        ctx.Blackboard.CraftCooldownSec = 10.0f;
        outIntent.lookAtWorld = fireCenter;
        outIntent.lookAtWeight = 1.0f;
        outIntent.suggestedAnim = LocomotionState::Action;
        return true;
      }
    }
    ctx.Blackboard.CraftCooldownSec = 15.0f;
    if (ctx.Sink.TryCraftRoleSupplies(ctx.SelfId))
    {
      outIntent.suggestedAnim = LocomotionState::Action;
      return true;
    }
    return false;
  }
};

// ---------------------------------------------------------------------------
// Base Task 6: ShelterAndSleep (night or storm return to BedPos/HomePos)
// ---------------------------------------------------------------------------
class NpcTaskShelterAndSleep final : public IUNpcTask
{
public:
  const char *GetName() const override { return "shelter_and_sleep"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Schedule == NpcScheduleSlot::Sleep)
      return 40.f;
    if (ctx.Schedule == NpcScheduleSlot::Rest &&
        ctx.Perception.IsStormyWeather() &&
        IsCivilianRole(ctx.Profile.RoleId))
      return 38.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const glm::vec3 anchor =
        ctx.Profile.HasBed ? ctx.Profile.BedPos
                           : (ctx.Profile.HasHome ? ctx.Profile.HomePos
                                                  : ctx.View.bodyOrigin);
    const float dist = HorizontalDistanceXZ(ctx.View.bodyOrigin, anchor);
    if (dist > 2.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, anchor, 0.7f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.wantSleep = ctx.Schedule == NpcScheduleSlot::Sleep;
    outIntent.wantSit = !outIntent.wantSleep;
    if (ctx.Profile.HasBed)
    {
      const glm::ivec3 bedCell(static_cast<int>(std::floor(anchor.x)),
                               static_cast<int>(std::floor(anchor.y)),
                               static_cast<int>(std::floor(anchor.z)));
      ctx.Sink.TryClaimOrOccupyBed(ctx.SelfId, bedCell, outIntent.wantSleep);
    }
    outIntent.moveDirWorld = glm::vec3(0.f);
    outIntent.moveSpeed = 0.f;
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Base Task 7: SocialInteract (evening mingle around village/home)
// ---------------------------------------------------------------------------
class NpcTaskSocialInteract final : public IUNpcTask
{
public:
  const char *GetName() const override { return "social_interact"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Schedule == NpcScheduleSlot::Socialize &&
        IsCivilianRole(ctx.Profile.RoleId))
      return 22.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const glm::vec3 center =
        ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin;
    const float dist = HorizontalDistanceXZ(ctx.View.bodyOrigin, center);
    if (dist > 6.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, center, 1.5f, 24);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.75f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.moveDirWorld = glm::vec3(0.f);
    outIntent.moveSpeed = 0.f;
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 1: Companion (Follow / Stay / Patrol / GuardArea)
// ---------------------------------------------------------------------------
class NpcTaskCompanion final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_companion"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    return ctx.Profile.RoleId == "companion" ? 35.f : 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (ctx.Profile.Order == CompanionOrder::Stay)
    {
      outIntent.suggestedAnim = LocomotionState::Idle;
      return true;
    }

    if (ctx.Profile.Order == CompanionOrder::Patrol &&
        !ctx.Profile.PatrolRoute.empty())
    {
      const glm::vec3 &wp =
          ctx.Profile.PatrolRoute[ctx.Blackboard.PatrolIndex %
                                  ctx.Profile.PatrolRoute.size()];
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, wp) <= 1.8f)
        ctx.Blackboard.PatrolIndex =
            (ctx.Blackboard.PatrolIndex + 1) % ctx.Profile.PatrolRoute.size();
      outIntent.moveDirWorld = SteerNpcToward(ctx, wp, 0.8f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }

    if (ctx.Profile.Order == CompanionOrder::GuardArea &&
        (ctx.Profile.HasWork || ctx.Profile.HasHome))
    {
      const glm::vec3 guardAnchor =
          ctx.Profile.HasWork ? ctx.Profile.WorkPos : ctx.Profile.HomePos;
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, guardAnchor) > 4.0f)
      {
        outIntent.moveDirWorld =
            SteerNpcToward(ctx, guardAnchor, 1.0f, 32);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
      outIntent.suggestedAnim = LocomotionState::Idle;
      return true;
    }

    // Default: Follow OwnerId (MP-0 #2) or nearest live player
    std::optional<glm::vec3> ownerPos;
    if (ctx.Profile.OwnerId != 0)
    {
      ownerPos = ctx.Perception.GetCreatureBodyOrigin(ctx.Profile.OwnerId);
    }
    if (!ownerPos)
    {
      if (const auto nearest =
              ctx.Perception.QueryNearestPlayer(ctx.View.bodyOrigin, 64.f))
      {
        ownerPos = NavigationGoalBodyFromControlled(*nearest);
      }
    }
    if (!ownerPos)
    {
      outIntent.suggestedAnim = LocomotionState::Idle;
      return true;
    }
    const float dist = HorizontalDistanceXZ(ctx.View.bodyOrigin, *ownerPos);
    if (dist > 3.5f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, *ownerPos, 1.2f, 32);
      outIntent.wantSprint = dist > 10.0f;
      outIntent.moveSpeed =
          NpcBaseMoveSpeed(ctx.Snapshot) * (outIntent.wantSprint ? 1.15f : 1.0f);
      outIntent.suggestedAnim =
          outIntent.wantSprint ? LocomotionState::Run : LocomotionState::Walk;
      return true;
    }
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 2: Farmer (daytime tend crops near WorkPos / HomePos)
// ---------------------------------------------------------------------------
class NpcTaskFarmerWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_farmer"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "farmer")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    const glm::vec3 farmAnchor =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, farmAnchor) > 14.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, farmAnchor, 1.5f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    static const std::vector<std::string> kFarmTargets = {
        "cu_crop_ripe", "wheat", "crop", "grass_tall", "tall_grass"};
    if (const auto blockPos = ctx.Perception.FindNearestBlockByName(
            farmAnchor, 10, 3, kFarmTargets))
    {
      const glm::vec3 blockCenter(static_cast<float>(blockPos->x) + 0.5f,
                                  static_cast<float>(blockPos->y),
                                  static_cast<float>(blockPos->z) + 0.5f);
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, blockCenter) > 2.2f)
      {
        outIntent.moveDirWorld = SteerNpcToward(ctx, blockCenter, 1.2f, 24);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
      if (ctx.Blackboard.WorkCooldownSec <= 0.f)
      {
        ctx.Blackboard.WorkCooldownSec = 2.5f;
        if (ctx.Sink.AllowsBotWorldEdits(ctx.SelfId, false))
        {
          ctx.Sink.TryTendFarmBlock(ctx.SelfId, *blockPos);
        }
        outIntent.lookAtWorld = blockCenter;
        outIntent.lookAtWeight = 1.0f;
        outIntent.suggestedAnim = LocomotionState::Action;
        return true;
      }
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f &&
        ctx.Sink.AllowsBotWorldEdits(ctx.SelfId, false))
    {
      ctx.Blackboard.WorkCooldownSec = 3.5f;
      if (ctx.Sink.TryTillOrPlantNear(ctx.SelfId, farmAnchor))
      {
        outIntent.suggestedAnim = LocomotionState::Action;
        return true;
      }
    }
    // Gentle patrol around farm plot
    if (ctx.Blackboard.WanderTimerSec <= 0.f)
    {
      ctx.Blackboard.WanderTimerSec = 3.5f;
      ctx.Blackboard.WanderDir = RandomLocomotionDirection(ctx.Snapshot.habitat);
    }
    outIntent.moveDirWorld = ApplyWallFeelers(
        ctx.Perception, ctx.Snapshot.habitat, ctx.View.bodyOrigin,
        ctx.Blackboard.WanderDir, ctx.Snapshot.boundsSize, ctx.SelfId);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.6f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 3: Hunter (stalk & hunt wildlife in outer ring with bow/melee)
// ---------------------------------------------------------------------------
class NpcTaskHunterWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_hunter"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "hunter")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (const auto prey =
            ctx.Sink.FindHuntablePrey(ctx.SelfId, ctx.View.bodyOrigin, 28.f))
    {
      const float dist = HorizontalDistanceXZ(ctx.View.bodyOrigin, prey->second);
      const bool hasBow = ctx.Sink.HasReadyRangedWeapon(ctx.SelfId);
      if (hasBow && dist >= 6.0f && dist <= 18.0f &&
          ctx.Sink.HasLineOfSightTo(ctx.SelfId, prey->second))
      {
        ctx.Sink.SelectCombatWeapon(ctx.SelfId, true);
        outIntent.wantCrouch = true;
        outIntent.moveDirWorld = glm::vec3(0.f);
        outIntent.moveSpeed = 0.f;
        outIntent.lookAtWorld = prey->second + glm::vec3(0.f, 0.5f, 0.f);
        outIntent.lookAtWeight = 1.0f;
        if (ctx.Blackboard.AttackCooldownSec <= 0.f)
        {
          outIntent.Influence.Channel = InfluenceChannel::Ranged;
          outIntent.Influence.TargetId = prey->first;
          outIntent.Influence.HasTargetPoint = true;
          outIntent.Influence.TargetPoint = prey->second + glm::vec3(0.f, 0.5f, 0.f);
          outIntent.suggestedAnim = LocomotionState::Action;
          ctx.Blackboard.AttackCooldownSec = 1.6f;
        }
        return true;
      }
      if (dist <= 2.2f)
      {
        ctx.Sink.SelectCombatWeapon(ctx.SelfId, false);
        outIntent.lookAtWorld = prey->second + glm::vec3(0.f, 0.5f, 0.f);
        outIntent.lookAtWeight = 1.0f;
        if (ctx.Blackboard.AttackCooldownSec <= 0.f)
        {
          SetMeleeInfluenceIntent(outIntent, prey->first);
          outIntent.suggestedAnim = LocomotionState::Action;
          ctx.Blackboard.AttackCooldownSec = 1.0f;
        }
        return true;
      }
      // Stalk closer (melee close-in if < 6m even with bow)
      outIntent.moveDirWorld = SteerNpcToward(ctx, prey->second, 1.0f, 32);
      outIntent.wantCrouch = hasBow && dist < 20.0f && dist > 10.0f;
      outIntent.moveSpeed =
          NpcBaseMoveSpeed(ctx.Snapshot) * (outIntent.wantCrouch ? 0.5f : 0.95f);
      outIntent.suggestedAnim =
          outIntent.wantCrouch ? LocomotionState::Crouch : LocomotionState::Walk;
      return true;
    }

    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;

    // Patrol hunting ring around HomePos
    const glm::vec3 home =
        ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin;
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, home) > 36.f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, home, 3.0f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WanderTimerSec <= 0.f)
    {
      ctx.Blackboard.WanderTimerSec = 4.0f;
      ctx.Blackboard.WanderDir = RandomLocomotionDirection(ctx.Snapshot.habitat);
    }
    outIntent.moveDirWorld = ApplyWallFeelers(
        ctx.Perception, ctx.Snapshot.habitat, ctx.View.bodyOrigin,
        ctx.Blackboard.WanderDir, ctx.Snapshot.boundsSize, ctx.SelfId);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.75f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 4: Bandit (camp patrol / ambush / raid)
// ---------------------------------------------------------------------------
class NpcTaskBanditPatrol final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_bandit"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    return IsBanditRole(ctx.Profile.RoleId) ? 33.f : 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    // Active night/evening raid toward nearest friendly settlement POI.
    if (ctx.Schedule == NpcScheduleSlot::Raid)
    {
      if (const auto raidTarget = ctx.Sink.FindNearestFriendlyPoiForRaid(
              ctx.SelfId, ctx.View.bodyOrigin))
      {
        const float dist =
            HorizontalDistanceXZ(ctx.View.bodyOrigin, *raidTarget);
        if (dist > 14.0f)
        {
          outIntent.moveDirWorld = SteerNpcToward(ctx, *raidTarget, 3.0f, 48);
          outIntent.wantCrouch = dist < 28.0f;
          outIntent.moveSpeed =
              NpcBaseMoveSpeed(ctx.Snapshot) *
              (outIntent.wantCrouch ? 0.65f : 0.95f);
          outIntent.suggestedAnim =
              outIntent.wantCrouch ? LocomotionState::Crouch
                                   : LocomotionState::Walk;
          return true;
        }
        outIntent.wantCrouch = true;
        outIntent.lookAtWorld = *raidTarget;
        outIntent.lookAtWeight = 1.0f;
        outIntent.suggestedAnim = LocomotionState::Crouch;
        return true;
      }
    }
    if (!ctx.Profile.PatrolRoute.empty())
    {
      const glm::vec3 &wp =
          ctx.Profile.PatrolRoute[ctx.Blackboard.PatrolIndex %
                                  ctx.Profile.PatrolRoute.size()];
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, wp) <= 2.0f)
        ctx.Blackboard.PatrolIndex =
            (ctx.Blackboard.PatrolIndex + 1) % ctx.Profile.PatrolRoute.size();
      outIntent.moveDirWorld = SteerNpcToward(ctx, wp, 0.8f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    const glm::vec3 camp =
        ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin;
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, camp) > 18.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, camp, 2.0f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WanderTimerSec <= 0.f)
    {
      ctx.Blackboard.WanderTimerSec = 3.5f;
      ctx.Blackboard.WanderDir = RandomLocomotionDirection(ctx.Snapshot.habitat);
    }
    outIntent.moveDirWorld = ApplyWallFeelers(
        ctx.Perception, ctx.Snapshot.habitat, ctx.View.bodyOrigin,
        ctx.Blackboard.WanderDir, ctx.Snapshot.boundsSize, ctx.SelfId);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.7f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 5: Villager (village errands, chest upkeep, plaza socializing)
// ---------------------------------------------------------------------------
class NpcTaskVillagerRoutine final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_villager"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "villager")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 32.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    const glm::vec3 target =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, target) > 4.5f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, target, 1.2f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.78f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f)
    {
      ctx.Blackboard.WorkCooldownSec = 6.0f;
      ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
    }
    if (ctx.Blackboard.WanderTimerSec <= 0.f)
    {
      ctx.Blackboard.WanderTimerSec = 4.0f;
      ctx.Blackboard.WanderDir = RandomLocomotionDirection(ctx.Snapshot.habitat);
    }
    outIntent.moveDirWorld = ApplyWallFeelers(
        ctx.Perception, ctx.Snapshot.habitat, ctx.View.bodyOrigin,
        ctx.Blackboard.WanderDir, ctx.Snapshot.boundsSize, ctx.SelfId);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.55f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 6: Shepherd (tend pen, shear sheep, deposit wool)
// ---------------------------------------------------------------------------
class NpcTaskShepherdWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_shepherd"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "shepherd")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake ||
        ctx.Schedule == NpcScheduleSlot::Rest)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    const glm::vec3 pen =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (ctx.Schedule == NpcScheduleSlot::Rest)
    {
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, pen) > 4.0f)
      {
        outIntent.moveDirWorld = SteerNpcToward(ctx, pen, 1.5f, 32);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
      outIntent.suggestedAnim = LocomotionState::Idle;
      return true;
    }
    if (const auto sheep =
            ctx.Sink.FindShearableLivestock(ctx.SelfId, pen, 18.f))
    {
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, sheep->second) > 2.4f)
      {
        outIntent.moveDirWorld = SteerNpcToward(ctx, sheep->second, 1.2f, 28);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
      if (ctx.Blackboard.WorkCooldownSec <= 0.f)
      {
        ctx.Blackboard.WorkCooldownSec = 4.0f;
        ctx.Sink.TryShearLivestock(ctx.SelfId, sheep->first);
        outIntent.suggestedAnim = LocomotionState::Action;
        return true;
      }
    }
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, pen) > 6.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, pen, 1.5f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f)
    {
      ctx.Blackboard.WorkCooldownSec = 8.0f;
      ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
    }
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 7: Guard (24h perimeter patrol + village defense)
// ---------------------------------------------------------------------------
class NpcTaskGuardPatrol final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_guard"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    return ctx.Profile.RoleId == "guard" ? 36.f : 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (!ctx.Profile.PatrolRoute.empty())
    {
      const glm::vec3 &wp =
          ctx.Profile.PatrolRoute[ctx.Blackboard.PatrolIndex %
                                  ctx.Profile.PatrolRoute.size()];
      if (HorizontalDistanceXZ(ctx.View.bodyOrigin, wp) <= 2.0f)
        ctx.Blackboard.PatrolIndex =
            (ctx.Blackboard.PatrolIndex + 1) % ctx.Profile.PatrolRoute.size();
      outIntent.moveDirWorld = SteerNpcToward(ctx, wp, 0.9f, 40);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.88f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    const glm::vec3 post =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, post) > 5.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, post, 1.2f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 8: Fisherman (dock/shoreline fishing via UFishingService + campfire)
// ---------------------------------------------------------------------------
class NpcTaskFishermanWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_fisherman"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "fisherman")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    glm::vec3 shore =
        ctx.Profile.HasWork ? ctx.Profile.WorkPos : ctx.View.bodyOrigin;
    if (const auto foundShore =
            ctx.Perception.FindNearestWaterShore(shore, 14))
    {
      shore = *foundShore;
    }
    // Periodically walk to nearby campfire (within 12 blocks) to cook raw fish.
    static const std::vector<std::string> kFire = {"fire"};
    if (ctx.Blackboard.PatrolIndex > 0 &&
        (ctx.Blackboard.PatrolIndex % 4) == 0)
    {
      if (const auto firePos = ctx.Perception.FindNearestBlockByName(
              ctx.View.bodyOrigin, 12, 3, kFire))
      {
        const glm::vec3 fireCenter(static_cast<float>(firePos->x) + 0.5f,
                                   static_cast<float>(firePos->y),
                                   static_cast<float>(firePos->z) + 0.5f);
        if (HorizontalDistanceXZ(ctx.View.bodyOrigin, fireCenter) > 3.0f)
        {
          outIntent.moveDirWorld = SteerNpcToward(ctx, fireCenter, 1.2f, 24);
          outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
          outIntent.suggestedAnim = LocomotionState::Walk;
          return true;
        }
        ctx.Sink.TryCookAtCampfire(ctx.SelfId, *firePos);
        ++ctx.Blackboard.PatrolIndex;
        outIntent.lookAtWorld = fireCenter;
        outIntent.lookAtWeight = 1.0f;
        outIntent.suggestedAnim = LocomotionState::Action;
        return true;
      }
      ++ctx.Blackboard.PatrolIndex;
    }
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, shore) > 2.8f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, shore, 1.0f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.82f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f)
    {
      if (const auto firePos = ctx.Perception.FindNearestBlockByName(
              ctx.View.bodyOrigin, 6, 3, kFire))
      {
        ctx.Sink.TryCookAtCampfire(ctx.SelfId, *firePos);
      }
      ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
      if (ctx.Sink.TryFishStep(ctx.SelfId, shore + glm::vec3(1.f, -0.5f, 0.f)))
      {
        ++ctx.Blackboard.PatrolIndex;
      }
      ctx.Blackboard.WorkCooldownSec = 1.5f;
    }
    outIntent.moveDirWorld = glm::vec3(0.f);
    outIntent.moveSpeed = 0.f;
    outIntent.lookAtWorld = shore + glm::vec3(1.f, -0.5f, 0.f);
    outIntent.lookAtWeight = 1.0f;
    outIntent.suggestedAnim = LocomotionState::Action;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 9: Trader & Wandering Trader
// ---------------------------------------------------------------------------
class NpcTaskTraderWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_trader"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "trader" &&
        ctx.Profile.RoleId != "wandering_trader")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake ||
        ctx.Schedule == NpcScheduleSlot::Socialize)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (ctx.Profile.RoleId == "wandering_trader")
    {
      // Stop and welcome any nearby player ready to trade.
      if (const auto nearestPlayer =
              ctx.Perception.QueryNearestPlayer(ctx.View.bodyOrigin, 6.f))
      {
        outIntent.moveDirWorld = glm::vec3(0.f);
        outIntent.moveSpeed = 0.f;
        outIntent.lookAtWorld =
            nearestPlayer->bodyOrigin + glm::vec3(0.f, 1.3f, 0.f);
        outIntent.lookAtWeight = 1.0f;
        outIntent.suggestedAnim = LocomotionState::Idle;
        return true;
      }
      if (!ctx.Profile.PatrolRoute.empty())
      {
        const glm::vec3 &wp =
            ctx.Profile.PatrolRoute[ctx.Blackboard.PatrolIndex %
                                    ctx.Profile.PatrolRoute.size()];
        if (HorizontalDistanceXZ(ctx.View.bodyOrigin, wp) <= 2.5f)
          ctx.Blackboard.PatrolIndex =
              (ctx.Blackboard.PatrolIndex + 1) % ctx.Profile.PatrolRoute.size();
        outIntent.moveDirWorld = SteerNpcToward(ctx, wp, 1.5f, 48);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
      if (!ctx.Blackboard.HasTargetPos ||
          HorizontalDistanceXZ(ctx.View.bodyOrigin, ctx.Blackboard.TargetPos) <=
              6.0f)
      {
        if (const auto nextPoi =
                ctx.Sink.FindNextPoiWaypoint(ctx.SelfId, ctx.View.bodyOrigin))
        {
          ctx.Blackboard.TargetPos = *nextPoi;
          ctx.Blackboard.HasTargetPos = true;
        }
        else
        {
          ctx.Blackboard.HasTargetPos = false;
        }
      }
      if (ctx.Blackboard.HasTargetPos)
      {
        outIntent.moveDirWorld =
            SteerNpcToward(ctx, ctx.Blackboard.TargetPos, 2.5f, 48);
        outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.78f;
        outIntent.suggestedAnim = LocomotionState::Walk;
        return true;
      }
    }

    const glm::vec3 stall =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, stall) > 2.2f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, stall, 0.8f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.moveDirWorld = glm::vec3(0.f);
    outIntent.moveSpeed = 0.f;
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 10: Woodcutter (fell logs within WorkPos, deposit wood to chest)
// ---------------------------------------------------------------------------
class NpcTaskWoodcutterWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_woodcutter"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "woodcutter")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    const glm::vec3 zone =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    static const std::vector<std::string> kLogs = {
        "tree_log", "log_spruce", "log_birch", "log_jungle", "mtg_tree"};
    if (ctx.Sink.AllowsBotWorldEdits(ctx.SelfId, false))
    {
      if (const auto logPos =
              ctx.Perception.FindNearestBlockByName(zone, 14, 4, kLogs))
      {
        if (!ctx.Sink.IsProtectedFromHarvest(ctx.SelfId, *logPos))
        {
          const glm::vec3 target(static_cast<float>(logPos->x) + 0.5f,
                                 static_cast<float>(logPos->y),
                                 static_cast<float>(logPos->z) + 0.5f);
          if (HorizontalDistanceXZ(ctx.View.bodyOrigin, target) > 2.8f)
          {
            outIntent.moveDirWorld = SteerNpcToward(ctx, target, 1.5f, 32);
            outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
            outIntent.suggestedAnim = LocomotionState::Walk;
            return true;
          }
          ctx.Sink.SelectWorkTool(ctx.SelfId, "axe");
          outIntent.lookAtWorld = target;
          outIntent.lookAtWeight = 1.0f;
          outIntent.Influence.Channel = InfluenceChannel::Dig;
          outIntent.Influence.TargetBlockPos = *logPos;
          outIntent.Influence.HasTargetBlock = true;
          outIntent.Influence.AutonomousExpansion = false;
          outIntent.suggestedAnim = LocomotionState::Action;
          return true;
        }
      }
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f)
    {
      ctx.Blackboard.WorkCooldownSec = 6.0f;
      ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
    }
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, zone) > 6.f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, zone, 2.0f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 11: Miner (mine ore/stone at quarry WorkPos, deposit to chest)
// ---------------------------------------------------------------------------
class NpcTaskMinerWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_miner"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "miner")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    const glm::vec3 quarry =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    static const std::vector<std::string> kOres = {
        "oreIron", "oreGold", "oreCoal", "oreCopper", "mtg_stone_with_iron",
        "mtg_stone_with_gold", "mtg_stone_with_coal", "mtg_stone", "stone"};
    if (ctx.Sink.AllowsBotWorldEdits(ctx.SelfId, false))
    {
      if (ctx.Blackboard.WorkCooldownSec <= 0.f)
      {
        if (ctx.Sink.TryPlaceMiningTorch(ctx.SelfId))
        {
          ctx.Blackboard.WorkCooldownSec = 5.0f;
          outIntent.suggestedAnim = LocomotionState::Action;
          return true;
        }
      }
      if (const auto rockPos =
              ctx.Perception.FindNearestBlockByName(quarry, 12, 3, kOres))
      {
        if (!ctx.Sink.IsProtectedFromHarvest(ctx.SelfId, *rockPos))
        {
          const glm::vec3 target(static_cast<float>(rockPos->x) + 0.5f,
                                 static_cast<float>(rockPos->y),
                                 static_cast<float>(rockPos->z) + 0.5f);
          if (HorizontalDistanceXZ(ctx.View.bodyOrigin, target) > 2.8f)
          {
            outIntent.moveDirWorld = SteerNpcToward(ctx, target, 1.5f, 32);
            outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
            outIntent.suggestedAnim = LocomotionState::Walk;
            return true;
          }
          ctx.Sink.SelectWorkTool(ctx.SelfId, "pickaxe");
          outIntent.lookAtWorld = target;
          outIntent.lookAtWeight = 1.0f;
          outIntent.Influence.Channel = InfluenceChannel::Dig;
          outIntent.Influence.TargetBlockPos = *rockPos;
          outIntent.Influence.HasTargetBlock = true;
          outIntent.Influence.AutonomousExpansion = false;
          outIntent.suggestedAnim = LocomotionState::Action;
          return true;
        }
      }
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f)
    {
      ctx.Blackboard.WorkCooldownSec = 6.0f;
      ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
    }
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, quarry) > 6.f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, quarry, 2.0f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 12: Blacksmith (smelt/forge at smithy furnace & anvil)
// ---------------------------------------------------------------------------
class NpcTaskBlacksmithWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_blacksmith"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "blacksmith")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    if (TryDepositSurplusWalk(ctx, outIntent))
      return true;
    const glm::vec3 forge =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, forge) > 3.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, forge, 1.0f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.82f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WorkCooldownSec <= 0.f)
    {
      ctx.Blackboard.WorkCooldownSec = 4.5f;
      if (!ctx.Sink.TryBlacksmithForgeStep(ctx.SelfId))
      {
        if (const auto chest = ctx.Sink.FindSettlementChestPos(ctx.SelfId);
            chest && HorizontalDistanceXZ(ctx.View.bodyOrigin, *chest) > 5.0f)
        {
          outIntent.moveDirWorld = SteerNpcToward(ctx, *chest, 1.5f, 32);
          outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
          outIntent.suggestedAnim = LocomotionState::Walk;
          return true;
        }
        ctx.Sink.TryWithdrawRoleSuppliesFromChest(ctx.SelfId);
      }
      ctx.Sink.TryDepositSurplusToSettlementChest(ctx.SelfId);
      outIntent.suggestedAnim = LocomotionState::Action;
      return true;
    }
    outIntent.moveDirWorld = glm::vec3(0.f);
    outIntent.moveSpeed = 0.f;
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Role Task 13: Builder (autonomous blueprint repair/construction — strictly
// gated by gameplay.bot_world_edits == Autonomous)
// ---------------------------------------------------------------------------
class NpcTaskBuilderWork final : public IUNpcTask
{
public:
  const char *GetName() const override { return "role_builder"; }

  float EvaluateScore(const NpcTickContext &ctx) const override
  {
    if (ctx.Profile.RoleId != "builder")
      return 0.f;
    if (ctx.Schedule == NpcScheduleSlot::Work ||
        ctx.Schedule == NpcScheduleSlot::Wake)
      return 34.f;
    return 0.f;
  }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const glm::vec3 site =
        ctx.Profile.HasWork
            ? ctx.Profile.WorkPos
            : (ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin);
    if (ctx.Sink.AllowsBotWorldEdits(ctx.SelfId, true))
    {
      if (const auto nextBlock =
              ctx.Sink.FindNextBlueprintBlockToPlace(ctx.SelfId, site))
      {
        const glm::vec3 target(static_cast<float>(nextBlock->first.x) + 0.5f,
                               static_cast<float>(nextBlock->first.y),
                               static_cast<float>(nextBlock->first.z) + 0.5f);
        if (HorizontalDistanceXZ(ctx.View.bodyOrigin, target) > 3.5f)
        {
          outIntent.moveDirWorld = SteerNpcToward(ctx, target, 1.8f, 32);
          outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.85f;
          outIntent.suggestedAnim = LocomotionState::Walk;
          return true;
        }
        outIntent.lookAtWorld = target;
        outIntent.lookAtWeight = 1.0f;
        outIntent.Influence.Channel = InfluenceChannel::Place;
        outIntent.Influence.TargetBlockPos = nextBlock->first;
        outIntent.Influence.HasTargetBlock = true;
        outIntent.Influence.BlockId = nextBlock->second;
        outIntent.Influence.AutonomousExpansion = true;
        outIntent.suggestedAnim = LocomotionState::Action;
        return true;
      }
      if (ctx.Blackboard.WorkCooldownSec <= 0.f)
      {
        ctx.Blackboard.WorkCooldownSec = 6.0f;
        ctx.Sink.TryWithdrawRoleSuppliesFromChest(ctx.SelfId);
      }
    }
    if (HorizontalDistanceXZ(ctx.View.bodyOrigin, site) > 4.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, site, 1.5f, 32);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.8f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    outIntent.suggestedAnim = LocomotionState::Idle;
    return true;
  }
};

// ---------------------------------------------------------------------------
// Default fallback wander for roles without an active specialized task yet
// ---------------------------------------------------------------------------
class NpcTaskIdleWander final : public IUNpcTask
{
public:
  const char *GetName() const override { return "idle_wander"; }

  float EvaluateScore(const NpcTickContext &) const override { return 1.f; }

  bool Execute(const NpcTickContext &ctx,
               CreatureIntent &outIntent) const override
  {
    const glm::vec3 home =
        ctx.Profile.HasHome ? ctx.Profile.HomePos : ctx.View.bodyOrigin;
    if (ctx.Profile.HasHome &&
        HorizontalDistanceXZ(ctx.View.bodyOrigin, home) > 20.0f)
    {
      outIntent.moveDirWorld = SteerNpcToward(ctx, home, 2.0f, 24);
      outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.75f;
      outIntent.suggestedAnim = LocomotionState::Walk;
      return true;
    }
    if (ctx.Blackboard.WanderTimerSec <= 0.f)
    {
      ctx.Blackboard.WanderTimerSec = 3.0f;
      ctx.Blackboard.WanderDir = RandomLocomotionDirection(ctx.Snapshot.habitat);
    }
    outIntent.moveDirWorld = ApplyWallFeelers(
        ctx.Perception, ctx.Snapshot.habitat, ctx.View.bodyOrigin,
        ctx.Blackboard.WanderDir, ctx.Snapshot.boundsSize, ctx.SelfId);
    outIntent.moveSpeed = NpcBaseMoveSpeed(ctx.Snapshot) * 0.65f;
    outIntent.suggestedAnim = LocomotionState::Walk;
    return true;
  }
};

} // namespace

std::vector<std::unique_ptr<IUNpcTask>> CreateDefaultNpcTasks()
{
  std::vector<std::unique_ptr<IUNpcTask>> tasks;
  tasks.reserve(22);
  // 8 base tasks
  tasks.push_back(std::make_unique<NpcTaskEscapeHazard>());
  tasks.push_back(std::make_unique<NpcTaskCombatOrFlee>());
  tasks.push_back(std::make_unique<NpcTaskDialogPause>());
  tasks.push_back(std::make_unique<NpcTaskSelfCare>());
  tasks.push_back(std::make_unique<NpcTaskLootAndEquip>());
  tasks.push_back(std::make_unique<NpcTaskCraftAndCook>());
  tasks.push_back(std::make_unique<NpcTaskShelterAndSleep>());
  tasks.push_back(std::make_unique<NpcTaskSocialInteract>());
  // All 12 + 1 scenario NPC role tasks
  tasks.push_back(std::make_unique<NpcTaskCompanion>());
  tasks.push_back(std::make_unique<NpcTaskFarmerWork>());
  tasks.push_back(std::make_unique<NpcTaskHunterWork>());
  tasks.push_back(std::make_unique<NpcTaskBanditPatrol>());
  tasks.push_back(std::make_unique<NpcTaskVillagerRoutine>());
  tasks.push_back(std::make_unique<NpcTaskShepherdWork>());
  tasks.push_back(std::make_unique<NpcTaskGuardPatrol>());
  tasks.push_back(std::make_unique<NpcTaskFishermanWork>());
  tasks.push_back(std::make_unique<NpcTaskTraderWork>());
  tasks.push_back(std::make_unique<NpcTaskWoodcutterWork>());
  tasks.push_back(std::make_unique<NpcTaskMinerWork>());
  tasks.push_back(std::make_unique<NpcTaskBlacksmithWork>());
  tasks.push_back(std::make_unique<NpcTaskBuilderWork>());
  // Fallback
  tasks.push_back(std::make_unique<NpcTaskIdleWander>());
  return tasks;
}

} // namespace cutum
