#include "World/Items/WorldItemActions.h"
#include "Audio/AudioApi.h"
#include "Audio/ItemAudio.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Game/Inventory/InventoryIdentity.h"
#include "Game/Inventory/InventoryOperations.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ToolCapabilities.h"
#include "World/Core/World.h"
#include "World/Interaction/InteractionReach.h"
#include "World/Items/WorldItemPhysics.h"
#include "World/Items/WorldItemSystem.h"
#include <algorithm>
#include <climits>
#include <cmath>

namespace cutum
{

namespace
{

void PostActionAudio(AudioEventKind kind, const glm::vec3 &position,
                     float strength, std::uint64_t source)
{
  UAudioEvent event;
  event.Kind = kind;
  event.X = position.x;
  event.Y = position.y;
  event.Z = position.z;
  event.Strength = strength;
  event.EntityId = static_cast<std::uint32_t>(source);
  UAudioApi::Post(event);
}

} // namespace

void UWorldItemActions::ReleaseCarrier(UWorldItemSystem &system, UWorld &world,
                                       uint64_t carrier)
{
  auto *c = world.GetCreature(carrier);
  if (!c)
  {
    return;
  }
  Release(system, world, *c, glm::vec3(0, 0, 1), true);
}

bool UWorldItemActions::DropFromActor(UWorldItemSystem &system, UWorld &world,
                                      UCreature &actor,
                                      const InventoryEntryRef &entry,
                                      std::string &reason)
{
  if (entry.empty || entry.IsCatalogReference())
  {
    reason = "A finite physical payload is required";
    return false;
  }
  if (!system.CanActivate() || !system.ReserveDrops(1))
  {
    reason = "Physical body budget is busy";
    return false;
  }
  const auto profile = system.Profile(world, entry);
  auto origin = actor.GetCollisionVolume().center;
  origin.y = std::max(origin.y,
                      actor.GetBodyOrigin().y + profile.size.y * .5f + .005f);
  glm::vec3 eye, direction(0, 0, 1);
  if (&actor == world.GetControlledCreature())
  {
    world.GetControlledViewRay(eye, direction);
  }
  else
  {
    const float yawRad = glm::radians(actor.GetYaw());
    const float pitchRad = glm::radians(actor.GetPitch());
    direction = glm::normalize(glm::vec3(
        std::sin(yawRad) * std::cos(pitchRad), std::sin(pitchRad),
        std::cos(yawRad) * std::cos(pitchRad)));
  }
  const auto occupied = UWorldItemPhysics::Sweep(
      system, world, origin, glm::vec3(0), profile.size * .5f, 0, actor.GetId(),
      0);
  if (!occupied.Ready || occupied.Found)
  {
    reason = "No safe space to drop this item";
    return false;
  }
  const auto movement = direction * .9f;
  const auto path = UWorldItemPhysics::Sweep(
      system, world, origin, movement, profile.size * .5f, 0, actor.GetId(), 0);
  if (!path.Ready)
  {
    reason = "Collision region is not ready";
    return false;
  }
  WorldItem item;
  item.stack = entry;
  item.position = origin + movement * std::max(0.f, path.Time - .005f);
  item.velocity = direction * 3.5f + glm::vec3(0.f, 1.4f, 0.f);
  item.physical = profile;
  item.physicalInitialized = true;
  item.flying = true;
  item.domain = DomainForMode(world.GetGameMode());
  item.ActionDomain = item.domain;
  item.throwerId = actor.GetId();
  item.pickupSeparated = false;
  return system.Add(std::move(item)) != 0;
}

bool UWorldItemActions::Grab(UWorldItemSystem &system, UWorld &world,
                             UCreature &actor, glm::vec3 eye,
                             glm::vec3 direction, std::string &reason)
{
  const float len = glm::length(direction);
  if (!std::isfinite(len) || len < 1e-5f)
  {
    reason = "No physical target in reach";
    return false;
  }
  PlayerAimRay ray;
  ray.Origin = eye;
  ray.Dir = direction / len;
  ray.Eye = eye;
  return Grab(system, world, actor, ray, reason);
}

bool UWorldItemActions::Grab(UWorldItemSystem &system, UWorld &world,
                             UCreature &actor, const PlayerAimRay &ray,
                             std::string &reason)
{
  if (!actor.IsPlayerCharacter() &&
      !actor.GetActorCapabilities().canCarryPhysical)
  {
    reason = "Actor cannot carry physical objects";
    return false;
  }
  const glm::vec3 eye = ray.Eye;
  const glm::vec3 direction = ray.Dir;
  const float reach = InteractionReach::GrabReach();
  float alongBegin = 0.f;
  float alongEnd = 0.f;
  const bool rayInReach =
      InteractionReach::AimRayReachInterval(ray, reach, alongBegin, alongEnd);
  if (system.HasCargo(actor.GetId()))
  {
    return Release(system, world, actor, direction, true);
  }
  if (!system.ReserveDrops(1))
  {
    reason = "Cannot reserve carry storage";
    return false;
  }
  if (system.Items.size() >= 512)
  {
    reason = "Physical body budget is busy; try again shortly";
    return false;
  }
  if (actor.BowCharge > 0)
  {
    reason = "Hands are occupied by the bow";
    return false;
  }
  if (actor.ExternalMotion)
  {
    reason = "Cannot grab while carried";
    return false;
  }
  const auto id = world.PickAimCreature(ray, reach);
  if (id && *id != actor.GetId())
  {
    auto *target = world.GetCreature(*id);
    if (!target || target->ExternalMotion || target->IsPossessed() ||
        system.HasCargo(*id))
    {
      reason = "Target is already controlled";
      return false;
    }
    auto p = system.Profile(world, *target);
    const int hands = CarryHands(
        p, StatusEffectSystem::GetEffectiveAttributes(actor).strength,
        actor.GetCollisionSize().y);
    if (!hands)
    {
      reason = "Target is too heavy or too large";
      return false;
    }
    WorldItem i;
    i.creatureId = *id;
    i.carrierId = actor.GetId();
    i.CarrierDomain = DomainForMode(world.GetGameMode());
    i.physical = p;
    i.physicalInitialized = true;
    i.position = target->GetCollisionVolume().center;
    const auto path = UWorldItemPhysics::Sweep(
        system, world, eye, i.position - eye, glm::vec3(.02f), actor.GetId(),
        *id, 0);
    if (path.Found || !path.Ready)
    {
      reason = "Target is obstructed";
      return false;
    }
    target->ExternalMotion = true;
    target->ClearIntent();
    target->GetLocomotion().BreakGroundSupport();
    actor.CarryHandCount = hands;
    actor.SetBlocking(false);
    system.Add(std::move(i));
    return true;
  }
  if (system.Items.size() < 512)
  {
    for (auto it = system.Dormant.begin();
         it != system.Dormant.end() && rayInReach; ++it)
    {
      const auto d = it->position - ray.Origin;
      const auto along = glm::dot(d, direction);
      if (along >= alongBegin && along <= alongEnd &&
          glm::length(d - direction * along) < .6f &&
          InteractionReach::IsPointInReach(eye, it->position, reach))
      {
        system.Items.push_back(std::move(*it));
        system.Dormant.erase(it);
        break;
      }
    }
  }
  WorldItem *nearest = nullptr;
  float closest = alongEnd;
  for (auto &i : system.Items)
  {
    if (rayInReach && !i.creatureId && !i.carrierId)
    {
      const auto d = i.position - ray.Origin;
      const float along = glm::dot(d, direction);
      if (along >= alongBegin && along < closest &&
          glm::length(d - direction * along) < .6f &&
          InteractionReach::IsPointInReach(eye, i.position, reach))
      {
        nearest = &i;
        closest = along;
      }
    }
  }
  if (!nearest)
  {
    reason = "No physical target in reach";
    return false;
  }
  nearest->physical = system.Profile(world, nearest->stack);
  nearest->physicalInitialized = true;
  const int hands =
      CarryHands(nearest->physical,
                 StatusEffectSystem::GetEffectiveAttributes(actor).strength,
                 actor.GetCollisionSize().y);
  if (!hands)
  {
    reason = "Item is too heavy or too large";
    return false;
  }
  const auto path = UWorldItemPhysics::Sweep(
      system, world, eye, nearest->position - eye, glm::vec3(.02f),
      actor.GetId(), 0, 0);
  if (path.Found || !path.Ready)
  {
    reason = "Item is obstructed";
    return false;
  }
  if (nearest->stack.count > 1)
  {
    auto rest = *nearest;
    rest.stack.count--;
    if (system.NextId == INT_MAX)
    {
      return false;
    }
    rest.id = system.NextId++;
    if (system.Pending.size() < 512)
    {
      system.Pending.push_back(rest);
    }
    else
    {
      system.Dormant.push_back(rest);
      system.DormantDirty = true;
    }
    nearest->stack.count = 1;
    nearest->stack.instanceId = InventoryInstanceIdentity(0);
  }
  nearest->carrierId = actor.GetId();
  nearest->CarrierDomain = DomainForMode(world.GetGameMode());
  nearest->flying = false;
  nearest->heldTime = 0;
  nearest->charge = 0;
  actor.CarryHandCount = hands;
  actor.SetBlocking(false);
  return true;
}

bool UWorldItemActions::CanThrow(UWorld &world, const InventoryEntryRef &entry,
                                 std::string &reason)
{
  ThrowCategory category = ThrowCategory::General;
  if (entry.kind == InventoryEntryKind::Block)
  {
    category = ThrowCategory::Block;
  }
  else if (entry.kind == InventoryEntryKind::Item)
  {
    const auto *defs = world.GetItemDefinitionStorage();
    const auto *def = defs ? defs->Get(entry.Id) : nullptr;
    if (def)
    {
      category = def->ThrowClass;
    }
  }
  else
  {
    reason = "This entry is not a physical item";
    return false;
  }
  if (!world.GetThrowSettings().Allows(category))
  {
    reason = "Throwing this category is disabled in world settings";
    return false;
  }
  return true;
}

bool UWorldItemActions::BeginThrow(UWorldItemSystem &system, UWorld &world,
                                   UCreature &actor, std::string &reason)
{
  if (actor.ExternalMotion || actor.BowCharge > 0)
  {
    reason = "Hands are occupied";
    return false;
  }
  for (const auto &cargo : system.Items)
  {
    if (cargo.carrierId == actor.GetId() && !cargo.creatureId &&
        !CanThrow(world, cargo.stack, reason))
    {
      return false;
    }
  }
  if (!system.HasCargo(actor.GetId()))
  {
    if (system.Items.size() >= 512)
    {
      reason = "Physical body budget is busy; try again shortly";
      return false;
    }
    auto &inv = actor.GetInventory();
    auto *active = inv.GetActiveEntryRef();
    if (!active || (active->kind != InventoryEntryKind::Item &&
                    active->kind != InventoryEntryKind::Block))
    {
      reason = "Hold a physical item";
      return false;
    }
    if (!CanThrow(world, *active, reason))
    {
      return false;
    }
    const auto p = system.Profile(world, *active);
    const int hands = CarryHands(
        p, StatusEffectSystem::GetEffectiveAttributes(actor).strength,
        actor.GetCollisionSize().y);
    if (!hands)
    {
      reason = "Item is too heavy or too large";
      return false;
    }
    if (!system.ReserveDrops(1))
    {
      reason = "Cannot reserve physical storage";
      return false;
    }
    auto result = UInventoryOperations::TransferToWorld(
        inv, inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex(), 1,
        [&](const InventoryEntryRef &unit)
        {
          WorldItem i;
          i.stack = unit;
          i.physical = p;
          i.carrierId = actor.GetId();
          i.CarrierDomain = DomainForMode(world.GetGameMode());
          i.position = actor.GetEyePosition() + glm::vec3(0, -.3f, 0);
          i.domain = DomainForMode(world.GetGameMode());
          i.pickupSeparated = false;
          return system.Add(std::move(i)) != 0;
        });
    if (!result)
    {
      reason = result.reason;
      return false;
    }
    actor.CarryHandCount = hands;
    actor.SetBlocking(false);
  }
  world.CancelBreakSessionForCreature(actor.GetId());
  actor.ClearIntent();
  SetThrowCharge(system, actor, .001f);
  return true;
}

void UWorldItemActions::SetThrowCharge(UWorldItemSystem &system,
                                       UCreature &actor, float charge)
{
  const float value =
      std::isfinite(charge) ? std::clamp(charge, 0.f, 1.f) : 0.f;
  bool found = false;
  for (auto *list : {&system.Items, &system.Pending, &system.Dormant})
  {
    for (auto &body : *list)
    {
      if (body.carrierId == actor.GetId())
      {
        body.charge = value;
        found = true;
      }
    }
  }
  actor.ThrowCharge = found ? value : 0.f;
}

void UWorldItemActions::CancelCharge(UWorldItemSystem &system, UCreature &actor)
{
  SetThrowCharge(system, actor, 0);
}

bool UWorldItemActions::Release(UWorldItemSystem &system, UWorld &world,
                                UCreature &actor, glm::vec3 direction,
                                bool gentle)
{
  const float magnitude = glm::length(direction);
  if (!std::isfinite(magnitude) || magnitude < 1e-5f)
  {
    return false;
  }
  direction /= magnitude;
  for (auto &i : system.Items)
  {
    if (i.carrierId == actor.GetId())
    {
      if (!gentle && !i.creatureId)
      {
        std::string reason;
        if (!CanThrow(world, i.stack, reason))
        {
          CancelCharge(system, actor);
          return false;
        }
      }
      i.ActionDomain = DomainForMode(world.GetGameMode());
      if (i.creatureId)
      {
        i.domain = DomainForMode(world.GetGameMode());
      }
      const ThrowTuning &tuning = GetThrowTuning();
      const int strength =
          StatusEffectSystem::GetEffectiveAttributes(actor).strength;
      const float speed = gentle
                              ? 0
                              : ThrowSpeed(i.physical, strength, i.charge,
                                           actor.GetCollisionSize().y, tuning);
      const float legacySpeed =
          gentle ? 0
                 : LegacyThrowSpeed(i.physical, strength, i.charge,
                                    actor.GetCollisionSize().y);
      i.charge = 0;
      if (gentle)
      {
        const auto ground = UWorldItemPhysics::Sweep(
            system, world, i.position, {0, -2.5f, 0}, i.physical.size * .5f,
            i.creatureId, actor.GetId(), 0);
        if (ground.Ready && ground.Found && ground.Normal.y > .5f)
        {
          i.position +=
              glm::vec3(0, -2.5f, 0) * std::max(0.f, ground.Time - .001f);
          i.carrierId = 0;
          i.throwerId = actor.GetId();
          i.age = 0;
          i.heldTime = 0;
          UWorldItemPhysics::Settle(world, i);
          if (auto *c = world.GetCreature(i.creatureId))
          {
            c->SetBodyOrigin(i.position -
                             glm::vec3(0, i.physical.size.y * .5f, 0));
          }
          actor.CarryHandCount = 0;
          actor.ThrowCharge = 0;
          return true;
        }
      }
      i.carrierId = 0;
      i.throwerId = actor.GetId();
      i.pickupSeparated = false;
      i.velocity = LoftThrowDirection(direction, tuning.LoftDegrees) * speed;
      if (speed > 0.f)
      {
        glm::vec3 run = actor.GetLocomotionFacts().actualVelocity;
        run.y = 0.f;
        if (std::isfinite(run.x) && std::isfinite(run.z))
        {
          i.velocity += run * tuning.RunnerCarry;
        }
      }
      const float launch = glm::length(i.velocity);
      i.impactSpeedScale =
          tuning.NormalizeImpactDamage && launch > 1e-3f && legacySpeed > 0.f
              ? std::min(1.f, legacySpeed / launch)
              : 1.f;
      i.flying = true;
      i.age = 0;
      i.heldTime = 0;
      if (speed > 0.f)
      {
        PostActionAudio(AudioEventKind::Throw, i.position, 1.f, actor.GetId());
      }
      actor.CarryHandCount = 0;
      actor.ThrowCharge = 0;
      actor.HumanMotion.actionRemaining = .28f;
      if (world.GetGameMode() == WorldGameMode::Survival)
      {
        actor.GetVitals().fatigue =
            std::min(actor.GetVitals().maxFatigue,
                     actor.GetVitals().fatigue + i.physical.mass * .3f);
      }
      return true;
    }
  }
  return false;
}

bool UWorldItemActions::FireArrow(UWorldItemSystem &system, UWorld &world,
                                  UCreature &actor, glm::vec3 eye,
                                  glm::vec3 direction, float charge)
{
  if (!system.CanActivate() || !system.ReserveDrops(1))
  {
    return false;
  }
  if (actor.CarryHandCount > 0 || actor.ExternalMotion)
  {
    return false;
  }
  const float magnitude = glm::length(direction);
  if (!std::isfinite(magnitude) || magnitude < 1e-5f || !std::isfinite(charge))
  {
    return false;
  }
  direction /= magnitude;
  charge = std::clamp(charge, 0.f, 1.f);
  auto &inv = actor.GetInventory();
  auto *active = inv.GetActiveEntryRef();
  auto *defs = world.GetItemDefinitionStorage();
  const auto *bow = active && defs ? defs->Get(active->Id) : nullptr;
  if (!bow || !bow->Ranged.Enabled || active->broken || charge < .1f)
  {
    return false;
  }
  auto trial = inv;
  InventoryEntryRef projectile;
  if (inv.IsCreative())
  {
    projectile.empty = false;
    projectile.kind = InventoryEntryKind::Item;
    projectile.Id = bow->Ranged.AmmoId;
    projectile.count = 1;
  }
  else
  {
    size_t slot = UCreatureInventory::kSlotCount;
    for (size_t n = 0; n < UCreatureInventory::kSlotCount; ++n)
    {
      const auto &entry = trial.GetSlot(n);
      if (!entry.empty && entry.kind == InventoryEntryKind::Item &&
          entry.Id == bow->Ranged.AmmoId && !entry.IsCatalogReference())
      {
        slot = n;
        break;
      }
    }
    if (slot == UCreatureInventory::kSlotCount ||
        !trial.Take(slot, 1, projectile))
    {
      return false;
    }
  }
  WorldItem i;
  i.stack = projectile;
  i.physical = system.Profile(world, i.stack);
  i.physical.size = glm::vec3(.08f);
  i.physicalInitialized = true;
  i.throwerId = actor.GetId();
  i.position = eye + direction * .65f;
  i.velocity = direction * (12.f + charge * 22.f);
  i.arrow = true;
  i.flying = true;
  i.domain = DomainForMode(world.GetGameMode());
  i.ActionDomain = i.domain;
  i.pickupSeparated = false;
  i.damage =
      std::max(1, bow->Tool.Damage.FleshyOrMelee()) * (.3f + .7f * charge);
  const auto hit = UWorldItemPhysics::Sweep(
      system, world, eye, i.position - eye, i.physical.size * .5f,
      actor.GetId(), 0, 0);
  if (!hit.Ready || hit.Found)
  {
    return false;
  }
  auto *tool = trial.GetActiveEntryRef();
  const bool bowBroke = tool && BreaksOnWear(*tool, [&] {
    ApplyItemWear(
        *tool, *bow, 1.f / std::max(1, bow->Tool.PunchAttackUses),
        IsToolWearEnabled(world.GetGameMode(), world.GetDifficulty()));
  });
  inv = std::move(trial);
  system.Add(std::move(i));
  if (bowBroke)
  {
    PostBreakAudio(actor, bow->Id);
  }
  UAudioEvent shot;
  shot.Kind = AudioEventKind::RangedShot;
  shot.X = eye.x;
  shot.Y = eye.y;
  shot.Z = eye.z;
  shot.EntityId = static_cast<uint32_t>(actor.GetId());
  UAudioApi::Post(shot);
  return true;
}

} // namespace cutum
