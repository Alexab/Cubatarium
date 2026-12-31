#pragma once
#include "Game/Interaction/BlockInputController.h"
#include "Game/Interaction/PlayerInteractionRouter.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Influence/InfluenceApplier.h"
#include "Creatures/Influence/InfluenceResolver.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include <chrono>
#include <thread>

namespace cutum
{
template <class Check> void RunItemUseInputQa(UWorld &world, Check check)
{
  auto *actor = world.GetControlledCreature();
  auto &inv = actor->GetInventory();
  InventoryEntryRef apple;
  apple.empty = false;
  apple.kind = InventoryEntryKind::Item;
  apple.Id = "apple";
  apple.count = 3;
  inv.Insert(apple);
  inv.SetActiveSlot(0, 0);
  actor->GetVitals().health = actor->GetVitals().maxHealth;
  actor->GetVitals().satiety = 20;
  UiSettings ui;
  BlockInputContext ctx;
  // The synchronous fixture borrows the world; it never owns its lifetime.
  ctx.World = std::shared_ptr<UWorld>(&world, [](UWorld *) {});
  ctx.Ui = &ui;
  UBlockInputController input;
  auto press = [&] { input.OnMouseButton(MouseButton::Right, true, {}, ctx); };
  auto release = [&]
  { input.OnMouseButton(MouseButton::Right, false, {}, ctx); };
  press();
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  input.Tick(0.f, ctx);
  check("held food projects actual controller duration without consumption",
        actor->ActiveItemUsePhase() > .001f &&
            actor->ActiveItemUsePhase() < 1.f &&
            inv.Count(InventoryEntryKind::Item, "apple") == 3);
  release();
  check("early food release clears presentation without consumption",
        actor->ActiveItemUsePhase() == 0 &&
            inv.Count(InventoryEntryKind::Item, "apple") == 3);
  press();
  inv.SetActiveSlot(0, 1);
  input.Tick(0.f, ctx);
  inv.SetActiveSlot(0, 0);
  check("returning to a canceled food slot cannot revive held state",
        actor->ActiveItemUsePhase() == 0);
  press();
  input.CancelPointerInteraction(ctx);
  check("pointer cancellation clears held state and preserves food",
        actor->ActiveItemUsePhase() == 0 &&
            inv.Count(InventoryEntryKind::Item, "apple") == 3);
  press();
  actor->CarryHandCount = 1;
  input.Tick(0.f, ctx);
  actor->CarryHandCount = 0;
  check("taking cargo cancels food presentation",
        actor->ActiveItemUsePhase() == 0);
  press();
  world.SetGameMode(WorldGameMode::Creative);
  input.Tick(0.f, ctx);
  world.SetGameMode(WorldGameMode::Survival);
  check("mode round trip cannot revive held food state",
        actor->ActiveItemUsePhase() == 0 &&
            inv.Count(InventoryEntryKind::Item, "apple") == 3);
  press();
  const auto *definition = world.GetItemDefinitionStorage()->Get("apple");
  std::this_thread::sleep_for(
      std::chrono::duration<float>(definition->Use.Duration + .025f));
  input.Tick(0.f, ctx);
  check("fully held food is ready without premature consumption",
        actor->ActiveItemUsePhase() == 1.f &&
            inv.Count(InventoryEntryKind::Item, "apple") == 3);
  release();
  actor->AdvanceInfluenceCooldown(10.f);
  auto use =
      InfluenceResolver::Resolve(world, *actor, world.GetGameMode(), nullptr);
  InfluenceApplier::Apply(world, use, world.GetGameMode(), 0.f);
  actor->ClearIntent();
  check("completed input consumes exactly one food and clears presentation",
        actor->ActiveItemUsePhase() == 0 &&
            inv.Count(InventoryEntryKind::Item, "apple") == 2 &&
            actor->GetVitals().satiety > 20);
  // The same click held out to an animal feeds it instead.
  PlayerAimRay aim;
  UCreature *pig = nullptr;
  if (world.GetPlayerAimRay(aim))
    for (int x = -8; x <= 8 && !pig; x += 4)
      for (int z = -8; z <= 8 && !pig; z += 4)
        if (x || z)
          pig = world.GetCreature(world.SpawnCreature(
              "pig", actor->GetBodyOrigin() + glm::vec3(x, 0.f, z), "",
              CreatureSpawnSource::Kept));
  check("an animal stands ready for feeding", pig != nullptr);
  if (pig)
  {
    pig->SetBodyOrigin(aim.Origin + aim.Dir * 1.5f - glm::vec3(0.f, .5f, 0.f));
    pig->GetVitals().satiety = 10;
    const float own = actor->GetVitals().satiety;
    press();
    check("food held out to an animal is not raised to the mouth",
          actor->ActiveItemUsePhase() == 0);
    release();
    check("a click feeds the animal one apple",
          inv.Count(InventoryEntryKind::Item, "apple") == 1 &&
              pig->GetVitals().satiety > 10 && pig->GetBond().trust > 0 &&
              actor->GetVitals().satiety == own);
    press();
    release();
    check("a second click waits until it has eaten",
          inv.Count(InventoryEntryKind::Item, "apple") == 1);
    pig->GetBond() = {};
    pig->GetBond().tame = true;
    inv.SetActiveSlot(0, 1);
    press();
    release();
    const bool waits = pig->GetBond().waiting;
    press();
    release();
    check("an empty hand tells a pet to wait and to follow",
          waits && !pig->GetBond().waiting);
    world.RemoveCreature(pig->GetId());
  }
  inv = UCreatureInventory{};
  inv.SetItemDefinitions(world.GetItemDefinitionStorage());
  inv.SetCreative(false);
}
} // namespace cutum
