#include "Game/Npc/NpcInteractionRouter.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Factions/FactionSystem.h"
#include "Game/Economy/TradeService.h"
#include "World/Core/World.h"
#include "World/Poi/WorldPoiRegistry.h"
#include <cmath>
#include <sstream>

namespace cutum
{

namespace
{

const char *CompassDirection(float dx, float dz) noexcept
{
  if (std::abs(dx) < 8.f && std::abs(dz) < 8.f)
    return "nearby";
  const float angle = std::atan2(dz, dx); // radians
  const int oct =
      static_cast<int>(std::floor((angle + 3.14159265f) / (3.14159265f / 4.f) + 0.5f)) &
      7;
  static constexpr const char *kDirs[8] = {"west", "northwest", "north",
                                           "northeast", "east", "southeast",
                                           "south", "southwest"};
  return kDirs[oct];
}

int GiftReputationValue(const std::string &itemId) noexcept
{
  if (itemId == "coin")
    return 5;
  if (itemId == "cooked_meat" || itemId == "cooked_fish" || itemId == "bread")
    return 6;
  if (itemId == "apple" || itemId == "raw_fish" || itemId == "wool" ||
      itemId == "iron_ingot")
    return 4;
  return 2;
}

} // namespace

bool UTradeService::ExecuteBuyInWorld(UWorld &world, CreatureId playerId,
                                      CreatureId npcId, size_t offerIndex,
                                      int count, std::string &outMessage)
{
  if (!UNpcInteractionRouter::CanInteract(world, playerId, npcId))
  {
    outMessage = "NPC out of reach or hostile";
    return false;
  }
  UCreature *player = world.GetCreature(playerId);
  UCreature *npc = world.GetCreature(npcId);
  if (!player || !npc || !npc->IsScenarioNpc())
  {
    outMessage = "NPC unavailable";
    return false;
  }
  const FactionId faction = world.ResolveCreatureFaction(*npc);
  const int rep = world.GetFactionSystem().GetReputation(playerId, faction);
  const int day =
      static_cast<int>(world.GetWeatherSimulationTimeSec() / 600.0);
  const bool ok =
      ExecuteBuy(player->GetInventory(), npc->GetInventory(), npcId,
                 npc->GetNpcProfile().RoleId, offerIndex, count, rep, day,
                 outMessage);
  if (ok)
  {
    world.GetFactionSystem().AdjustReputation(playerId, faction, 1);
    world.PushHudMessage(outMessage);
  }
  return ok;
}

bool UTradeService::ExecuteSellInWorld(UWorld &world, CreatureId playerId,
                                       CreatureId npcId, size_t offerIndex,
                                       int count, std::string &outMessage)
{
  if (!UNpcInteractionRouter::CanInteract(world, playerId, npcId))
  {
    outMessage = "NPC out of reach or hostile";
    return false;
  }
  UCreature *player = world.GetCreature(playerId);
  UCreature *npc = world.GetCreature(npcId);
  if (!player || !npc || !npc->IsScenarioNpc())
  {
    outMessage = "NPC unavailable";
    return false;
  }
  const FactionId faction = world.ResolveCreatureFaction(*npc);
  const int rep = world.GetFactionSystem().GetReputation(playerId, faction);
  const int day =
      static_cast<int>(world.GetWeatherSimulationTimeSec() / 600.0);
  const bool ok =
      ExecuteSell(player->GetInventory(), npc->GetInventory(), npcId,
                  npc->GetNpcProfile().RoleId, offerIndex, count, rep, day,
                  outMessage);
  if (ok)
  {
    world.GetFactionSystem().AdjustReputation(playerId, faction, 1);
    world.PushHudMessage(outMessage);
  }
  return ok;
}

bool UTradeService::RepairActiveItemInWorld(UWorld &world, CreatureId playerId,
                                            CreatureId npcId,
                                            std::string &outMessage)
{
  if (!UNpcInteractionRouter::CanInteract(world, playerId, npcId))
  {
    outMessage = "NPC out of reach or hostile";
    return false;
  }
  UCreature *player = world.GetCreature(playerId);
  UCreature *npc = world.GetCreature(npcId);
  if (!player || !npc || !npc->IsScenarioNpc() ||
      npc->GetNpcProfile().RoleId != "blacksmith")
  {
    outMessage = "Only a blacksmith can repair gear";
    return false;
  }
  auto &inv = player->GetInventory();
  auto *active = inv.GetActiveEntryRef();
  if (!active || active->empty || active->kind != InventoryEntryKind::Item ||
      (active->wear <= 0.01f && !active->broken))
  {
    outMessage = "Held item does not need repair";
    return false;
  }
  const FactionId faction = world.ResolveCreatureFaction(*npc);
  const int rep = world.GetFactionSystem().GetReputation(playerId, faction);
  const int cost = ComputeBuyPrice(active->broken ? 8 : 4, rep);
  if (inv.Count(InventoryEntryKind::Item, kCurrencyItemId) < cost)
  {
    outMessage = "Not enough coins (" + std::to_string(cost) + " needed)";
    return false;
  }
  if (!inv.Consume(InventoryEntryKind::Item, kCurrencyItemId, cost))
  {
    outMessage = "Not enough coins";
    return false;
  }
  active = inv.GetActiveEntryRef();
  if (!active)
  {
    outMessage = "Repair failed";
    return false;
  }
  active->wear = 0.f;
  active->broken = false;
  InventoryEntryRef payment;
  payment.kind = InventoryEntryKind::Item;
  payment.Id = kCurrencyItemId;
  payment.count = cost;
  payment.empty = false;
  npc->GetInventory().Insert(payment);
  world.GetFactionSystem().AdjustReputation(playerId, faction, 1);
  outMessage = "Repaired " + active->Id + " for " + std::to_string(cost) +
               " coin";
  world.PushHudMessage(outMessage);
  return true;
}

bool UNpcInteractionRouter::CanInteract(const UWorld &world,
                                        CreatureId playerId, CreatureId npcId)
{
  const UCreature *player = world.GetCreature(playerId);
  const UCreature *npc = world.GetCreature(npcId);
  if (!player || !npc || npc->IsPlayerCharacter() || !npc->IsScenarioNpc())
    return false;
  if (npc->GetVitals().health <= 0.f)
    return false;
  const float reach =
      std::max(kInteractReachBlocks, world.GetPlayerToolReach());
  if (glm::distance(player->GetBodyOrigin(), npc->GetBodyOrigin()) > reach)
    return false;
  const FactionId pf = world.ResolveCreatureFaction(*player);
  const FactionId nf = world.ResolveCreatureFaction(*npc);
  if (world.GetFactionSystem().GetRelation(nf, pf, playerId) ==
      FactionRelation::Hostile)
    return false;
  return true;
}

std::string UNpcInteractionRouter::BuildGreetingAndRumor(const UWorld &world,
                                                         CreatureId playerId,
                                                         CreatureId npcId)
{
  const UCreature *npc = world.GetCreature(npcId);
  if (!npc)
    return {};
  const auto &profile = npc->GetNpcProfile();
  const FactionId faction = world.ResolveCreatureFaction(*npc);
  const int rep = world.GetFactionSystem().GetReputation(playerId, faction);

  std::ostringstream oss;
  if (profile.RoleId == "companion")
    oss << "Ready for your orders.";
  else if (profile.RoleId == "trader" || profile.RoleId == "wandering_trader")
    oss << (rep >= 15 ? "Welcome back, friend! Take a look at my best goods."
                      : "Care to trade? Coins always speak plainly.");
  else if (profile.RoleId == "blacksmith")
    oss << "The forge runs hot today. Need blades or tools?";
  else if (profile.RoleId == "fisherman")
    oss << "The fish bite best when rain taps the water.";
  else if (profile.RoleId == "guard")
    oss << "Keep the peace and we will have no trouble.";
  else
    oss << (rep >= 15 ? "Good to see a friendly face around here."
                      : "Greetings, traveler.");

  // Attach nearest interesting POI rumor from UWorldPoiRegistry.
  const auto &pois = world.GetPoiRegistry().GetPois();
  const WorldPoiRecord *rumorPoi = nullptr;
  float bestDist = 99999.f;
  for (const auto &p : pois)
  {
    if (p.Id == profile.SettlementId)
      continue;
    const float d = glm::distance(
        glm::vec2(npc->GetBodyOrigin().x, npc->GetBodyOrigin().z),
        glm::vec2(static_cast<float>(p.Anchor.x),
                  static_cast<float>(p.Anchor.z)));
    if (d < bestDist)
    {
      bestDist = d;
      rumorPoi = &p;
    }
  }
  if (rumorPoi)
  {
    const float dx =
        static_cast<float>(rumorPoi->Anchor.x) - npc->GetBodyOrigin().x;
    const float dz =
        static_cast<float>(rumorPoi->Anchor.z) - npc->GetBodyOrigin().z;
    oss << " Rumor: " << rumorPoi->Name << " (" << PoiKindToString(rumorPoi->Kind)
        << ") lies " << static_cast<int>(bestDist) << " blocks "
        << CompassDirection(dx, dz) << ".";
  }
  return oss.str();
}

bool UNpcInteractionRouter::GiveActiveItemAsGift(UWorld &world,
                                                 CreatureId playerId,
                                                 CreatureId npcId,
                                                 std::string &outMessage)
{
  if (!CanInteract(world, playerId, npcId))
  {
    outMessage = "Cannot interact";
    return false;
  }
  UCreature *player = world.GetCreature(playerId);
  UCreature *npc = world.GetCreature(npcId);
  auto *active = player->GetInventory().GetActiveEntryRef();
  if (!active || active->empty || active->Id.empty())
  {
    outMessage = "Hold an item to give as a gift";
    return false;
  }
  const InventoryEntryKind kind = active->kind;
  const std::string itemId = active->Id;
  InventoryEntryRef gift = *active;
  gift.count = 1;
  gift.empty = false;

  // Atomic trial: do not consume player's item if NPC inventory is full.
  UCreatureInventory npcTrial = npc->GetInventory();
  npcTrial.SetItemDefinitions(world.GetItemDefinitionStorage());
  const auto ins = npcTrial.Insert(gift);
  if (ins.remainder > 0)
  {
    outMessage = "NPC inventory is full";
    return false;
  }
  if (!player->GetInventory().Consume(kind, itemId, 1))
  {
    outMessage = "Cannot give item";
    return false;
  }
  npc->GetInventory() = std::move(npcTrial);

  const FactionId faction = world.ResolveCreatureFaction(*npc);
  const int repGain = GiftReputationValue(itemId);
  const int nextRep =
      world.GetFactionSystem().AdjustReputation(playerId, faction, repGain);
  outMessage = "Gifted " + itemId + " (reputation +" + std::to_string(repGain) +
               " -> " + std::to_string(nextRep) + ")";
  world.PushHudMessage(outMessage);
  return true;
}

bool UNpcInteractionRouter::TryRecruitCompanion(UWorld &world,
                                                CreatureId playerId,
                                                CreatureId npcId,
                                                std::string &outMessage)
{
  if (!CanInteract(world, playerId, npcId))
  {
    outMessage = "Cannot interact";
    return false;
  }
  UCreature *player = world.GetCreature(playerId);
  UCreature *npc = world.GetCreature(npcId);
  auto profile = npc->GetNpcProfile();
  if (profile.RoleId == "companion" && profile.OwnerId == playerId)
  {
    outMessage = "Already your companion";
    return false;
  }
  if (IsBanditRole(profile.RoleId))
  {
    outMessage = "Bandits will not join you";
    return false;
  }
  const FactionId faction = world.ResolveCreatureFaction(*npc);
  const int rep = world.GetFactionSystem().GetReputation(playerId, faction);
  if (rep < kRecruitMinReputation)
  {
    if (player->GetInventory().Count(InventoryEntryKind::Item,
                                     UTradeService::kCurrencyItemId) <
        kRecruitCostCoins)
    {
      outMessage = "Requires reputation >= 15 or 10 coins";
      return false;
    }
    player->GetInventory().Consume(InventoryEntryKind::Item,
                                   UTradeService::kCurrencyItemId,
                                   kRecruitCostCoins);
    InventoryEntryRef pay;
    pay.kind = InventoryEntryKind::Item;
    pay.Id = UTradeService::kCurrencyItemId;
    pay.count = kRecruitCostCoins;
    pay.empty = false;
    npc->GetInventory().Insert(pay);
  }
  profile.RoleId = "companion";
  profile.Faction = FactionId::Player;
  profile.OwnerId = playerId;
  profile.Order = CompanionOrder::Follow;
  profile.CombatAssist = true;
  npc->SetNpcProfile(profile);
  npc->SetSpawnSource(CreatureSpawnSource::Kept);
  outMessage = profile.DisplayName + " joined as your companion";
  world.PushHudMessage(outMessage);
  return true;
}

bool UNpcInteractionRouter::SetCompanionOrder(UWorld &world,
                                              CreatureId playerId,
                                              CreatureId npcId,
                                              CompanionOrder order,
                                              std::string &outMessage)
{
  UCreature *npc = world.GetCreature(npcId);
  if (!npc || !npc->IsScenarioNpc())
  {
    outMessage = "NPC unavailable";
    return false;
  }
  auto profile = npc->GetNpcProfile();
  if (profile.RoleId != "companion" ||
      (profile.OwnerId != 0 && profile.OwnerId != playerId))
  {
    outMessage = "Not your companion";
    return false;
  }
  profile.Order = order;
  if (order == CompanionOrder::GuardArea)
  {
    profile.WorkPos = npc->GetBodyOrigin();
    profile.HasWork = true;
  }
  npc->SetNpcProfile(profile);
  outMessage = std::string("Order: ") + CompanionOrderToString(order);
  return true;
}

bool UNpcInteractionRouter::ToggleCompanionCombatAssist(UWorld &world,
                                                        CreatureId playerId,
                                                        CreatureId npcId,
                                                        std::string &outMessage)
{
  UCreature *npc = world.GetCreature(npcId);
  if (!npc || !npc->IsScenarioNpc())
  {
    outMessage = "NPC unavailable";
    return false;
  }
  auto profile = npc->GetNpcProfile();
  if (profile.RoleId != "companion" ||
      (profile.OwnerId != 0 && profile.OwnerId != playerId))
  {
    outMessage = "Not your companion";
    return false;
  }
  profile.CombatAssist = !profile.CombatAssist;
  npc->SetNpcProfile(profile);
  outMessage =
      profile.CombatAssist ? "Combat assist: ON" : "Combat assist: OFF";
  return true;
}

} // namespace cutum
