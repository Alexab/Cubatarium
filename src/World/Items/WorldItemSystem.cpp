#include "World/Items/WorldItemSystem.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Game/Inventory/InventoryIdentity.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemActions.h"
#include "World/Items/WorldItemPhysics.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <stdexcept>
#include <unordered_set>

namespace cutum
{

nlohmann::json UWorldItemSystem::SerializeBody(const WorldItem &i)
{
  const auto &e = i.stack;
  return {
      {"id", i.id},
      {"item", e.Id},
      {"kind", int(e.kind)},
      {"count", e.count},
      {"wear", e.wear},
      {"broken", e.broken},
      {"instance", e.instanceId},
      {"contents", e.contentsId},
      {"units", e.contentsUnits},
      {"pinned", e.pinned},
      {"creature", i.creatureId},
      {"carrier", i.carrierId},
      {"thrower", i.throwerId},
      {"position", {i.position.x, i.position.y, i.position.z}},
      {"velocity", {i.velocity.x, i.velocity.y, i.velocity.z}},
      {"mass", i.physical.mass},
      {"hardness", i.physical.hardness},
      {"size", {i.physical.size.x, i.physical.size.y, i.physical.size.z}},
      {"last_contact", i.lastContact},
      {"contact_cooldown", i.contactCooldown},
      {"age", i.age},
      {"held_time", i.heldTime},
      {"charge", i.charge},
      {"motion", i.carrierId ? "held"
                 : i.flying  ? "flight"
                             : "resting"},
      {"flying", i.flying},
      {"arrow", i.arrow},
      {"damage", i.damage},
      {"impact_speed_scale", i.impactSpeedScale},
      {"domain",
       i.domain == InventoryDomain::Creative ? "creative" : "survival"},
      {"action_domain",
       i.ActionDomain == InventoryDomain::Creative ? "creative" : "survival"},
      {"carrier_domain",
       i.CarrierDomain == InventoryDomain::Creative ? "creative" : "survival"},
      {"pickup_separated", i.pickupSeparated}};
}

std::string UWorldItemSystem::PickupDisplayName(const UWorld &world,
                                                const InventoryEntryRef &stack)
{
  if (stack.kind == InventoryEntryKind::Item)
  {
    if (const auto *defs = world.GetItemDefinitionStorage())
    {
      if (const auto *def = defs->Get(stack.Id);
          def && !def->DisplayName.empty())
      {
        return def->DisplayName;
      }
    }
  }
  else if (stack.kind == InventoryEntryKind::Block)
  {
    const auto &registry = world.GetBlockRegistry();
    if (const auto *blocks = registry.GetDefinitions())
    {
      if (const auto *def =
              blocks->GetById(registry.GetIdByTypeName(stack.Id));
          def && !def->DisplayName.empty())
      {
        return def->DisplayName;
      }
    }
  }
  std::string name = stack.Id;
  for (char &c : name)
  {
    if (c == '_')
    {
      c = ' ';
    }
  }
  return name;
}

bool UWorldItemSystem::ReserveDrops(size_t count)
{
  try
  {
    Items.reserve(512);
    Pending.reserve(512);
    Dormant.reserve(Dormant.size() + count);
    return true;
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
}

int UWorldItemSystem::Add(WorldItem item)
{
  if (!item.creatureId && !item.stack.empty)
  {
    item.stack.instanceId = InventoryInstanceIdentity(item.stack.instanceId);
  }
  if (item.id < 0 || item.id == INT_MAX || (!item.id && NextId == INT_MAX))
  {
    throw std::overflow_error("Physical body identifier exhausted");
  }
  if (!item.id)
  {
    item.id = NextId++;
  }
  else
  {
    NextId = std::max(NextId, item.id + 1);
  }
  DormantDirty = true;
  const int id = item.id;
  if (item.carrierId && !Ticking && Items.size() >= 512)
  {
    auto candidate =
        std::find_if(Items.begin(), Items.end(),
                     [](const WorldItem &body) { return !body.carrierId; });
    if (candidate != Items.end())
    {
      Dormant.push_back(std::move(*candidate));
      Items.erase(candidate);
    }
  }
  if (Items.size() >= 512)
  {
    Dormant.push_back(std::move(item));
  }
  else if (Ticking && Pending.size() < 512)
  {
    Pending.push_back(std::move(item));
  }
  else if (Ticking)
  {
    Dormant.push_back(std::move(item));
  }
  else
  {
    Items.push_back(std::move(item));
  }
  return id;
}

int UWorldItemSystem::Spawn(const glm::vec3 &position, const std::string &id,
                            int count, bool block, InventoryDomain domain)
{
  InventoryEntryRef e;
  e.empty = false;
  e.kind = block ? InventoryEntryKind::Block : InventoryEntryKind::Item;
  e.Id = id;
  e.count = count;
  return SpawnStack(position, e, domain);
}

int UWorldItemSystem::SpawnStack(glm::vec3 position, InventoryEntryRef e,
                                 InventoryDomain domain, uint64_t thrower)
{
  if (e.empty || e.IsCatalogReference() || e.Id.empty() || e.count <= 0)
  {
    return 0;
  }
  WorldItem i;
  i.stack = std::move(e);
  i.position = position + (i.stack.kind == InventoryEntryKind::Block
                               ? glm::vec3(0.f, .25f, 0.f)
                               : glm::vec3(0, .2f, 0));
  if (i.stack.kind == InventoryEntryKind::Block && thrower == 0)
  {
    const uint32_t h1 =
        static_cast<uint32_t>(NextId) * 2654435761u ^
        static_cast<uint32_t>(std::floor(position.x * 16.f)) * 2246822519u ^
        static_cast<uint32_t>(std::floor(position.z * 16.f)) * 3266489917u;
    const uint32_t h2 = h1 * 668265263u ^ (h1 >> 13);
    const float u1 = static_cast<float>(h1 & 0xFFFFu) / 65535.f;
    const float u2 = static_cast<float>(h2 & 0xFFFFu) / 65535.f;
    const float angle = u1 * 6.2831853f;
    const float horiz = 0.55f + u2 * 0.55f;
    i.velocity = glm::vec3(std::cos(angle) * horiz, 1.85f + u2 * 0.45f,
                           std::sin(angle) * horiz);
  }
  i.flying = true;
  i.domain = domain;
  i.ActionDomain = domain;
  i.CarrierDomain = domain;
  i.throwerId = thrower;
  i.pickupSeparated = thrower == 0;
  return Add(std::move(i));
}

PhysicalProfile UWorldItemSystem::Profile(const UWorld &world,
                                          const InventoryEntryRef &e) const
{
  if (e.kind == InventoryEntryKind::Item)
  {
    if (const auto *defs = world.GetItemDefinitionStorage())
    {
      if (const auto *d = defs->Get(e.Id))
      {
        auto p = d->Physical;
        p.mass += e.contentsUnits * (e.Id == "bucket" ? 4.f : .25f);
        return p;
      }
    }
  }
  PhysicalProfile p;
  p.size = glm::vec3(.25f);
  p.mass = e.Id.find("wood") != std::string::npos ||
                   e.Id.find("log") != std::string::npos ||
                   e.Id.find("dirt") != std::string::npos ||
                   e.Id.find("sand") != std::string::npos ||
                   e.Id.find("leaves") != std::string::npos
               ? .8f
               : 1.5f;
  if (e.Id.find("steel") != std::string::npos ||
      e.Id.find("metal") != std::string::npos ||
      e.Id.find("iron") != std::string::npos)
  {
    p.mass = 3.f;
  }
  return p;
}

PhysicalProfile UWorldItemSystem::Profile(const UWorld &world,
                                          const UCreature &creature) const
{
  PhysicalProfile p;
  p.size = creature.GetCollisionSize();
  p.mass = std::max(.1f, p.size.x * p.size.y * p.size.z * 14.f);
  for (const auto &row : creature.GetInventory().GetHotbars())
  {
    for (const auto &s : row.slots)
    {
      if (!s.empty && !s.entry.empty && !s.entry.IsCatalogReference() &&
          s.entry.count > 0)
      {
        p.mass += Profile(world, s.entry).mass * s.entry.count;
      }
    }
  }
  for (const auto &e : creature.GetInventory().GetRecovery())
  {
    if (!e.empty && !e.IsCatalogReference() && e.count > 0)
    {
      p.mass += Profile(world, e).mass * e.count;
    }
  }
  for (size_t i = 0; i < 4; ++i)
  {
    const auto &e = creature.GetInventory().GetEquippedArmor(i);
    if (!e.empty)
    {
      p.mass += Profile(world, e).mass;
    }
  }
  const auto &off = creature.GetInventory().GetEquippedOffhand();
  if (!off.empty)
  {
    p.mass += Profile(world, off).mass;
  }
  return p;
}

void UWorldItemSystem::HandleDeath(UWorld &world, UCreature &creature)
{
  if (creature.IsPlayerCharacter() || !Deaths.insert(creature.GetId()).second)
  {
    return;
  }
  const auto domain = DamageDomain.value_or(DomainForMode(world.GetGameMode()));
  if (const auto *def = world.GetCreatureDefinition(creature.GetTypeId());
      def && !creature.GetBond().IsYoung())
  {
    for (const auto &drop : def->drops)
    {
      Spawn(creature.GetBodyOrigin(), drop.itemId, drop.count, false, domain);
    }
  }
  auto inventory = creature.GetInventory();
  for (bool creative : {false, true})
  {
    inventory.SetCreative(creative);
    const auto ownDomain =
        creative ? InventoryDomain::Creative : InventoryDomain::Survival;
    auto spill = [&](const InventoryEntryRef &e)
    {
      if (!e.empty && !e.IsCatalogReference())
      {
        SpawnStack(creature.GetBodyOrigin(), e, ownDomain);
      }
    };
    for (size_t slot = 0; slot < UCreatureInventory::kSlotCount; ++slot)
    {
      spill(inventory.GetSlot(slot));
    }
    for (size_t slot = 0; slot < 4; ++slot)
    {
      spill(inventory.GetEquippedArmor(slot));
    }
    spill(inventory.GetEquippedOffhand());
    for (const auto &e : inventory.GetRecovery())
    {
      spill(e);
    }
  }
}

void UWorldItemSystem::ReconcileOwnership(UWorld &world)
{
  world.ForEachCreature(
      [&](UCreature &creature)
      {
        auto &inventory = creature.GetInventory();
        nlohmann::json state;
        inventory.SerializeToJson(state);
        bool changed = false;
        const auto *defs = world.GetItemDefinitionStorage();
        auto normalize = [&](nlohmann::json &entry, const char *recovery)
        {
          if (entry.value("empty", true))
          {
            return;
          }
          const auto kind = entry.value("kind", std::string("block"));
          const auto id = entry.value("id", std::string{});
          const bool known =
              kind == "item" ? defs && defs->Get(id)
              : kind == "block"
                  ? world.GetBlockRegistry().GetPackBlockIdByTypeName(id) !=
                        BLOCK_AIR
                  : true;
          if (known)
          {
            return;
          }
          state[recovery].push_back(entry);
          entry = {{"empty", true}};
          state["inventory_migration_warnings"].push_back(
              "unknown_definition:" + id);
          changed = true;
        };
        for (const auto &pair : {std::pair<const char *, const char *>{
                                     "owned_slots", "inventory_recovery"},
                                 {"creative_slots", "creative_recovery"},
                                 {"equipped_armor", "inventory_recovery"},
                                 {"creative_armor", "creative_recovery"}})
        {
          for (auto &entry : state[pair.first])
          {
            normalize(entry, pair.second);
          }
        }
        normalize(state["equipped_offhand"], "inventory_recovery");
        normalize(state["creative_offhand"], "creative_recovery");
        if (changed)
        {
          inventory.DeserializeFromJson(state);
        }
      });

  std::unordered_set<uint64_t> owned;
  world.ForEachCreature(
      [&](const UCreature &creature)
      {
        auto inv = creature.GetInventory();
        for (bool creative : {false, true})
        {
          inv.SetCreative(creative);
          auto remember = [&](const InventoryEntryRef &e)
          {
            if (!e.empty && !e.IsCatalogReference() && e.instanceId)
            {
              owned.insert(e.instanceId);
            }
          };
          for (size_t n = 0; n < 40; ++n)
          {
            remember(inv.GetSlot(n));
          }
          for (size_t n = 0; n < 4; ++n)
          {
            remember(inv.GetEquippedArmor(n));
          }
          remember(inv.GetEquippedOffhand());
          for (const auto &e : inv.GetRecovery())
          {
            remember(e);
          }
        }
      });

  auto validate = [&](auto &list)
  {
    for (auto it = list.begin(); it != list.end();)
    {
      bool duplicate = false;
      bool ambiguous = false;
      if (!it->creatureId)
      {
        const auto *defs = world.GetItemDefinitionStorage();
        ambiguous = (it->stack.kind == InventoryEntryKind::Item &&
                     (!defs || !defs->Get(it->stack.Id))) ||
                    (it->stack.kind == InventoryEntryKind::Block &&
                     world.GetBlockRegistry().GetPackBlockIdByTypeName(
                         it->stack.Id) == BLOCK_AIR);
        if (it->stack.instanceId && !owned.insert(it->stack.instanceId).second)
        {
          ambiguous = true;
          duplicate = true;
        }
      }
      if (ambiguous)
      {
        auto record = SerializeBody(*it);
        record["recovery_reason"] =
            duplicate ? "duplicate_instance" : "unknown_definition";
        PhysicalRecovery.push_back(record);
        it = list.erase(it);
      }
      else
      {
        ++it;
      }
    }
  };
  validate(Items);
  validate(Pending);
  validate(Dormant);
  if (!PhysicalRecovery.empty())
  {
    Feedback = "Unresolved world property preserved in recovery";
    FeedbackTime = 10.f;
  }
}

void UWorldItemSystem::ReleaseCarrier(UWorld &world, uint64_t carrier)
{
  UWorldItemActions::ReleaseCarrier(*this, world, carrier);
}

bool UWorldItemSystem::DropFromActor(UWorld &world, UCreature &actor,
                                     const InventoryEntryRef &entry,
                                     std::string &reason)
{
  return UWorldItemActions::DropFromActor(*this, world, actor, entry, reason);
}

bool UWorldItemSystem::HasCargo(uint64_t id) const
{
  for (const auto &i : Items)
  {
    if (i.carrierId == id)
    {
      return true;
    }
  }
  return false;
}

bool UWorldItemSystem::Grab(UWorld &world, UCreature &actor, glm::vec3 eye,
                            glm::vec3 direction, std::string &reason)
{
  return UWorldItemActions::Grab(*this, world, actor, eye, direction, reason);
}

bool UWorldItemSystem::Grab(UWorld &world, UCreature &actor,
                            const PlayerAimRay &ray, std::string &reason)
{
  return UWorldItemActions::Grab(*this, world, actor, ray, reason);
}

bool UWorldItemSystem::CanThrow(UWorld &world, const InventoryEntryRef &entry,
                                std::string &reason) const
{
  return UWorldItemActions::CanThrow(world, entry, reason);
}

bool UWorldItemSystem::BeginThrow(UWorld &world, UCreature &actor,
                                  std::string &reason)
{
  return UWorldItemActions::BeginThrow(*this, world, actor, reason);
}

void UWorldItemSystem::SetThrowCharge(UCreature &actor, float charge)
{
  UWorldItemActions::SetThrowCharge(*this, actor, charge);
}

void UWorldItemSystem::CancelCharge(UCreature &actor)
{
  UWorldItemActions::CancelCharge(*this, actor);
}

bool UWorldItemSystem::Release(UWorld &world, UCreature &actor,
                               glm::vec3 direction, bool gentle)
{
  return UWorldItemActions::Release(*this, world, actor, direction, gentle);
}

bool UWorldItemSystem::FireArrow(UWorld &world, UCreature &actor, glm::vec3 eye,
                                 glm::vec3 direction, float charge)
{
  return UWorldItemActions::FireArrow(*this, world, actor, eye, direction,
                                      charge);
}

void UWorldItemSystem::Tick(UWorld &world, float dt)
{
  UWorldItemPhysics::Tick(*this, world, dt);
}

void UWorldItemSystem::ForEachRenderItemMotion(
    const std::function<void(glm::vec3, glm::vec3, float)> &visit) const
{
  for (const auto *list : {&Items, &Dormant})
  {
    for (const auto &item : *list)
    {
      if (!item.creatureId)
      {
        visit(item.position, item.velocity,
              item.flying && !item.carrierId ? FlightGravity(item) : 0);
      }
    }
  }
}

void UWorldItemSystem::Clear()
{
  Items.clear();
  Pending.clear();
  Dormant.clear();
  Deaths.clear();
  PhysicalRecovery = nlohmann::json::array();
  Accumulator = 0;
  SleepProbeClock = 0;
  Feedback.clear();
  FeedbackTime = 0;
  NextId = 1;
}

void UWorldItemSystem::Serialize(nlohmann::json &root) const
{
  auto rows = nlohmann::json::array();
  auto add = [&](const auto &list)
  {
    for (const auto &i : list)
    {
      rows.push_back(SerializeBody(i));
    }
  };
  add(Items);
  add(Pending);
  add(Dormant);
  root["world_physical_v2"] = rows;
  root["physical_deaths"] = Deaths;
  root["physical_recovery"] = PhysicalRecovery;
}

void UWorldItemSystem::Deserialize(const nlohmann::json &root)
{
  Clear();
  const char *key = root.contains("world_physical_v2") ? "world_physical_v2"
                                                       : "world_physical_v1";
  if (!root.contains(key) || !root[key].is_array())
  {
    return;
  }
  std::unordered_set<uint64_t> bodies;
  std::unordered_set<uint64_t> holders;
  Deaths = root.value("physical_deaths", std::unordered_set<uint64_t>{});
  auto rows = root[key];
  if (root.contains("physical_recovery") &&
      root["physical_recovery"].is_array())
  {
    for (const auto &row : root["physical_recovery"])
    {
      rows.push_back(row);
    }
  }
  for (const auto &j : rows)
  {
    try
    {
      const auto recoveryReason = j.value("recovery_reason", std::string{});
      if (recoveryReason == "duplicate_instance" ||
          recoveryReason == "duplicate_entity")
      {
        PhysicalRecovery.push_back(j);
        continue;
      }
      WorldItem i;
      if (root.contains("world_physical_v2") && j.contains("id"))
      {
        i.id = j.at("id").get<int>();
      }
      i.stack.Id = j.value("item", "");
      i.stack.kind = InventoryEntryKind(std::clamp(j.value("kind", 4), 0, 4));
      i.stack.empty = i.stack.Id.empty();
      i.stack.count = std::max(1, j.value("count", 1));
      i.stack.wear = std::clamp(j.value("wear", 0.f), 0.f, 1.f);
      i.stack.broken = j.value("broken", false);
      i.stack.instanceId = j.value("instance", uint64_t{0});
      i.stack.contentsId = j.value("contents", "");
      i.stack.contentsUnits = std::max(0, j.value("units", 0));
      i.stack.pinned = j.value("pinned", false);
      i.creatureId = j.value("creature", uint64_t{0});
      i.carrierId = j.value("carrier", uint64_t{0});
      i.throwerId = j.value("thrower", uint64_t{0});
      for (int a = 0; a < 3; ++a)
      {
        i.position[a] = j.at("position").at(a).get<float>();
        i.velocity[a] = j.at("velocity").at(a).get<float>();
        i.physical.size[a] =
            std::clamp(j.at("size").at(a).get<float>(), .02f, 5.f);
      }
      i.physical.hardness = std::clamp(j.value("hardness", 1.f), 0.f, 4.f);
      i.physical.mass = std::clamp(j.value("mass", 1.f), .01f, 100000.f);
      i.physicalInitialized = true;
      i.lastContact = j.value("last_contact", uint64_t{0});
      i.contactCooldown = j.value("contact_cooldown", 0.f);
      i.age = j.value("age", 0.f);
      i.heldTime = j.value("held_time", 0.f);
      i.charge = 0;
      i.flying = j.value("flying", false);
      i.arrow = j.value("arrow", false);
      i.damage = j.value("damage", 0.f);
      i.impactSpeedScale =
          std::clamp(j.value("impact_speed_scale", 1.f), 0.f, 1.f);
      i.domain = j.value("domain", j.value("creative_copy", false)
                                       ? std::string("creative")
                                       : std::string("survival")) == "creative"
                     ? InventoryDomain::Creative
                     : InventoryDomain::Survival;
      i.ActionDomain =
          j.value("action_domain", i.domain == InventoryDomain::Creative
                                       ? std::string("creative")
                                       : std::string("survival")) == "creative"
              ? InventoryDomain::Creative
              : InventoryDomain::Survival;
      i.CarrierDomain =
          j.value("carrier_domain", i.domain == InventoryDomain::Creative
                                        ? std::string("creative")
                                        : std::string("survival")) == "creative"
              ? InventoryDomain::Creative
              : InventoryDomain::Survival;
      i.pickupSeparated = j.value("pickup_separated", true);
      if ((i.creatureId && (!i.stack.empty || i.arrow)) ||
          (!i.creatureId && (i.stack.empty ||
                             (i.stack.kind != InventoryEntryKind::Item &&
                              i.stack.kind != InventoryEntryKind::Block) ||
                             j.value("count", 1) <= 0)))
      {
        PhysicalRecovery.push_back(j);
        continue;
      }
      bool valid = true;
      for (int axis = 0; axis < 3; ++axis)
      {
        valid = valid && std::isfinite(i.position[axis]) &&
                std::isfinite(i.velocity[axis]) &&
                std::isfinite(i.physical.size[axis]);
      }
      if (!valid || !std::isfinite(i.physical.mass) || i.physical.mass <= 0 ||
          glm::any(glm::lessThanEqual(i.physical.size, glm::vec3(0))))
      {
        PhysicalRecovery.push_back(j);
        continue;
      }
      if (i.creatureId && !bodies.insert(i.creatureId).second)
      {
        auto duplicate = j;
        duplicate["recovery_reason"] = "duplicate_entity";
        PhysicalRecovery.push_back(duplicate);
        continue;
      }
      if (i.carrierId &&
          (!holders.insert(i.carrierId).second || i.carrierId == i.creatureId))
      {
        i.carrierId = 0;
        i.flying = true;
        i.velocity = {};
      }
      if (i.creatureId || !i.stack.empty)
      {
        Add(std::move(i));
      }
    }
    catch (const nlohmann::json::exception &)
    {
      PhysicalRecovery.push_back(j);
    }
  }
}

} // namespace cutum
