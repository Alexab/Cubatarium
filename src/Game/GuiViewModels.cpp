#include "Game/GuiViewModels.h"

#include "Creatures/Bonds/CreatureBonds.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Influence/StatusEffectCatalog.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Creatures/Player/User.h"
#include "Game/CharacterSnapshotService.h"
#include "Game/Economy/TradeService.h"
#include "Game/Npc/NpcInteractionRouter.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemVisualInputs.h"
#include "Render/Camera/Camera.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "World/Core/World.h"
#include "World/Interaction/InteractionReach.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Persistence/WorldPersistence.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>

namespace cutum
{

AnvilActiveItemSnapshot UWorldAnvilViewModel::QueryActiveItem() const
{
  AnvilActiveItemSnapshot out;
  if (!World)
  {
    out.Display = AnvilActiveItemSnapshot::State::NoWorld;
    return out;
  }
  const UCreature *actor = World->GetControlledCreature();
  if (!actor)
  {
    out.Display = AnvilActiveItemSnapshot::State::NoActor;
    return out;
  }
  const InventoryEntryRef *entry = actor->GetInventory().GetActiveEntryRef();
  if (!entry || entry->kind != InventoryEntryKind::Item)
  {
    out.Display = AnvilActiveItemSnapshot::State::NoItem;
    return out;
  }
  const UItemDefinitionStorage *defs = World->GetItemDefinitionStorage();
  out.Display = AnvilActiveItemSnapshot::State::Item;
  out.Entry = entry;
  out.Definition = defs ? defs->Get(entry->Id) : nullptr;
  out.DefinitionsToken = defs;
  out.DefinitionsRevision = UItemDefinitionStorage::ContentRevision();
  out.Creative = World->GetGameMode() == WorldGameMode::Creative;
  return out;
}

AnvilRepairTarget UWorldAnvilViewModel::CaptureRepairTarget() const
{
  AnvilRepairTarget target;
  if (!World)
  {
    return target;
  }
  const UCreature *actor = World->GetControlledCreature();
  if (!actor || !World->GetItemDefinitionStorage())
  {
    return target;
  }
  const auto &inventory = actor->GetInventory();
  const auto *entry = inventory.GetActiveEntryRef();
  target.Actor = actor->GetId();
  target.Instance = entry ? entry->instanceId : 0;
  target.Row = inventory.GetActiveBarIndex();
  target.Slot = inventory.GetActiveSlotIndex();
  target.Valid = true;
  return target;
}

std::string
UWorldAnvilViewModel::ExecuteRepair(const AnvilRepairTarget &target)
{
  UCreature *actor = World ? World->GetControlledCreature() : nullptr;
  UItemDefinitionStorage *items =
      World ? World->GetItemDefinitionStorage() : nullptr;
  if (!actor || !items || actor->GetId() != target.Actor)
  {
    return "Cannot repair";
  }
  auto &inventory = actor->GetInventory();
  const auto *entry = inventory.GetActiveEntryRef();
  if ((entry ? entry->instanceId : 0) != target.Instance ||
      inventory.GetActiveBarIndex() != target.Row ||
      inventory.GetActiveSlotIndex() != target.Slot)
  {
    return "repair_source_changed";
  }
  const auto &stations = USurvivalSystems::Instance();
  const auto position = actor->GetBodyOrigin();
  if (!stations.NearStation(*World, position, "anvil") &&
      !stations.NearStation(*World, position, "anvil_slightly_damaged") &&
      !stations.NearStation(*World, position, "anvil_very_damaged"))
  {
    return "Requires nearby anvil";
  }
  std::string reason;
  if (!inventory.RepairActive(*items, reason))
  {
    return reason;
  }
  return "Repaired";
}

bool UWorldCraftingViewModel::HasControlledActor() const
{
  return World && World->GetControlledCreature() != nullptr;
}

uint64_t UWorldCraftingViewModel::GetControlledActorId() const
{
  const UCreature *actor = World ? World->GetControlledCreature() : nullptr;
  return actor ? actor->GetId() : 0;
}

bool UWorldCraftingViewModel::IsControlledActorCreative() const
{
  const UCreature *actor = World ? World->GetControlledCreature() : nullptr;
  return actor && actor->GetInventory().IsCreative();
}

bool UWorldCraftingViewModel::IsItemId(const std::string &id) const
{
  const UItemDefinitionStorage *items =
      World ? World->GetItemDefinitionStorage() : nullptr;
  return items && items->Get(id) != nullptr;
}

std::string UWorldCraftingViewModel::GetDisplayName(const std::string &id) const
{
  if (World)
  {
    if (const UItemDefinitionStorage *items = World->GetItemDefinitionStorage())
    {
      if (const ItemDefinition *def = items->Get(id);
          def && !def->DisplayName.empty())
      {
        return def->DisplayName;
      }
    }
    if (const auto catalog = World->GetBlockRegistry().GetDefinitionsCatalogSnapshot())
    {
      if (const auto it = catalog->NameToId.find(id); it != catalog->NameToId.end())
      {
        if (const auto defIt = catalog->ById.find(it->second);
            defIt != catalog->ById.end() && !defIt->second.DisplayName.empty())
        {
          return defIt->second.DisplayName;
        }
      }
    }
  }
  return HumanizeBlockName(id);
}

int UWorldCraftingViewModel::GetMaxCraftableBatch(
    const URecipeRegistry &recipes, const RecipeDefinition &recipe) const
{
  const UCreature *actor = World ? World->GetControlledCreature() : nullptr;
  if (!actor)
  {
    return 0;
  }
  if (actor->GetInventory().IsCreative())
  {
    return 8;
  }
  const bool near = USurvivalSystems::Instance().NearStation(
      *World, actor->GetBodyOrigin(), recipe.Station);
  if (!recipes.CanCraftBatch(actor->GetInventory(), recipe, 1, near, nullptr))
  {
    return 0;
  }
  int lo = 1;
  int hi = 64;
  while (lo < hi)
  {
    const int mid = lo + (hi - lo + 1) / 2;
    if (recipes.CanCraftBatch(actor->GetInventory(), recipe, mid, near, nullptr))
    {
      lo = mid;
    }
    else
    {
      hi = mid - 1;
    }
  }
  return lo;
}

bool UWorldCraftingViewModel::CanCraftBatch(const URecipeRegistry &recipes,
                                            const RecipeDefinition &recipe,
                                            int batch,
                                            std::string *reasonOut) const
{
  const UCreature *actor = World ? World->GetControlledCreature() : nullptr;
  if (!actor)
  {
    if (reasonOut)
    {
      *reasonOut = "No controlled creature";
    }
    return false;
  }
  const bool near = USurvivalSystems::Instance().NearStation(
      *World, actor->GetBodyOrigin(), recipe.Station);
  return recipes.CanCraftBatch(actor->GetInventory(), recipe, batch, near,
                               reasonOut);
}

bool UWorldCraftingViewModel::TryCraftBatch(const URecipeRegistry &recipes,
                                            const RecipeDefinition &recipe,
                                            int batch, std::string *reasonOut)
{
  UCreature *actor = World ? World->GetControlledCreature() : nullptr;
  if (!actor)
  {
    if (reasonOut)
    {
      *reasonOut = "No controlled creature";
    }
    return false;
  }
  const bool near = USurvivalSystems::Instance().NearStation(
      *World, actor->GetBodyOrigin(), recipe.Station);
  return recipes.TryCraftBatch(actor->GetInventory(), recipe, batch, near,
                               reasonOut);
}

const WorldGenSets &UWorldGenPaletteViewModel::GetWorldGenSets() const
{
  static const WorldGenSets kEmpty{};
  return World ? static_cast<const UWorld &>(*World).GetWorldGenSets() : kEmpty;
}

WorldGenSets &UWorldGenPaletteViewModel::GetWorldGenSetsMutable()
{
  static WorldGenSets kScratch{};
  return World ? World->GetWorldGenSets() : kScratch;
}

void UWorldGenPaletteViewModel::SetWorldGenSets(WorldGenSets sets)
{
  if (World)
  {
    World->SetWorldGenSets(std::move(sets));
  }
}

void UWorldGenPaletteViewModel::SaveWorldGenSetsToDisk()
{
  if (World)
  {
    World->SaveWorldGenSetsToDisk();
  }
}

void UWorldNpcInteractionViewModel::ReleaseDialog()
{
  if (World && TargetNpcId != 0)
    World->ClearActiveDialogNpc(TargetNpcId);
}

bool UWorldNpcInteractionViewModel::HasActiveTarget() const
{
  return World && PlayerId != 0 && TargetNpcId != 0 &&
         UNpcInteractionRouter::CanInteract(*World, PlayerId, TargetNpcId);
}

NpcInteractionSnapshot UWorldNpcInteractionViewModel::QuerySnapshot() const
{
  NpcInteractionSnapshot out;
  if (!HasActiveTarget())
    return out;
  const UCreature *player = World->GetCreature(PlayerId);
  const UCreature *npc = World->GetCreature(TargetNpcId);
  if (!player || !npc || !npc->IsScenarioNpc())
    return out;

  const auto &profile = npc->GetNpcProfile();
  const FactionId faction = World->ResolveCreatureFaction(*npc);
  const int rep = World->GetFactionSystem().GetReputation(PlayerId, faction);
  out.Valid = true;
  out.NpcId = TargetNpcId;
  out.DisplayName =
      profile.DisplayName.empty() ? npc->GetTypeId() : profile.DisplayName;
  out.RoleId = profile.RoleId;
  out.FactionName = FactionIdToString(faction);
  out.Reputation = rep;
  out.GreetingAndRumor =
      UNpcInteractionRouter::BuildGreetingAndRumor(*World, PlayerId, TargetNpcId);
  out.PlayerCoins = player->GetInventory().Count(
      InventoryEntryKind::Item, UTradeService::kCurrencyItemId);
  out.CanTrade = UTradeService::CanTradeAtReputation(rep) &&
                 !IsBanditRole(profile.RoleId);
  if (profile.RoleId == "blacksmith" && out.CanTrade)
  {
    if (const auto *active = player->GetInventory().GetActiveEntryRef();
        active && !active->empty && active->kind == InventoryEntryKind::Item &&
        (active->wear > 0.01f || active->broken))
    {
      out.CanRepair = true;
      out.RepairCostCoins =
          UTradeService::ComputeBuyPrice(active->broken ? 8 : 4, rep);
    }
  }
  out.IsPlayerCompanion =
      profile.RoleId == "companion" &&
      (profile.OwnerId == 0 || profile.OwnerId == PlayerId);
  out.CanRecruit = !out.IsPlayerCompanion && !IsBanditRole(profile.RoleId) &&
                   (rep >= UNpcInteractionRouter::kRecruitMinReputation ||
                    out.PlayerCoins >= UNpcInteractionRouter::kRecruitCostCoins);
  out.CurrentOrder = profile.Order;
  out.CombatAssist = profile.CombatAssist;

  if (out.CanTrade)
  {
    const int day =
        static_cast<int>(World->GetWeatherSimulationTimeSec() / 600.0);
    auto &stock = World->GetTradeService().EnsureMerchantStock(
        TargetNpcId, profile.RoleId, day);
    const auto *itemDefs = World->GetItemDefinitionStorage();
    for (size_t i = 0; i < stock.Offers.size(); ++i)
    {
      const auto &o = stock.Offers[i];
      NpcTradeOfferView view;
      view.Index = i;
      view.ItemId = o.ItemId;
      if (o.Kind == InventoryEntryKind::Item && itemDefs)
      {
        if (const auto *d = itemDefs->Get(o.ItemId); d && !d->DisplayName.empty())
          view.DisplayName = d->DisplayName;
      }
      if (view.DisplayName.empty())
        view.DisplayName = HumanizeBlockName(o.ItemId);
      view.BuyPrice = UTradeService::ComputeBuyPrice(o.BaseBuyPrice, rep);
      view.SellPrice = UTradeService::ComputeSellPrice(o.BaseSellPrice, rep);
      view.Stock = o.Stock;
      view.PlayerOwned = player->GetInventory().Count(o.Kind, o.ItemId);
      out.Offers.push_back(std::move(view));
    }
  }
  return out;
}

std::string UWorldNpcInteractionViewModel::BuyOffer(size_t offerIndex, int count)
{
  if (!World)
    return "No world";
  std::string msg;
  World->GetTradeService().ExecuteBuyInWorld(*World, PlayerId, TargetNpcId,
                                             offerIndex, count, msg);
  return msg;
}

std::string UWorldNpcInteractionViewModel::SellOffer(size_t offerIndex,
                                                     int count)
{
  if (!World)
    return "No world";
  std::string msg;
  World->GetTradeService().ExecuteSellInWorld(*World, PlayerId, TargetNpcId,
                                              offerIndex, count, msg);
  return msg;
}

std::string UWorldNpcInteractionViewModel::RepairActiveItem()
{
  if (!World)
    return "No world";
  std::string msg;
  World->GetTradeService().RepairActiveItemInWorld(*World, PlayerId,
                                                   TargetNpcId, msg);
  return msg;
}

std::string UWorldNpcInteractionViewModel::GiveHeldGift()
{
  if (!World)
    return "No world";
  std::string msg;
  UNpcInteractionRouter::GiveActiveItemAsGift(*World, PlayerId, TargetNpcId,
                                              msg);
  return msg;
}

std::string UWorldNpcInteractionViewModel::RecruitCompanion()
{
  if (!World)
    return "No world";
  std::string msg;
  UNpcInteractionRouter::TryRecruitCompanion(*World, PlayerId, TargetNpcId,
                                             msg);
  return msg;
}

std::string
UWorldNpcInteractionViewModel::SetCompanionOrder(CompanionOrder order)
{
  if (!World)
    return "No world";
  std::string msg;
  UNpcInteractionRouter::SetCompanionOrder(*World, PlayerId, TargetNpcId, order,
                                           msg);
  return msg;
}

std::string UWorldNpcInteractionViewModel::ToggleCombatAssist()
{
  if (!World)
    return "No world";
  std::string msg;
  UNpcInteractionRouter::ToggleCompanionCombatAssist(*World, PlayerId,
                                                     TargetNpcId, msg);
  return msg;
}

void UWorldNpcInteractionViewModel::RequestClose()
{
  ReleaseDialog();
  if (OnClose)
    OnClose();
}

bool UWorldChestViewModel::OpenSession(uint64_t playerId,
                                       const glm::ivec3 &chestPos)
{
  ReleaseLock();
  if (!World || playerId == 0)
    return false;
  if (!World->GetBlockStateStore().TryLockChest(chestPos, playerId))
    return false;
  PlayerId = playerId;
  ChestPos = chestPos;
  Active = true;
  return true;
}

void UWorldChestViewModel::ReleaseLock()
{
  if (World && Active && PlayerId != 0)
  {
    World->GetBlockStateStore().UnlockChest(ChestPos, PlayerId);
  }
  Active = false;
}

bool UWorldChestViewModel::HasActiveChest() const
{
  if (!World || !Active || PlayerId == 0)
    return false;
  const UCreature *player = World->GetCreature(PlayerId);
  if (!player)
    return false;
  if (glm::distance(player->GetBodyOrigin(),
                    glm::vec3(ChestPos) + glm::vec3(0.5f)) > 8.5f)
    return false;
  return World->GetBlockStateStore().GetChest(ChestPos) != nullptr &&
         World->GetBlockStateStore().GetChestLocker(ChestPos) == PlayerId;
}

ChestScreenSnapshot UWorldChestViewModel::QuerySnapshot() const
{
  ChestScreenSnapshot out;
  if (!HasActiveChest())
    return out;
  const auto *chest = World->GetBlockStateStore().GetChest(ChestPos);
  const UCreature *player = World->GetCreature(PlayerId);
  if (!chest || !player)
    return out;
  out.Valid = true;
  out.ChestPos = ChestPos;
  const auto *itemDefs = World->GetItemDefinitionStorage();
  if (const auto *held = player->GetInventory().GetActiveEntryRef();
      held && !held->empty && !held->Id.empty() && held->count > 0 &&
      (held->kind == InventoryEntryKind::Item ||
       held->kind == InventoryEntryKind::Block))
  {
    out.CanDepositHeld = true;
    out.HeldItemName = HumanizeBlockName(held->Id);
    if (held->kind == InventoryEntryKind::Item && itemDefs)
      if (const auto *d = itemDefs->Get(held->Id); d && !d->DisplayName.empty())
        out.HeldItemName = d->DisplayName;
  }
  for (size_t i = 0; i < chest->Slots.size(); ++i)
  {
    const auto &s = chest->Slots[i];
    if (s.empty || s.Id.empty() || s.count <= 0)
      continue;
    ChestSlotView v;
    v.SlotIndex = i;
    v.ItemId = s.Id;
    v.Count = s.count;
    if (s.kind == InventoryEntryKind::Item && itemDefs)
      if (const auto *d = itemDefs->Get(s.Id); d && !d->DisplayName.empty())
        v.DisplayName = d->DisplayName;
    if (v.DisplayName.empty())
      v.DisplayName = HumanizeBlockName(s.Id);
    out.NonEmptySlots.push_back(std::move(v));
  }
  return out;
}

std::string UWorldChestViewModel::TakeSlot(size_t slotIndex, int count)
{
  if (!HasActiveChest())
    return "Chest unavailable";
  UCreature *player = World->GetCreature(PlayerId);
  if (!player)
    return "No player";
  InventoryEntryRef taken;
  auto &store = World->GetBlockStateStore();
  if (!store.WithdrawSlot(ChestPos, slotIndex, count, taken, PlayerId))
    return "Slot empty";
  auto &inv = player->GetInventory();
  inv.SetItemDefinitions(World->GetItemDefinitionStorage());
  const auto res = inv.Insert(taken);
  if (res.remainder > 0)
  {
    InventoryEntryRef back = taken;
    back.count = res.remainder;
    store.DepositEntry(ChestPos, back, PlayerId);
  }
  if (res.transferred <= 0)
    return "Inventory full";
  return "Took " + std::to_string(res.transferred) + "x " + taken.Id;
}

std::string UWorldChestViewModel::DepositHeldItem()
{
  if (!HasActiveChest())
    return "Chest unavailable";
  UCreature *player = World->GetCreature(PlayerId);
  if (!player)
    return "No player";
  auto &inv = player->GetInventory();
  const auto *held = inv.GetActiveEntryRef();
  if (!held || held->empty || held->Id.empty() || held->count <= 0 ||
      (held->kind != InventoryEntryKind::Item &&
       held->kind != InventoryEntryKind::Block))
    return "Hold an item or block to deposit";
  InventoryEntryRef copy = *held;
  copy.count = 1;
  auto &store = World->GetBlockStateStore();
  if (!store.DepositEntry(ChestPos, copy, PlayerId))
    return "Chest is full";
  if (!inv.Consume(copy.kind, copy.Id, 1))
  {
    store.WithdrawItem(ChestPos, copy.kind, copy.Id, 1, PlayerId);
    return "Could not remove held item";
  }
  return "Deposited " + copy.Id;
}

std::string UWorldChestViewModel::TakeAll()
{
  if (!HasActiveChest())
    return "Chest unavailable";
  UCreature *player = World->GetCreature(PlayerId);
  if (!player)
    return "No player";
  auto &store = World->GetBlockStateStore();
  const auto *chest = store.GetChest(ChestPos);
  if (!chest)
    return "Chest unavailable";
  int totalMoved = 0;
  auto &inv = player->GetInventory();
  inv.SetItemDefinitions(World->GetItemDefinitionStorage());
  for (size_t i = 0; i < chest->Slots.size(); ++i)
  {
    if (chest->Slots[i].empty || chest->Slots[i].count <= 0)
      continue;
    InventoryEntryRef taken;
    if (!store.WithdrawSlot(ChestPos, i, chest->Slots[i].count, taken, PlayerId))
      continue;
    const auto res = inv.Insert(taken);
    totalMoved += res.transferred;
    if (res.remainder > 0)
    {
      InventoryEntryRef back = taken;
      back.count = res.remainder;
      store.DepositEntry(ChestPos, back, PlayerId);
    }
  }
  return totalMoved > 0 ? ("Took " + std::to_string(totalMoved) + " item(s)")
                        : "Inventory full or chest empty";
}

void UWorldChestViewModel::RequestClose()
{
  ReleaseLock();
  if (OnClose)
    OnClose();
}

namespace gui_view_models
{

bool IsControlledHeadSubmerged(const UWorld *world)
{
  const UCreature *actor = world ? world->GetControlledCreature() : nullptr;
  return actor && actor->GetLocomotionFacts().headSubmerged;
}

HudVitalsStatusSnapshot QueryHudVitalsStatus(const UWorld *world)
{
  HudVitalsStatusSnapshot out;
  if (!world)
  {
    return out;
  }
  const UCreature *actor = world->GetControlledCreature();
  if (!actor)
  {
    return out;
  }
  const std::string_view name =
      UCharacterSnapshotService::GetControlledDisplayName(world);
  const size_t nameLen = std::min(name.size(), out.PlayerName.size() - 1);
  if (nameLen > 0)
  {
    std::memcpy(out.PlayerName.data(), name.data(), nameLen);
  }
  out.PlayerName[nameLen] = '\0';

  const CreatureVitals &v = actor->GetVitals();
  const WorldDifficulty diff = world->GetDifficulty();
  if (world->GetGameMode() == WorldGameMode::Survival && v.health > 0.f &&
      v.health < v.maxHealth - 0.1f)
  {
    out.WellFedRegen =
        diff == WorldDifficulty::Peaceful ||
        (v.satiety >= 75.f && v.thirst >= 75.f);
  }

  const auto &effects = actor->GetStatusEffects();
  if (!effects.empty())
  {
    const auto &catalog = UStatusEffectCatalog::Get();
    for (const auto &effect : effects)
    {
      if (out.EffectCount >= HudVitalsStatusSnapshot::kMaxEffects)
      {
        break;
      }
      auto &slot = out.Effects[out.EffectCount++];
      const size_t idLen = std::min(effect.DefId.size(), slot.Id.size() - 1);
      if (idLen > 0)
      {
        std::memcpy(slot.Id.data(), effect.DefId.data(), idLen);
      }
      slot.Id[idLen] = '\0';
      slot.Stacks = effect.Stacks;
      slot.RemainingSec = effect.RemainingSec;
      if (const StatusEffectDef *def = catalog.Find(effect.DefId))
      {
        slot.Harmful = def->HealthPerTick < 0.f || def->MoveSpeedMul < 0.99f ||
                       def->StrengthDelta < 0 || def->AgilityDelta < 0;
      }
      else
      {
        slot.Harmful = true;
      }
    }
  }
  return out;
}

HudDebugSnapshot QueryHudDebugInfo(const UWorld *world)
{
  HudDebugSnapshot out;
  if (!world)
  {
    return out;
  }
  out.HasWorld = true;
  out.WorldName = world->GetWorldName();
  if (const auto camera = world->GetCurrentUserCamera())
  {
    const glm::vec3 pos = camera->GetPosition();
    out.HasCamera = true;
    out.CoordX = static_cast<int>(std::floor(pos.x));
    out.CoordY = static_cast<int>(std::floor(pos.y));
    out.CoordZ = static_cast<int>(std::floor(pos.z));
  }
  return out;
}

HudCarryPrompt QueryHudCarryPrompt(UWorld *world)
{
  HudCarryPrompt out;
  if (!world)
  {
    return out;
  }
  UCreature *actor = world->GetControlledCreature();
  auto camera = world->GetCurrentUserCamera();
  if (actor && camera)
  {
    if (actor->CarryHandCount)
    {
      out.CarryHandCount = actor->CarryHandCount;
      out.ThrowChargePercent = static_cast<int>(actor->ThrowCharge * 100.f);
      return out;
    }
    if (actor->BowCharge > 0.f)
    {
      out.BowChargePercent = static_cast<int>(actor->BowCharge * 100.f);
      return out;
    }
    PlayerAimRay aim;
    if (world->GetPlayerAimRay(aim))
    {
      if (const auto id =
              world->PickAimCreature(aim, InteractionReach::GrabReach()))
      {
        if (UCreature *target = world->GetCreature(*id))
        {
          auto profile = world->GetItemSystem().Profile(*world, *target);
          out.HasTarget = true;
          out.TargetTypeId = target->GetTypeId();
          out.TargetHandsNeeded = CarryHands(
              profile,
              StatusEffectSystem::GetEffectiveAttributes(*actor).strength,
              actor->GetCollisionSize().y);
          switch (world->GetCreatureBonds().WhatUseDoes(*world, *actor, *target))
          {
          case UCreatureBonds::Offer::Feed:
            out.Offer = HudCarryPrompt::BondOffer::Feed;
            break;
          case UCreatureBonds::Offer::TellToWait:
            out.Offer = HudCarryPrompt::BondOffer::TellToWait;
            break;
          case UCreatureBonds::Offer::TellToFollow:
            out.Offer = HudCarryPrompt::BondOffer::TellToFollow;
            break;
          default:
            break;
          }
          return out;
        }
      }
    }
  }
  out.Feedback = world->GetItemSystem().GetFeedback();
  return out;
}

const ItemDefinition *FindItemDefinition(const UWorld *world,
                                         const std::string &itemId)
{
  const UItemDefinitionStorage *defs =
      world ? world->GetItemDefinitionStorage() : nullptr;
  return defs ? defs->Get(itemId) : nullptr;
}

InventoryEntryRef GetActiveHandEntryRef(const UWorld *world)
{
  const UCreature *actor = world ? world->GetControlledCreature() : nullptr;
  if (!actor)
  {
    return {};
  }
  const InventoryEntryRef *active = actor->GetInventory().GetActiveEntryRef();
  return active ? *active : InventoryEntryRef{};
}

void ToggleInventorySlotPinned(UWorld *world, size_t slot)
{
  if (!world)
  {
    return;
  }
  if (UCreature *actor = world->GetControlledCreature())
  {
    if (auto *entry = actor->GetInventory().GetSlotMutable(slot))
    {
      entry->pinned = !entry->pinned;
    }
  }
}

CharacterHoverInfo QueryCharacterHoverInfo(UWorld *world,
                                           const InventoryEntryRef &hover)
{
  CharacterHoverInfo out;
  if (!world)
  {
    return out;
  }
  out.HasWorld = true;
  auto *defs = world->GetItemDefinitionStorage();
  out.Definition =
      (hover.kind == InventoryEntryKind::Item && defs) ? defs->Get(hover.Id)
                                                       : nullptr;
  if (hover.kind == InventoryEntryKind::Block ||
      hover.kind == InventoryEntryKind::Item)
  {
    out.CanThrow =
        world->GetItemSystem().CanThrow(*world, hover, out.ThrowReason);
  }
  if (out.Definition && !out.Definition->Armor.Slots.empty() && !hover.broken &&
      defs)
  {
    if (UCreature *actor = world->GetControlledCreature())
    {
      const char *names[] = {"head", "chest", "legs", "feet"};
      for (size_t slot = 0; slot < 4; ++slot)
      {
        if (out.Definition->Armor.Slots.front() == names[slot])
        {
          auto trial = actor->GetInventory();
          if (trial.EquipArmor(slot, hover, *defs))
          {
            const auto current = actor->GetArmorGroups().Get("fleshy");
            const auto old =
                actor->GetInventory()
                        .GetEquippedArmorGroups()
                        .Ratings.count("fleshy")
                    ? actor->GetInventory().GetEquippedArmorGroups().Get(
                          "fleshy")
                    : 100;
            const auto next = trial.GetEquippedArmorGroups().Get("fleshy");
            out.HasArmorComparison = true;
            out.CurrentDamagePct = current;
            out.ProjectedDamagePct =
                old > 0 ? static_cast<int>(std::round(float(current) * next / old))
                        : current;
          }
          break;
        }
      }
    }
  }
  return out;
}

bool QueryEquippedToolVisual(const UWorld *world, bool offhand,
                             int &contentsUnits, bool &hasWater)
{
  const UCreature *actor = world ? world->GetControlledCreature() : nullptr;
  if (!actor)
  {
    return false;
  }
  const auto &inv = actor->GetInventory();
  const ItemVisualInputs inputs =
      offhand ? MakeItemVisualInputs(&inv.GetEquippedOffhand())
              : MakeItemVisualInputs(inv.GetActiveEntryRef());
  contentsUnits = inputs.ContentsUnits;
  hasWater = inputs.HasWater;
  return true;
}

bool PrepareActiveRowHandDragQa(UWorld *world, size_t bar, size_t slot,
                                size_t &oldBar, size_t &oldSlot,
                                uint64_t &expectedInstanceId)
{
  UCreature *actor = world ? world->GetControlledCreature() : nullptr;
  if (!actor)
  {
    return false;
  }
  auto &inventory = actor->GetInventory();
  oldBar = inventory.GetActiveBarIndex();
  oldSlot = inventory.GetActiveSlotIndex();
  inventory.SetActiveSlot(bar, slot);
  expectedInstanceId = inventory.GetSlot(bar * 10 + slot).instanceId;
  return true;
}

void RestoreActiveRowHandDragQa(UWorld *world, size_t oldBar, size_t oldSlot)
{
  if (UCreature *actor = world ? world->GetControlledCreature() : nullptr)
  {
    actor->GetInventory().SetActiveSlot(oldBar, oldSlot);
  }
}

bool SaveAndVerifyAppearanceQa(UWorld *world, const std::string &usersJsonPath,
                               const HumanAppearance &desired,
                               const std::string &outfit)
{
  if (!world)
  {
    return false;
  }
  UWorldPersistence persistence;
  persistence.SaveUsers(*world, usersJsonPath);
  nlohmann::json saved;
  std::ifstream in(usersJsonPath);
  in >> saved;
  const auto &row = saved.at(world->GetCurrentUserName());
  return row.at("human_appearance").get<HumanAppearance>().Key() ==
             desired.Key() &&
         row.value("selected_skin_id", "") == outfit &&
         world->GetCurrentUser()->GetHumanAppearance().Key() == desired.Key();
}

} // namespace gui_view_models

} // namespace cutum
