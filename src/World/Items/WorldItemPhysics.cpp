#include "World/Items/WorldItemPhysics.h"
#include "Audio/AudioApi.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Influence/InfluenceApplier.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Game/Inventory/InventoryIdentity.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Physics/CollisionReadiness.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace cutum
{

namespace
{

constexpr float kDropDespawnSeconds = 300.f;
constexpr float kSelfPickupTimeoutSeconds = 1.5f;
constexpr float kMergeRadiusBlocks = 1.0f;

void PostItemAudio(AudioEventKind kind, const glm::vec3 &position,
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

WorldItemSweepHit UWorldItemPhysics::Sweep(const UWorldItemSystem &system,
                                           UWorld &world, glm::vec3 p,
                                           glm::vec3 delta, glm::vec3 half,
                                           uint64_t skip, uint64_t exclude,
                                           float dt, uint64_t contact)
{
  WorldItemSweepHit result;
  const auto low = glm::min(p, p + delta) - half;
  const auto high = glm::max(p, p + delta) + half;
  for (int x = int(std::floor(low.x + .5f));
       x <= int(std::floor(high.x + .5f)); ++x)
  {
    for (int z = int(std::floor(low.z + .5f));
         z <= int(std::floor(high.z + .5f)); ++z)
    {
      for (int y = int(std::floor(low.y + .5f));
           y <= int(std::floor(high.y + .5f)); ++y)
      {
        if (!IsCollisionRingReady(world.GetBlockWorld(), {x, y, z}, 0))
        {
          result.Ready = false;
          return result;
        }
        const auto block = world.GetBlockWorld().GetBlock({x, y, z});
        if (!world.GetBlockRegistry().BlocksMovement(block))
        {
          continue;
        }
        auto hit =
            SweepBody(p, delta, half, glm::vec3(x, y, z), glm::vec3(.5f));
        if (hit && hit->time <= result.Time)
        {
          result.Time = hit->time;
          result.Normal = hit->normal;
          result.Creature = 0;
          result.Found = true;
        }
      }
    }
  }
  CollisionVolume volume;
  volume.center = (low + high) * .5f;
  volume.halfExtents =
      (high - low) * .5f + glm::vec3(1.f + system.MaxTargetSpeed * dt);
  for (const auto &n :
       world.QueryCreatureNeighborsOverlappingVolume(volume, skip))
  {
    if (n.Id == exclude || n.Id == contact)
    {
      continue;
    }
    auto *target = world.GetCreature(n.Id);
    if (!target)
    {
      continue;
    }
    const auto v = target->GetCollisionVolume();
    const auto movement = target->GetLocomotionFacts().actualVelocity * dt;
    auto hit =
        SweepBody(p, delta, half, v.center - movement, v.halfExtents, movement);
    if (hit && hit->time < result.Time)
    {
      result.Time = hit->time;
      result.Normal = hit->normal;
      result.Creature = n.Id;
      result.Found = true;
    }
  }
  return result;
}

void UWorldItemPhysics::Settle(UWorld &world, WorldItem &i)
{
  i.velocity = {};
  i.flying = false;
  i.impactSpeedScale = 1.f;
  if (i.creatureId)
  {
    if (auto *c = world.GetCreature(i.creatureId))
    {
      c->ExternalMotion = false;
      c->GetLocomotion().Reset();
      c->GetLocomotion().BreakGroundSupport();
    }
  }
}

void UWorldItemPhysics::MoveHeldCargo(const UWorldItemSystem &system,
                                      UWorld &world, WorldItem &item,
                                      glm::vec3 desired, float dt)
{
  auto movement = desired - item.position;
  for (int plane = 0; plane < 3; ++plane)
  {
    const float distance = glm::length(movement);
    if (distance < .0001f)
    {
      return;
    }
    const auto hit =
        Sweep(system, world, item.position, movement, item.physical.size * .5f,
              item.creatureId, item.carrierId, dt);
    if (!hit.Ready)
    {
      return;
    }
    item.position += movement * std::max(0.f, hit.Time - .001f / distance);
    if (!hit.Found)
    {
      return;
    }
    movement = desired - item.position;
    movement -= hit.Normal * std::min(0.f, glm::dot(movement, hit.Normal));
  }
}

void UWorldItemPhysics::Step(UWorldItemSystem &system, UWorld &world, float dt)
{
  auto *actor = world.GetControlledCreature();
  for (auto &i : system.Items)
  {
    i.age += dt;
    i.contactCooldown = std::max(0.f, i.contactCooldown - dt);
    if (!i.creatureId && !i.carrierId && !i.stack.pinned &&
        i.age >= kDropDespawnSeconds)
    {
      i.id = 0;
      continue;
    }
    if (!i.pickupSeparated)
    {
      const UCreature *thrower =
          i.throwerId != 0 ? world.GetCreature(i.throwerId) : actor;
      if (i.age > kSelfPickupTimeoutSeconds ||
          (thrower && glm::distance(thrower->GetCollisionVolume().center,
                                    i.position) > 1.85f))
      {
        i.pickupSeparated = true;
      }
    }
    auto *creature = i.creatureId ? world.GetCreature(i.creatureId) : nullptr;
    if (i.creatureId && !creature)
    {
      if (auto *h = world.GetCreature(i.carrierId))
      {
        h->CarryHandCount = 0;
        h->ThrowCharge = 0;
      }
      i.id = 0;
      continue;
    }
    if (creature && creature == actor)
    {
      if (auto *h = world.GetCreature(i.carrierId))
      {
        h->CarryHandCount = 0;
        h->ThrowCharge = 0;
      }
      Settle(world, i);
      i.id = 0;
      continue;
    }
    if (creature)
    {
      creature->ExternalMotion = true;
    }
    if (i.carrierId)
    {
      auto *holder = world.GetCreature(i.carrierId);
      const bool holderInvalid =
          !holder ||
          (holder->IsPlayerCharacter() && world.IsPlayerDead()) ||
          (!holder->IsPlayerCharacter() &&
           !holder->GetActorCapabilities().canCarryPhysical);
      if (holderInvalid)
      {
        if (holder)
        {
          holder->CarryHandCount = 0;
          holder->ThrowCharge = 0;
        }
        i.carrierId = 0;
        i.flying = true;
        i.velocity = {};
        continue;
      }
      if (i.CarrierDomain != DomainForMode(world.GetGameMode()))
      {
        system.Release(world, *holder, glm::vec3(0, 0, 1), true);
        continue;
      }
      glm::vec3 viewEye = holder->GetEyePosition();
      glm::vec3 viewForward(0.f, 0.f, 1.f);
      if (holder == actor)
      {
        if (!world.GetControlledViewRay(viewEye, viewForward))
        {
          continue;
        }
      }
      else
      {
        const float yawRad = glm::radians(holder->GetYaw());
        const float pitchRad = glm::radians(holder->GetPitch());
        viewForward = glm::normalize(glm::vec3(
            std::sin(yawRad) * std::cos(pitchRad), std::sin(pitchRad),
            std::cos(yawRad) * std::cos(pitchRad)));
      }
      int hands = CarryHands(
          i.physical,
          StatusEffectSystem::GetEffectiveAttributes(*holder).strength,
          holder->GetCollisionSize().y);
      holder->CarryHandCount = hands;
      holder->SetBlocking(false);
      std::string throwReason;
      if (!i.creatureId && holder->ThrowCharge > 0 &&
          !system.CanThrow(world, i.stack, throwReason))
      {
        system.CancelCharge(*holder);
      }
      i.heldTime += dt;
      if (i.charge > 0)
      {
        i.charge =
            std::min(1.f, i.charge + dt / GetThrowTuning().ChargeSeconds);
      }
      holder->ThrowCharge = i.charge;
      if (world.GetGameMode() == WorldGameMode::Survival)
      {
        holder->GetVitals().fatigue =
            std::min(holder->GetVitals().maxFatigue,
                     holder->GetVitals().fatigue + dt * i.physical.mass * .08f);
      }
      float resistance =
          creature
              ? std::clamp(
                    2.f + .15f * (StatusEffectSystem::GetEffectiveAttributes(
                                      *holder)
                                      .strength -
                                  StatusEffectSystem::GetEffectiveAttributes(
                                      *creature)
                                      .strength),
                    .5f, 5.f)
              : 100000.f;
      if (!hands || i.heldTime > resistance ||
          (world.GetGameMode() == WorldGameMode::Survival &&
           holder->GetVitals().fatigue >= holder->GetVitals().maxFatigue))
      {
        system.Release(world, *holder, viewForward, true);
        continue;
      }
      const float distance =
          .85f + .65f * std::max(i.physical.size.x, i.physical.size.z);
      const auto desired =
          viewEye + viewForward * (distance - .22f * holder->ThrowCharge) +
          glm::vec3(
              0, -.45f - .25f * i.physical.size.y + .12f * holder->ThrowCharge,
              0);
      if (glm::distance(viewEye, i.position) > 4.f)
      {
        i.carrierId = 0;
        i.flying = true;
        i.velocity = {};
        holder->CarryHandCount = 0;
        holder->ThrowCharge = 0;
        continue;
      }
      MoveHeldCargo(system, world, i, desired, dt);
    }
    else if (i.flying || !i.creatureId)
    {
      const auto half = i.physical.size * .5f;
      const float gravity = UWorldItemSystem::FlightGravity(i);
      const auto delta =
          i.velocity * dt + glm::vec3(0, .5f * gravity * dt * dt, 0);
      uint64_t excluded = i.age < .25f ? i.throwerId : 0;
      if (auto *owner = world.GetCreature(i.throwerId);
          owner && glm::dot(i.position - owner->GetCollisionVolume().center,
                            i.velocity) >= 0)
      {
        excluded = i.throwerId;
      }
      auto hit = Sweep(system, world, i.position, delta, half, i.creatureId,
                       excluded, dt, i.contactCooldown > 0 ? i.lastContact : 0);
      if (!hit.Ready)
      {
        continue;
      }
      i.position += delta * std::max(0.f, hit.Time - .001f);
      i.velocity.y += gravity * dt;
      if (hit.Found)
      {
        float normalSpeed = std::max(0.f, -glm::dot(i.velocity, hit.Normal));
        if (auto *target = world.GetCreature(hit.Creature))
        {
          normalSpeed = std::max(
              0.f, -glm::dot(i.velocity -
                                 target->GetLocomotionFacts().actualVelocity,
                             hit.Normal));
        }
        float mass = i.physical.mass;
        if (hit.Creature)
        {
          if (auto *other = world.GetCreature(hit.Creature))
          {
            const float m = system.Profile(world, *other).mass;
            mass = mass * m / (mass + m);
          }
        }
        const float impactSpeed = normalSpeed * i.impactSpeedScale;
        const float damage =
            i.arrow ? i.damage
                    : ImpactDamage(mass, impactSpeed, i.physical.hardness);
        const auto sourcePos = i.position + hit.Normal * .01f;
        if (hit.Creature)
        {
          InfluenceApplier::ApplyImpact(world, hit.Creature, i.throwerId,
                                        damage, sourcePos, i.ActionDomain);
        }
        if (i.creatureId)
        {
          InfluenceApplier::ApplyImpact(
              world, i.creatureId, i.throwerId, ImpactDamage(mass, impactSpeed),
              i.position - hit.Normal, i.ActionDomain);
        }
        if (i.arrow)
        {
          PostItemAudio(AudioEventKind::ArrowImpact, i.position, 1.f, i.id);
        }
        else if (!creature && !hit.Creature && normalSpeed > 1.5f)
        {
          PostItemAudio(AudioEventKind::ItemLand, i.position,
                        std::clamp(normalSpeed / 9.f, .25f, 1.f), i.id);
        }
        i.lastContact = hit.Creature;
        i.contactCooldown = .25f;
        if (creature)
        {
          Settle(world, i);
        }
        else if (hit.Normal.y > .5f)
        {
          if (!i.arrow && -i.velocity.y > 1.2f)
          {
            i.velocity.y = -i.velocity.y * .28f;
            i.velocity.x *= .65f;
            i.velocity.z *= .65f;
            i.flying = true;
          }
          else
          {
            Settle(world, i);
          }
        }
        else if (!i.arrow)
        {
          const float vn = glm::dot(i.velocity, hit.Normal);
          if (vn < 0.f)
          {
            i.velocity -= 1.3f * vn * hit.Normal;
          }
          i.velocity *= .6f;
          i.flying = true;
        }
        else
        {
          i.velocity = {};
          i.flying = true;
        }
        if (i.arrow)
        {
          i.arrow = false;
          i.age = 0;
        }
      }
      else
      {
        i.flying = true;
        auto fluid = world.SampleFluidPhysicsVolume({i.position, half});
        if (fluid.inFluid)
        {
          i.velocity *= std::exp(-5.f * dt);
        }
      }
    }
    if (creature)
    {
      if (auto *live = world.GetCreature(i.creatureId))
      {
        live->SetBodyOrigin(i.position -
                            glm::vec3(0, i.physical.size.y * .5f, 0));
        if (!i.carrierId && !i.flying)
        {
          i.id = 0;
        }
      }
    }
    const bool readyForPickup =
        (!i.flying && i.age > .7f) || (i.throwerId == 0 && i.age > .35f);
    if (!i.creatureId && !i.carrierId && readyForPickup)
    {
      bool pickedByControlled = false;
      if (actor && glm::distance(actor->GetBodyOrigin(), i.position) < 1.75f)
      {
        auto &inv = actor->GetInventory();
        if (i.domain != DomainForMode(world.GetGameMode()))
        {
          system.Feedback = i.domain == InventoryDomain::Creative
                                ? "Creative item: switch mode to pick up"
                                : "Survival item: switch mode to pick up";
          system.FeedbackTime = 2;
          continue;
        }
        if (i.pickupSeparated || i.throwerId != actor->GetId())
        {
          inv.SetItemDefinitions(world.GetItemDefinitionStorage());
          auto accepted = inv.Insert(i.stack);
          system.Feedback =
              accepted.transferred
                  ? "+" + std::to_string(accepted.transferred) + " " +
                        UWorldItemSystem::PickupDisplayName(world, i.stack)
                  : "Backpack full: item remains in world";
          system.FeedbackTime = 2.f;
          if (accepted.transferred)
          {
            UAudioEvent pickup;
            pickup.Kind = AudioEventKind::Pickup;
            pickup.X = i.position.x;
            pickup.Y = i.position.y;
            pickup.Z = i.position.z;
            UAudioApi::Post(pickup);
            i.stack.count = accepted.remainder;
            if (!accepted.remainder)
            {
              i.id = 0;
              pickedByControlled = true;
            }
            else
            {
              i.stack.instanceId = InventoryInstanceIdentity(0);
            }
          }
        }
      }
      // Multi-Actor auto-pickup: autonomous bots / other actors with
      // canPickupItems pick up nearby drops in the active game-mode domain.
      if (!pickedByControlled && i.id != 0 &&
          i.domain == DomainForMode(world.GetGameMode()))
      {
        std::vector<CreatureId> candidateIds =
            world.CreaturesInRadius(i.position, 2.0f);
        for (const auto &pInfo : world.QueryPlayersInRadius(i.position, 2.0f))
        {
          if (pInfo.Id != 0)
            candidateIds.push_back(pInfo.Id);
        }
        for (const CreatureId cid : candidateIds)
        {
          if (actor && cid == actor->GetId())
          {
            continue;
          }
          UCreature *picker = world.GetCreature(cid);
          if (!picker || !picker->GetActorCapabilities().canPickupItems ||
              glm::distance(picker->GetBodyOrigin(), i.position) >= 1.75f)
          {
            continue;
          }
          if (!i.pickupSeparated && i.throwerId == picker->GetId())
          {
            continue;
          }
          auto &inv = picker->GetInventory();
          inv.SetItemDefinitions(world.GetItemDefinitionStorage());
          auto accepted = inv.Insert(i.stack);
          if (accepted.transferred)
          {
            UAudioEvent pickup;
            pickup.Kind = AudioEventKind::Pickup;
            pickup.X = i.position.x;
            pickup.Y = i.position.y;
            pickup.Z = i.position.z;
            pickup.EntityId = static_cast<std::uint32_t>(picker->GetId());
            UAudioApi::Post(pickup);
            i.stack.count = accepted.remainder;
            if (!accepted.remainder)
            {
              i.id = 0;
              break;
            }
            i.stack.instanceId = InventoryInstanceIdentity(0);
          }
        }
      }
    }
  }
  system.Items.erase(
      std::remove_if(system.Items.begin(), system.Items.end(),
                     [](const auto &i) { return i.id == 0; }),
      system.Items.end());
}

void UWorldItemPhysics::Tick(UWorldItemSystem &system, UWorld &world, float dt)
{
  system.FeedbackTime = std::max(0.f, system.FeedbackTime - std::max(0.f, dt));
  if (system.FeedbackTime == 0)
  {
    system.Feedback.clear();
  }
  auto *actor = world.GetControlledCreature();
  if (actor && !system.HasCargo(actor->GetId()))
  {
    actor->CarryHandCount = 0;
    actor->ThrowCharge = 0;
  }
  std::unordered_set<uint64_t> bodies;
  for (const auto &i : system.Items)
  {
    if (i.creatureId)
    {
      bodies.insert(i.creatureId);
    }
  }
  for (const auto &i : system.Dormant)
  {
    if (i.creatureId)
    {
      bodies.insert(i.creatureId);
    }
  }
  for (const auto &i : system.Pending)
  {
    if (i.creatureId)
    {
      bodies.insert(i.creatureId);
    }
  }
  system.MaxTargetSpeed = 0;
  world.ForEachCreature(
      [&](UCreature &c)
      {
        const float speed = glm::length(c.GetLocomotionFacts().actualVelocity);
        if (std::isfinite(speed))
        {
          system.MaxTargetSpeed = std::max(system.MaxTargetSpeed, speed);
        }
        if (c.ExternalMotion && !bodies.count(c.GetId()))
        {
          c.ExternalMotion = false;
          c.GetLocomotion().Reset();
          c.ClearIntent();
        }
      });

  system.SleepProbeClock += std::max(0.f, dt);
  const bool probeSupport = system.SleepProbeClock >= .25f;
  if (probeSupport)
  {
    system.SleepProbeClock = 0;
  }
  for (auto it = system.Dormant.begin(); it != system.Dormant.end();)
  {
    it->age += std::max(0.f, dt);
    if (!it->creatureId && !it->carrierId && !it->stack.pinned &&
        it->age >= kDropDespawnSeconds)
    {
      it = system.Dormant.erase(it);
      continue;
    }
    if (!it->pickupSeparated &&
        (it->age > kSelfPickupTimeoutSeconds ||
         (actor && glm::distance(actor->GetCollisionVolume().center,
                                 it->position) > 1.85f)))
    {
      it->pickupSeparated = true;
    }
    if (it->throwerId != 0 && it->age > 2.f)
    {
      it->throwerId = 0;
      system.DormantDirty = true;
    }
    if (actor && !it->flying && !it->carrierId && it->age > .7f &&
        it->domain == DomainForMode(world.GetGameMode()) &&
        (it->pickupSeparated || it->throwerId != actor->GetId()) &&
        glm::distance(actor->GetBodyOrigin(), it->position) < 1.75f)
    {
      auto accepted = actor->GetInventory().Insert(it->stack);
      system.Feedback =
          accepted.transferred
              ? "+" + std::to_string(accepted.transferred) + " " +
                    UWorldItemSystem::PickupDisplayName(world, it->stack)
              : "Backpack full: item remains in world";
      system.FeedbackTime = 2.f;
      if (accepted.transferred)
      {
        UAudioEvent pickup;
        pickup.Kind = AudioEventKind::Pickup;
        pickup.X = it->position.x;
        pickup.Y = it->position.y;
        pickup.Z = it->position.z;
        UAudioApi::Post(pickup);
        it->stack.count = accepted.remainder;
        if (accepted.remainder)
        {
          it->stack.instanceId = InventoryInstanceIdentity(0);
        }
      }
      if (!it->stack.count)
      {
        it = system.Dormant.erase(it);
        continue;
      }
    }
    if (probeSupport && !it->flying && actor &&
        glm::distance(actor->GetBodyOrigin(), it->position) < 48.f)
    {
      const auto support =
          Sweep(system, world, it->position, {0, -.04f, 0},
                it->physical.size * .5f, 0, actor->GetId(), 0);
      if (support.Ready && !support.Found)
      {
        it->flying = true;
      }
    }
    if (system.Items.size() < 512 &&
        (it->carrierId || it->creatureId ||
         (it->flying && actor &&
          glm::distance(actor->GetBodyOrigin(), it->position) < 48.f)))
    {
      system.Items.push_back(std::move(*it));
      it = system.Dormant.erase(it);
    }
    else
    {
      ++it;
    }
  }
  while (system.Items.size() < 512 && !system.Pending.empty())
  {
    system.Items.push_back(std::move(system.Pending.back()));
    system.Pending.pop_back();
  }
  for (auto &i : system.Items)
  {
    if (!i.creatureId && !i.physicalInitialized)
    {
      i.physical = system.Profile(world, i.stack);
      i.physicalInitialized = true;
    }
  }
  system.Accumulator = std::min(.15f, system.Accumulator + std::max(0.f, dt));
  system.Ticking = true;
  while (system.Accumulator >= 1.f / 60)
  {
    Step(system, world, 1.f / 60);
    system.Accumulator -= 1.f / 60;
  }
  system.Ticking = false;
  for (auto it = system.Items.begin(); it != system.Items.end();)
  {
    if (!it->creatureId && !it->carrierId && !it->flying)
    {
      system.Dormant.push_back(std::move(*it));
      system.DormantDirty = true;
      it = system.Items.erase(it);
    }
    else
    {
      ++it;
    }
  }
  if (system.DormantDirty)
  {
    CoalesceDormant(system, world);
  }
  if (!system.Items.empty())
  {
    world.SyncPhysicalCreatureIndex();
  }
}

void UWorldItemPhysics::CoalesceDormant(UWorldItemSystem &system, UWorld &world)
{
  system.DormantDirty = false;
  std::vector<WorldItem> compact;
  compact.reserve(system.Dormant.size());
  const auto *defs = world.GetItemDefinitionStorage();
  const auto stackLimit = [&](const InventoryEntryRef &stack) -> int
  {
    if (stack.kind == InventoryEntryKind::Block)
    {
      return 64;
    }
    if (stack.kind == InventoryEntryKind::Item && defs)
    {
      if (const auto *def = defs->Get(stack.Id))
      {
        return def->StackMax;
      }
    }
    return 1;
  };
  const auto canMergeInto = [](const WorldItem &target,
                               const WorldItem &incoming, int limit) -> bool
  {
    if (target.creatureId || target.carrierId || target.throwerId ||
        target.stack.pinned || target.velocity != glm::vec3(0))
    {
      return false;
    }
    if (target.stack.count >= limit || target.domain != incoming.domain ||
        target.ActionDomain != incoming.ActionDomain)
    {
      return false;
    }
    if (target.stack.kind != incoming.stack.kind ||
        target.stack.Id != incoming.stack.Id ||
        target.stack.broken != incoming.stack.broken ||
        std::abs(target.stack.wear - incoming.stack.wear) > 1e-4f ||
        target.stack.contentsId != incoming.stack.contentsId ||
        target.stack.contentsUnits != incoming.stack.contentsUnits)
    {
      return false;
    }
    return glm::distance(target.position, incoming.position) <=
           kMergeRadiusBlocks;
  };
  for (auto &body : system.Dormant)
  {
    const int limit = stackLimit(body.stack);
    if (body.creatureId || body.carrierId || body.throwerId ||
        body.stack.pinned || limit <= 1 || body.velocity != glm::vec3(0))
    {
      compact.push_back(std::move(body));
      continue;
    }
    for (auto &target : compact)
    {
      if (body.stack.count <= 0)
      {
        break;
      }
      if (!canMergeInto(target, body, limit))
      {
        continue;
      }
      const int room = limit - target.stack.count;
      const int take = std::min(room, body.stack.count);
      target.stack.count += take;
      body.stack.count -= take;
      target.age = std::min(target.age, body.age);
    }
    if (body.stack.count > 0)
    {
      compact.push_back(std::move(body));
    }
  }
  system.Dormant = std::move(compact);
}

} // namespace cutum
