#include "Game/Interaction/BlockInputController.h"
#include "Game/Npc/NpcInteractionRouter.h"
#include "App/Application.h"
#include "Game/Interaction/PlayerInteractionRouter.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Game/ModePolicy.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Game/WorldGameMode.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemUseRegistry.h"
#include "Items/ItemVisualDefaults.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "World/Core/World.h"
#include "World/Diagnostics/BlockInspectDiagnostics.h"
#include "World/Interaction/BlockPlacementService.h"
#include "World/Interaction/InteractionReach.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Math/GridMath.h"
#include "World/Raycast/BlockRaycast.h"
#if defined(__ANDROID__)
#include "App/Platform/TouchInputBridge.h"
#endif

#if !defined(__ANDROID__)
#include <GLFW/glfw3.h>
#endif

#include <cmath>

namespace cutum
{

namespace
{

float CursorDragDistancePx(glm::vec2 a, glm::vec2 b)
{
  const float dx = a.x - b.x;
  const float dy = a.y - b.y;
  return std::sqrt(dx * dx + dy * dy);
}

bool IsIsoCamera(const BlockInputContext &ctx)
{
  if (!ctx.World)
  {
    return false;
  }
  if (auto camera = ctx.World->GetCurrentUserCamera())
  {
    return camera->IsIsometricProjection();
  }
  return false;
}

bool UsesRmbLook(const BlockInputContext &ctx)
{
  if (!ctx.Ui)
  {
    return false;
  }
  return ctx.Ui->ControlScheme == ControlScheme::Cubatarium || IsIsoCamera(ctx);
}

bool UsesHoldToBreak(const BlockInputContext &ctx)
{
#if defined(__ANDROID__)
  if (ctx.App && ctx.App->GetTouchInputBridge())
    return true;
#endif
  return UsesRmbLook(ctx);
}

bool ShouldBlockBreakByMovement(const BlockInputContext &ctx)
{
#if defined(__ANDROID__)
  if (!ctx.App)
  {
    return false;
  }
  const auto *touch = ctx.App->GetTouchInputBridge();
  return touch && touch->IsMovementBlockingBreak();
#else
  (void)ctx;
  return false;
#endif
}

bool IsCtrlHeld(const BlockInputContext &ctx)
{
#if defined(__ANDROID__)
  (void)ctx;
  return false;
#else
  if (!ctx.Window)
  {
    return false;
  }
  return glfwGetKey(ctx.Window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
         glfwGetKey(ctx.Window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
#endif
}

bool TryBlockInspectClick(const BlockInputContext &ctx)
{
  // Debug only: Ctrl is also sprint, so a plain Ctrl+click must stay a normal
  // hit/dig for players (`ui.debug_tools`).
  if (!ctx.Ui || !ctx.Ui->DebugTools || !IsCtrlHeld(ctx) ||
      !ctx.World)
  {
    return false;
  }
  const int sample = UBlockInspectDiagnostics::CaptureFromCrosshair(
      *ctx.World,
      [geometries = ctx.Geometries](BlockId id, bool *has_entry) -> uint32_t
      {
        return geometries
                   ? static_cast<uint32_t>(
                         geometries->InspectBlockGpuTexture(id, has_entry))
                   : 0u;
      });
  if (sample < 0)
  {
    if (ctx.Geometries)
    {
      ctx.Geometries->ShowTransientMessage("Block inspect: no target", 1.5);
    }
    return true;
  }
  if (ctx.Geometries)
  {
    ctx.Geometries->ShowTransientMessage(
        "Block inspect logged (#" + std::to_string(sample) + ")", 1.5);
  }
  return true;
}

void ClearDigIntent(UWorld &world)
{
  if (UCreature *controlled = world.GetControlledCreature())
  {
    PlayerInteractionRouter::ClearDigIntent(*controlled);
  }
}

bool HasDigIntent(UWorld &world)
{
  if (UCreature *controlled = world.GetControlledCreature())
  {
    return controlled->GetIntent().Influence.Channel == InfluenceChannel::Dig;
  }
  return false;
}

void CancelDig(UWorld &world)
{
  world.CancelBreakSession();
  ClearDigIntent(world);
}

void BeginDig(const BlockInputContext &ctx, glm::ivec3 blockPos)
{
  if (!ctx.World)
  {
    return;
  }
  if (UCreature *controlled = ctx.World->GetControlledCreature())
  {
    PlayerInteractionRouter::BeginDigIntent(*controlled, blockPos);
  }
  if (ctx.App)
  {
    ctx.App->NotifyFpSwing(FpSwingKind::Dig);
  }
}

} // namespace

/// The creature under the aim, if using RMB on it means anything (scenario NPC
/// interaction first, then animal bonding/orders).
static UCreature *CreatureAwaitingUse(const BlockInputContext &ctx)
{
  UCreature *actor = ctx.World ? ctx.World->GetControlledCreature() : nullptr;
  PlayerAimRay aim;
  if (!actor || !ctx.World->GetPlayerAimRay(aim))
  {
    return nullptr;
  }
  const auto id =
      ctx.World->PickAimCreature(aim, ctx.World->GetPlayerToolReach());
  UCreature *target = id ? ctx.World->GetCreature(*id) : nullptr;
  if (!target)
  {
    return nullptr;
  }
  if (target->IsScenarioNpc() &&
      UNpcInteractionRouter::CanInteract(*ctx.World, actor->GetId(),
                                         target->GetId()))
  {
    return target;
  }
  return ctx.World->GetCreatureBonds().WhatUseDoes(*ctx.World, *actor, *target) !=
                 UCreatureBonds::Offer::None
             ? target
             : nullptr;
}

bool UBlockInputController::TryUseOnCreature(const BlockInputContext &ctx)
{
  UCreature *target = CreatureAwaitingUse(ctx);
  if (!target)
  {
    return false;
  }
  UCreature &actor = *ctx.World->GetControlledCreature();
  if (target->IsScenarioNpc() &&
      UNpcInteractionRouter::CanInteract(*ctx.World, actor.GetId(),
                                         target->GetId()))
  {
    if (ctx.App)
    {
      ctx.App->OpenNpcInteractionScreen(target->GetId());
    }
    return true;
  }
  const std::string answer =
      ctx.World->GetCreatureBonds().Use(*ctx.World, actor, *target);
  if (ctx.Geometries)
  {
    ctx.Geometries->ShowTransientMessage(answer, 2.f);
  }
  if (ctx.App)
  {
    ctx.App->NotifyFpSwing(FpSwingKind::Place);
  }
  return true;
}

const InventoryEntryRef *
UBlockInputController::GetActiveEntry(const BlockInputContext &ctx) const
{
  if (!ctx.World)
  {
    return nullptr;
  }
  if (UCreature *controlled = ctx.World->GetControlledCreature())
  {
    return controlled->GetInventory().GetActiveEntryRef();
  }
  return nullptr;
}

bool TryOpenWorkstationUi(const BlockInputContext &ctx)
{
  if (!ctx.World || !ctx.App)
  {
    return false;
  }
  PlayerAimRay ray;
  if (!ctx.World->GetPlayerAimRay(ray))
  {
    return false;
  }
  const auto hit = ctx.World->RaycastAimBlock(
      ray, ctx.World->GetPlayerBlockReach(), BlockRaycastTargetMode::SolidOnly);
  if (!hit)
  {
    return false;
  }
  const BlockId id = ctx.World->GetBlockWorld().GetBlock(hit->blockPos);
  const std::string &name = ctx.World->GetBlockRegistry().GetTypeNameById(id);
  if (name == "crafting_table" || name == "furnace" || name == "furnace_lit")
  {
    ctx.App->OpenCraftingScreen();
    return true;
  }
  if (name == "anvil" || name == "anvil_slightly_damaged" ||
      name == "anvil_very_damaged")
  {
    ctx.App->OpenAnvilScreen();
    return true;
  }
  return false;
}

bool IsInteractiveWorldBlockName(const std::string &name)
{
  return name == "wooden_door" || name == "wooden_door_upper" ||
         name == "wooden_gate" || name == "trapdoor" || name == "fire" ||
         name == "chest" || name == "bed";
}

std::optional<glm::ivec3> FindOpenDoorAlongRay(const UWorld &world,
                                               const PlayerAimRay &ray,
                                               float reach, float maxDist)
{
  const auto &store = world.GetBlockStateStore();
  if (!store.HasOpenDoors())
    return std::nullopt;
  const float limit =
      std::min(maxDist, InteractionReach::AimRayCastDistance(ray, reach));
  for (float t = 0.2f; t <= limit; t += 0.1f)
  {
    const glm::vec3 pt = InteractionReach::PointAlong(ray, t);
    if (!InteractionReach::IsPointInReach(ray.Eye, pt, reach))
      continue;
    const glm::ivec3 cell = WorldPosToBlock(pt);
    if (store.IsDoorOpen(cell))
    {
      if (store.GetDoor(cell))
        return cell;
      const glm::ivec3 below = cell - glm::ivec3(0, 1, 0);
      if (store.GetDoor(below))
        return below;
    }
  }
  return std::nullopt;
}

bool AimsAtInteractiveWorldBlock(const BlockInputContext &ctx)
{
  if (!ctx.World)
    return false;
  PlayerAimRay ray;
  if (!ctx.World->GetPlayerAimRay(ray))
    return false;
  const float reach = ctx.World->GetPlayerBlockReach();
  const auto hit =
      ctx.World->RaycastAimBlock(ray, reach, BlockRaycastTargetMode::Pointable);
  const float limit =
      hit ? hit->distance : InteractionReach::AimRayCastDistance(ray, reach);
  if (FindOpenDoorAlongRay(*ctx.World, ray, reach, limit))
    return true;
  if (!hit)
    return false;
  const auto &store = ctx.World->GetBlockStateStore();
  if (store.GetChest(hit->blockPos) || store.GetBed(hit->blockPos))
    return true;
  const BlockId id = ctx.World->GetBlockWorld().GetBlock(hit->blockPos);
  return IsInteractiveWorldBlockName(
      ctx.World->GetBlockRegistry().GetTypeNameById(id));
}

bool TryInteractWorldBlock(const BlockInputContext &ctx)
{
  if (!ctx.World)
    return false;
  PlayerAimRay ray;
  if (!ctx.World->GetPlayerAimRay(ray))
    return false;
  const float reach = ctx.World->GetPlayerBlockReach();
  const auto hit =
      ctx.World->RaycastAimBlock(ray, reach, BlockRaycastTargetMode::Pointable);
  const float limit =
      hit ? hit->distance : InteractionReach::AimRayCastDistance(ray, reach);
  UCreature *actor = ctx.World->GetControlledCreature();
  const CreatureId actorId = actor ? actor->GetId() : 0;

  // Closing an already-open doorway via ray-march through open door cells.
  if (const auto openDoor =
          FindOpenDoorAlongRay(*ctx.World, ray, reach, limit))
  {
    const auto *doorState = ctx.World->GetBlockStateStore().GetDoor(*openDoor);
    const bool doubleTall = doorState ? doorState->DoubleTall : true;
    const bool nowOpen = ctx.World->GetBlockStateStore().ToggleDoor(
        *openDoor, actorId, 0.f, doubleTall);
    if (ctx.Geometries)
      ctx.Geometries->ShowTransientMessage(nowOpen ? "Door opened" : "Door closed",
                                           1.5);
    return true;
  }

  if (!hit)
    return false;
  const BlockId id = ctx.World->GetBlockWorld().GetBlock(hit->blockPos);
  const std::string &name = ctx.World->GetBlockRegistry().GetTypeNameById(id);
  auto &store = ctx.World->GetBlockStateStore();

  if (name == "wooden_door" || name == "wooden_door_upper" ||
      name == "wooden_gate" || name == "trapdoor")
  {
    const glm::ivec3 basePos =
        (name == "wooden_door_upper") ? (hit->blockPos - glm::ivec3(0, 1, 0))
                                      : hit->blockPos;
    const std::string &aboveName = ctx.World->GetBlockRegistry().GetTypeNameById(
        ctx.World->GetBlockWorld().GetBlock(basePos + glm::ivec3(0, 1, 0)));
    const bool doubleTall =
        (name == "wooden_door_upper") ||
        (aboveName == "wooden_door_upper" || aboveName == "wooden_door");
    const bool nowOpen =
        store.ToggleDoor(basePos, actorId, 0.f, doubleTall);
    if (ctx.Geometries)
      ctx.Geometries->ShowTransientMessage(nowOpen ? "Door opened" : "Door closed",
                                           1.5);
    return true;
  }
  if ((store.GetChest(hit->blockPos) != nullptr || name == "chest") && ctx.App)
  {
    store.EnsureChest(hit->blockPos);
    ctx.App->OpenChestScreen(hit->blockPos);
    return true;
  }
  if ((store.GetBed(hit->blockPos) != nullptr || name == "bed") && actor)
  {
    store.RegisterBed(hit->blockPos);
    const bool claimed = store.ClaimBed(hit->blockPos, actorId);
    auto &vitals = actor->GetVitals();
    vitals.fatigue = std::max(0.f, vitals.fatigue - 30.f);
    vitals.health = std::min(vitals.maxHealth, vitals.health + 2.f);
    if (ctx.Geometries)
      ctx.Geometries->ShowTransientMessage(
          claimed ? "Bed claimed — rested" : "Rested at bed", 2.0);
    return true;
  }
  if (name == "fire" && actor)
  {
    std::string cooked;
    if (store.TakeCookedOutput(hit->blockPos, cooked))
    {
      InventoryEntryRef outEntry;
      outEntry.kind = InventoryEntryKind::Item;
      outEntry.Id = cooked;
      outEntry.count = 1;
      outEntry.empty = false;
      const auto ins = actor->GetInventory().Insert(outEntry);
      if (ins.remainder > 0 &&
          ModePolicy::DropsBlocksOnBreak(ctx.World->GetGameMode()))
      {
        InventoryEntryRef drop = outEntry;
        drop.count = ins.remainder;
        ctx.World->GetItemSystem().SpawnStack(
            glm::vec3(hit->blockPos) + glm::vec3(0.5f, 0.8f, 0.5f), drop,
            DomainForMode(ctx.World->GetGameMode()));
      }
      if (ctx.Geometries)
        ctx.Geometries->ShowTransientMessage("Took " + cooked, 1.8);
      return true;
    }
    const auto *active = actor->GetInventory().GetActiveEntryRef();
    if (active && !active->empty && active->kind == InventoryEntryKind::Item &&
        !UWorldBlockStateStore::CookedResultForInput(active->Id).empty())
    {
      if (store.StartCooking(hit->blockPos, active->Id))
      {
        actor->GetInventory().Consume(InventoryEntryKind::Item, active->Id, 1);
        if (ctx.Geometries)
          ctx.Geometries->ShowTransientMessage("Cooking " + active->Id + "...",
                                               2.0);
        return true;
      }
    }
  }
  return false;
}

void UBlockInputController::TryUseActiveSlot(const BlockInputContext &ctx)
{
  if (ctx.World)
    if (auto *c = ctx.World->GetControlledCreature();
        c && (c->CarryHandCount > 0 || c->BowCharge > 0))
      return;
  if (!ctx.World)
  {
    return;
  }
  if (TryOpenWorkstationUi(ctx))
  {
    return;
  }
  if (TryInteractWorldBlock(ctx))
  {
    return;
  }
  const InventoryEntryRef *Active = GetActiveEntry(ctx);
  if (!Active || Active->empty || Active->Id.empty())
  {
    return;
  }
  bool placed = false;
  switch (Active->kind)
  {
  case InventoryEntryKind::Object:
    placed = ctx.World->PlaceActiveObjectByView();
    break;
  case InventoryEntryKind::UCreature:
    if (ctx.World->SpawnCreatureByView(Active->Id))
    {
      placed = true;
    }
    else if (ctx.Geometries)
    {
      ctx.Geometries->ShowTransientMessage("Cannot spawn " + Active->Id, 2.0);
    }
    break;
  case InventoryEntryKind::Skin:
  {
    PlayerAimRay ray;
    if (!ctx.World->GetPlayerAimRay(ray))
    {
      return;
    }
    const auto target =
        ctx.World->PickAimCreature(ray, ctx.World->GetPlayerToolReach());
    std::string error;
    if (target && ctx.World->TryApplySkin(*target, Active->Id, &error))
    {
      placed = true;
      break;
    }
    if (ctx.Geometries)
    {
      ctx.Geometries->ShowTransientMessage(
          error.empty() ? "No creature in view" : error, 2.0);
    }
    break;
  }
  case InventoryEntryKind::Item:
  {
    PlayerAimRay aim;
    const bool haveAim = ctx.World->GetPlayerAimRay(aim);
    if (auto *actor = ctx.World->GetControlledCreature())
      if (haveAim)
      {
        std::string reason;
        if (USurvivalSystems::Instance().Use(*ctx.World, *actor, aim, reason))
        {
          if (ctx.Geometries)
            ctx.Geometries->ShowTransientMessage(reason, 2.f);
          break;
        }
      }
    // Consumables (eat/drink) via Use influence channel.
    UCreature *controlled = ctx.World->GetControlledCreature();
    const UItemDefinitionStorage *items = ctx.World->GetItemDefinitionStorage();
    if (controlled && items)
    {
      if (const ItemDefinition *def = items->Get(Active->Id))
      {
        const ItemUseParams use = ItemUseRegistry::FromDefinition(*def);
        if (use.Action == ItemUseAction::PlaceBlock)
        {
          if (haveAim)
          {
            // Data-driven target block; empty means the item id itself.
            const std::string blockId =
                def->Use.PlaceBlockId.empty() ? def->Id : def->Use.PlaceBlockId;
            placed = UBlockPlacementService::PlaceBlockFromHeldItem(
                *ctx.World, aim.Origin, aim.Dir, blockId);
          }
          break;
        }
        if (use.Action == ItemUseAction::Eat ||
            use.Action == ItemUseAction::Drink)
        {
          if (!UseReady)
          {
            if (ctx.Geometries)
              ctx.Geometries->ShowTransientMessage(
                  "Hold right mouse to use; release to finish", 2.f);
            return;
          }
          PlayerInteractionRouter::SetUseIntent(*controlled);
          if (ctx.App)
          {
            const std::string preset = DefaultUsePreset(
                *def, use.Action == ItemUseAction::Drink ? "drink" : "eat");
            ctx.App->NotifyFpUseVisual(preset, false);
          }
        }
      }
    }
    break;
  }
  case InventoryEntryKind::Block:
  default:
    placed = ctx.World->AddObjectByView();
    break;
  }
  if (placed && ctx.App)
  {
    ctx.App->NotifyFpSwing(FpSwingKind::Place);
  }
}

void UBlockInputController::TryInstantBreak(const BlockInputContext &ctx)
{
  if (!ctx.World)
  {
    return;
  }
  if (!ModePolicy::AllowsInstantDelete(ctx.World->GetGameMode()))
  {
    return;
  }
  ctx.World->CancelBreakSession();
  if (ctx.World->DelObjectByView() && ctx.App)
  {
    ctx.App->NotifyFpSwing(FpSwingKind::Dig);
  }
}

void UBlockInputController::ClearUseVisual()
{
  if (auto world = UseWorld.lock())
    if (auto *actor = world->GetCreature(UseActor))
      actor->ItemUse.Clear();
  UseWorld.reset();
  UseActor = 0;
}

bool UBlockInputController::UpdateUseVisual(const BlockInputContext &ctx)
{
  auto world = UseWorld.lock();
  auto *actor = ctx.World ? ctx.World->GetControlledCreature() : nullptr;
  if (!world || world != ctx.World || !actor || actor->GetId() != UseActor ||
      actor->CarryHandCount > 0 || actor->GetVitals().health <= 0 ||
      actor->ItemVisualSelection() != UseSelection)
    return false;
  const auto *entry = actor->GetInventory().GetActiveEntryRef();
  if (!entry || entry->empty || entry->broken || entry->Id != DrawingUse ||
      entry->instanceId != UseInstance)
    return false;
  const float elapsed = std::chrono::duration<float>(
                            std::chrono::steady_clock::now() - UseDownTime)
                            .count();
  actor->ItemUse.Update(DrawingUse, UseInstance, UseSelection, elapsed,
                        UseDuration);
  return true;
}

void UBlockInputController::CancelPointerInteraction(
    const BlockInputContext &ctx)
{
  DrawingBow.clear();
  ClearUseVisual();
  DrawingUse.clear();
  UseReady = false;
  if (ctx.World)
    if (auto *c = ctx.World->GetControlledCreature())
      c->BowCharge = 0;
  LeftHeld = false;
  DigStartedForHold = false;
  MeleeHold = false;
  InspectClickConsumed = false;
  RightPressed = false;
  RightLookActive = false;
  if (ctx.App)
    ctx.App->ClearFpHeldVisual();
  if (ctx.World)
  {
    ctx.World->CancelBreakSession();
    ClearDigIntent(*ctx.World);
  }
}

void UBlockInputController::OnQuickTap(const BlockInputContext &ctx)
{
  if (!ctx.Ui || !ctx.World)
  {
    return;
  }
  MeleeHold = false;
  // Touch: Classic = RMB place/use; Cubatarium = LMB short tap place/use.
  ctx.World->CancelBreakSession();
  ClearDigIntent(*ctx.World);
  if (!TryUseOnCreature(ctx))
  {
    TryUseActiveSlot(ctx);
  }
  LeftHeld = false;
  DigStartedForHold = false;
}

void UBlockInputController::HandleLeftPress(const BlockInputContext &ctx)
{
  if (ctx.World)
    if (auto *c = ctx.World->GetControlledCreature();
        c && (c->CarryHandCount > 0 || c->BowCharge > 0))
      return;
  if (!ctx.Ui || !ctx.World)
  {
    return;
  }
  // A new press always restarts the dig cycle: a dig armed by the previous
  // hold is dropped rather than left running behind the player's back.
  if (DigStartedForHold)
  {
    CancelDig(*ctx.World);
  }
  DigStartedForHold = false;
  MeleeHold = false;
  InspectClickConsumed = false;
  NextDigAllowed = {};
  if (TryBlockInspectClick(ctx))
  {
    InspectClickConsumed = true;
    return;
  }

  // Survival: LMB with ranged weapon → Ranged Intent; else melee creature; else
  // dig.
  PlayerAimRay aim;
  if (ctx.World->GetPlayerAimRay(aim))
  {
    if (UCreature *self = ctx.World->GetControlledCreature())
    {
      const UItemDefinitionStorage *items =
          ctx.World->GetItemDefinitionStorage();
      const InventoryEntryRef *active =
          self->GetInventory().GetActiveEntryRef();
      if (items && active && !active->empty &&
          active->kind == InventoryEntryKind::Item && !active->broken)
      {
        if (const ItemDefinition *def = items->Get(active->Id))
        {
          if (def->Ranged.Enabled)
          {
            return;
          }
        }
      }
      if (PlayerInteractionRouter::TryRouteMeleeFromView(*ctx.World, *self,
                                                         aim))
      {
        if (ctx.App)
        {
          ctx.App->NotifyFpSwing(FpSwingKind::Melee);
        }
        LeftDownTime = std::chrono::steady_clock::now();
        LeftHeld = true;
        // A hit on a creature never turns into digging the block behind it.
        MeleeHold = true;
        return;
      }
    }
  }

  LeftDownTime = std::chrono::steady_clock::now();
  LeftHeld = true;

  // Classic perspective: LMB down starts break immediately.
  // Isometric always uses Cubatarium-style hold-to-break (cursor aim).
  if (!UsesHoldToBreak(ctx) &&
      ctx.World->IsBreakTargetInReach())
  {
    StartDig(ctx, ctx.World->GetBreakBlockPos());
  }
}

void UBlockInputController::StartDig(const BlockInputContext &ctx,
                                     glm::ivec3 blockPos)
{
  BeginDig(ctx, blockPos);
  DigTarget = blockPos;
  DigStartedForHold = true;
}

void UBlockInputController::HandleLeftRelease(float holdSeconds,
                                              const BlockInputContext &ctx)
{
  if (!ctx.Ui || !ctx.World)
  {
    LeftHeld = false;
    DigStartedForHold = false;
    return;
  }

  // Only a debug inspect click swallows the release; Ctrl alone is sprint
  // and must not skip release handling (it used to leave digs running).
  MeleeHold = false;
  if (InspectClickConsumed)
  {
    InspectClickConsumed = false;
    LeftHeld = false;
    return;
  }

  if (UsesHoldToBreak(ctx))
  {
    const float placeMax = ctx.Ui->PlaceClickMaxSeconds;
    const float breakMin = ctx.Ui->BreakHoldMinSeconds;

    if (holdSeconds < placeMax)
    {
      // Short tap: place/use active slot (block, prefab, creature, skin).
      ctx.World->CancelBreakSession();
      ClearDigIntent(*ctx.World);
      DigStartedForHold = false;
      TryUseActiveSlot(ctx);
    }
    else if (holdSeconds < breakMin)
    {
      // Dead zone: no place, no break.
      ctx.World->CancelBreakSession();
      ClearDigIntent(*ctx.World);
      DigStartedForHold = false;
    }
    else if (!DigStartedForHold && ctx.World->IsBreakTargetInReach() &&
             !ShouldBlockBreakByMovement(ctx))
    {
      // Long press release without Tick having started dig yet.
      StartDig(ctx, ctx.World->GetBreakBlockPos());
    }
    // Else: dig already armed — keep Dig intent; WVB finishes the session.
    LeftHeld = false;
    return;
  }

  // Classic: release ends break if still in progress (completed breaks already
  // cleared).
  CancelDig(*ctx.World);
  LeftHeld = false;
  DigStartedForHold = false;
}

void UBlockInputController::HandleRightPress(glm::vec2 pos,
                                             const BlockInputContext &ctx)
{
  RightDownPos = pos;
  RightPressed = true;
  RightDragExceeded = false;
  RightLookActive = false;

  // Food held out to an animal is not for the player's own mouth, and a pet
  // takes orders whatever is in the hand. Also allow opening workstations
  // (crafting table, furnace, anvil) directly even while holding food/bow.
  if (TryOpenWorkstationUi(ctx))
  {
    RightPressed = false;
    return;
  }
  const bool forCreature = CreatureAwaitingUse(ctx) != nullptr;
  const bool forInteractiveBlock = AimsAtInteractiveWorldBlock(ctx);
  if (ctx.World)
    if (auto *c = ctx.World->GetControlledCreature())
    {
      if (c->CarryHandCount > 0)
        return;
      auto *active = c->GetInventory().GetActiveEntryRef();
      auto *defs = ctx.World->GetItemDefinitionStorage();
      auto *bow = active && defs ? defs->Get(active->Id) : nullptr;
      if (bow && !forCreature && !forInteractiveBlock &&
          (bow->Use.Action == ItemUseActionKind::Eat ||
           bow->Use.Action == ItemUseActionKind::Drink))
      {
        DrawingUse = active->Id;
        UseInstance = active->instanceId;
        UseDuration = bow->Use.Duration;
        UseDownTime = std::chrono::steady_clock::now();
        UseActor = c->GetId();
        UseSelection = c->ItemVisualSelection();
        UseWorld = ctx.World;
        UpdateUseVisual(ctx);
        if (ctx.App)
          ctx.App->NotifyFpUseVisual(
              DefaultUsePreset(*bow, bow->Use.Action == ItemUseActionKind::Eat
                                         ? "eat"
                                         : "drink"),
              true);
        return;
      }
      if (bow && !forCreature && !forInteractiveBlock && bow->Ranged.Enabled &&
          !active->broken)
      {
        DrawingBow = active->Id;
        BowDownTime = std::chrono::steady_clock::now();
        c->BowCharge = .001f;
        c->SetBlocking(false);
        if (ctx.App)
          ctx.App->NotifyFpUseVisual(DefaultUsePreset(*bow, "ranged"), true);
        return;
      }
    }
  // Offhand shield: RMB hold = block (overrides look when shield equipped).
  if (ctx.World && !forCreature)
  {
    if (UCreature *self = ctx.World->GetControlledCreature())
    {
      const UItemDefinitionStorage *items =
          ctx.World->GetItemDefinitionStorage();
      const InventoryEntryRef &off = self->GetInventory().GetEquippedOffhand();
      if (items && !off.empty && !off.broken &&
          off.kind == InventoryEntryKind::Item)
      {
        if (const ItemDefinition *def = items->Get(off.Id))
        {
          if (def->Block.Enabled)
          {
            self->SetBlocking(true);
            if (ctx.App)
            {
              ctx.App->NotifyFpUseVisual(DefaultUsePreset(*def, "block"), true);
            }
            return;
          }
        }
      }
    }
  }

  if (!UsesRmbLook(ctx))
  {
    return;
  }

  if (ctx.World)
  {
    if (auto camera = ctx.World->GetCurrentUserCamera())
    {
      camera->ResetMouseMove(pos.x, pos.y);
    }
  }
}

void UBlockInputController::HandleRightRelease(const BlockInputContext &ctx)
{
  if (!DrawingUse.empty())
  {
    const bool validUse = UpdateUseVisual(ctx);
    if (ctx.World)
      if (auto *c = ctx.World->GetControlledCreature())
      {
        auto *e = c->GetInventory().GetActiveEntryRef();
        if (validUse && e && e->Id == DrawingUse &&
            e->instanceId == UseInstance && !c->CarryHandCount &&
            std::chrono::duration<float>(std::chrono::steady_clock::now() -
                                         UseDownTime)
                    .count() >= UseDuration)
        {
          UseReady = true;
          TryUseActiveSlot(ctx);
          UseReady = false;
        }
      }
    ClearUseVisual();
    DrawingUse.clear();
    RightPressed = false;
    RightLookActive = false;
    if (ctx.App)
      ctx.App->ClearFpHeldVisual();
    return;
  }

  if (!DrawingBow.empty())
  {
    if (ctx.World)
      if (auto *c = ctx.World->GetControlledCreature())
      {
        auto *e = c->GetInventory().GetActiveEntryRef();
        PlayerAimRay aim;
        if (e && e->Id == DrawingBow && ctx.World->GetPlayerAimRay(aim) &&
            !c->CarryHandCount)
          ctx.World->GetItemSystem().FireArrow(
              *ctx.World, *c, aim.Eye,
              ctx.World->GetPlayerAimDirectionFromEye(aim), c->BowCharge);
        c->BowCharge = 0;
      }
    DrawingBow.clear();
    RightPressed = false;
    RightLookActive = false;
    if (ctx.App)
      ctx.App->EndFpUseVisual();
    return;
  }

  if (!ctx.Ui || !ctx.World)
  {
    RightPressed = false;
    RightLookActive = false;
    return;
  }

  if (UCreature *self = ctx.World->GetControlledCreature())
  {
    if (self->IsBlocking())
    {
      self->SetBlocking(false);
      if (ctx.App)
      {
        ctx.App->ClearFpHeldVisual();
      }
    }
  }

  RightPressed = false;
  RightLookActive = false;

  // A click, not a look around.
  if (!RightDragExceeded && TryUseOnCreature(ctx))
  {
    return;
  }

  // RMB is look-only for Cubatarium and isometric.
  if (UsesRmbLook(ctx))
  {
    return;
  }

  // Classic perspective: RMB click places/uses active slot.
  TryUseActiveSlot(ctx);
}

void UBlockInputController::OnMouseButton(MouseButton Button, bool Pressed,
                                          glm::vec2 pos,
                                          const BlockInputContext &ctx)
{
  if (Button == MouseButton::Right)
  {
    if (Pressed)
    {
      HandleRightPress(pos, ctx);
      if (UsesRmbLook(ctx))
      {
        RightLookActive = true;
      }
    }
    else
    {
      HandleRightRelease(ctx);
    }
    return;
  }

  if (Button != MouseButton::Left)
  {
    return;
  }

  if (Pressed)
  {
    HandleLeftPress(ctx);
  }
  else
  {
    if (!LeftHeld && !InspectClickConsumed)
      return;
    const double holdSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                      LeftDownTime)
            .count();
    HandleLeftRelease(static_cast<float>(holdSeconds), ctx);
  }
}

void UBlockInputController::OnMouseMove(glm::vec2 pos, glm::vec2 delta,
                                        const BlockInputContext &ctx)
{
  (void)delta;
  if (!ctx.World || !ctx.Ui)
  {
    return;
  }

  if (IsIsoCamera(ctx))
  {
    if (RightPressed && !RightDragExceeded &&
        CursorDragDistancePx(pos, RightDownPos) >
            static_cast<float>(ctx.Ui->RmbDragThresholdPx))
    {
      RightDragExceeded = true;
    }
    if (auto camera = ctx.World->GetCurrentUserCamera())
    {
      if (RightLookActive && RightPressed)
      {
        camera->UpdateMouseMove(ctx.World, pos.x, pos.y);
      }
      else
      {
        camera->UpdatePointerAim(ctx.World, pos.x, pos.y);
      }
    }
    return;
  }

  if (ctx.Ui->ControlScheme == ControlScheme::Classic)
  {
    if (auto camera = ctx.World->GetCurrentUserCamera())
    {
      camera->UpdateMouseMove(ctx.World, pos.x, pos.y);
    }
    return;
  }

  if (!RightPressed)
  {
    return;
  }

  const int threshold = ctx.Ui->RmbDragThresholdPx;
  if (!RightDragExceeded &&
      CursorDragDistancePx(pos, RightDownPos) > static_cast<float>(threshold))
  {
    RightDragExceeded = true;
  }

  if (!RightLookActive)
  {
    return;
  }

  if (auto camera = ctx.World->GetCurrentUserCamera())
  {
    camera->UpdateMouseMove(ctx.World, pos.x, pos.y);
  }
}

void UBlockInputController::OnKeyDelete(const BlockInputContext &ctx)
{
  TryInstantBreak(ctx);
}

void UBlockInputController::Tick(float dt, const BlockInputContext &ctx)
{
  if (!DrawingUse.empty())
  {
    if (!UpdateUseVisual(ctx))
      CancelPointerInteraction(ctx);
    return;
  }
  if (ctx.World)
    if (auto *c = ctx.World->GetControlledCreature())
    {
      if (!DrawingBow.empty())
      {
        auto *e = c->GetInventory().GetActiveEntryRef();
        if (!e || e->Id != DrawingBow || c->CarryHandCount > 0)
        {
          DrawingBow.clear();
          c->BowCharge = 0;
        }
        else
          c->BowCharge =
              std::clamp(std::chrono::duration<float>(
                             std::chrono::steady_clock::now() - BowDownTime)
                                 .count() /
                             1.1f,
                         .001f, 1.f);
        return;
      }
      if (c->CarryHandCount > 0)
      {
        CancelPointerInteraction(ctx);
        return;
      }
    }

  (void)dt;
  if (!ctx.Ui || !ctx.World)
  {
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  const bool inReach = ctx.World->IsBreakTargetInReach();
  const glm::ivec3 target = ctx.World->GetBreakBlockPos();

  if (DigStartedForHold)
  {
    if (ctx.World->HasBreakSession() || HasDigIntent(*ctx.World))
    {
      // Looking at another block or stepping out of reach drops the dig;
      // a still-held button re-arms on the new target right below.
      if (inReach && target == DigTarget)
      {
        return;
      }
      CancelDig(*ctx.World);
      DigStartedForHold = false;
    }
    else
    {
      // The block broke (or the resolver refused it): the next block under
      // the crosshair is dug after a short repeat delay while LMB stays held.
      ClearDigIntent(*ctx.World);
      DigStartedForHold = false;
      NextDigAllowed =
          now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<float>(kDigRepeatSeconds));
      return;
    }
  }
  else if (ctx.World->HasBreakSession())
  {
    // A break session this controller did not start (bot, command).
    return;
  }

  if (!LeftHeld || MeleeHold || !inReach || now < NextDigAllowed)
  {
    return;
  }

  // Iso / Cubatarium: hold LMB past breakMin to start break (any hotbar slot).
  // In Creative mode, instant break does not wait for BreakHoldMinSeconds.
  if (UsesHoldToBreak(ctx) &&
      !ModePolicy::IsCreativeInstantDig(ctx.World->GetGameMode()))
  {
    if (ShouldBlockBreakByMovement(ctx))
    {
      return;
    }
    const float holdSeconds =
        std::chrono::duration<float>(now - LeftDownTime).count();
    if (holdSeconds < ctx.Ui->BreakHoldMinSeconds)
    {
      return;
    }
  }

  // Classic: press already started the first dig; this repeats it while the
  // button is held (continuous digging).
  StartDig(ctx, target);
}

} // namespace cutum
