#include "App/QA/ApplicationNativeQa.h"

#include "App/Application.h"
#include "App/Core.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Test/Native/ItemFieldConsumerQa.h"
#include "Test/Native/ItemLabArtQa.h"
#include "Test/Native/ItemLabDiagnosticsQa.h"
#include "Test/Native/ItemLabSceneQa.h"
#include "Test/Native/ItemPerformanceQa.h"
#include "Test/Native/ItemPresentationQa.h"
#include "Test/Native/ItemWorldVisualQa.h"
#include "Test/Native/ItemsInventoryQa.h"
#include "Test/Native/OwnershipQa.h"
#include "Test/Native/PlayerWindowCapture.h"
#include "Creatures/Core/Creature.h"
#include "Game/GameSession.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiIconSource.h"
#include "Gui/Core/GuiMetrics.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "Gui/Screens/PlayerWindowScreen.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Items/ItemDefinitionStorage.h"
#include "Render/Items/ItemGltfTextureCache.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include "Items/LegacyPhysicalCargoDrawAudit.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/GeometryEngine.h"
#include "Test/Native/PreviewGpuQa.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Math/GridMath.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace cutum
{

namespace
{
std::unique_ptr<UItemPerformanceQa> ItemPerformanceQa;
std::unique_ptr<UItemWorldVisualQa> ItemWorldVisualQa;
} // namespace

namespace native_qa
{

void BeginFpPerfTiming()
{
  if (ItemPerformanceQa)
    ItemPerformanceQa->BeginFpTiming();
}

void EndFpPerfTiming()
{
  if (ItemPerformanceQa)
    ItemPerformanceQa->EndFpTiming();
}

void RecordWorldCarryAudit(UWorld &world)
{
  if (ItemWorldVisualQa)
    ItemWorldVisualQa->RecordWorldCarry(world);
}

void DrawFpViewmodelWithAudit(UFpViewmodelRenderer &renderer,
                              FpViewmodelDrawParams &params)
{
  if (ItemWorldVisualQa)
  {
    FpViewmodelDrawAudit audit;
    ItemWorldVisualQa->PrepareFpAudit(audit);
    params.Audit = &audit;
    renderer.DrawWorldOverlay(params);
    ItemWorldVisualQa->RecordFpAudit(params, audit);
    return;
  }
  renderer.DrawWorldOverlay(params);
}

void PaintWorldWithAudits(UGeometryEngine &geometry, UWorld &world,
                          int width, int height, double viewDuration)
{
  if (!ItemWorldVisualQa)
  {
    geometry.Paint(width, height, viewDuration);
    world.RecordFirstRenderedRequiredRing();
    return;
  }
  std::vector<ItemSurfaceDrawAudit> worldItems;
  auto legacyLoose = ItemWorldVisualQa->CreateLegacyLooseAudit();
  auto heldLegacyCarrier = ItemWorldVisualQa->CreateLegacyHeldCarrierAudit();
  auto legacyPhysicalCargo = ItemWorldVisualQa->CreateLegacyPhysicalCargoAudit();
  auto naturalWornBody = ItemWorldVisualQa->CreateNaturalWornBodyAudit();
  auto *skinnedRat = ItemWorldVisualQa->CreateSkinnedRatAudit();
  auto *rigidWalker = ItemWorldVisualQa->CreateRigidWalkerAudit();
  {
    const auto *outerAudit = UItemSurfaceDrawAuditScope::Current;
    UItemSurfaceDrawAuditScope scope(&worldItems, legacyLoose.get(),
                                     outerAudit ? outerAudit->Field : nullptr);
    UHeldLegacyCarrierDrawAuditScope heldCarrierScope(heldLegacyCarrier.get());
    ULegacyPhysicalCargoDrawAuditScope physicalCargoScope(
        legacyPhysicalCargo.get());
    UNaturalWornBodyFieldAuditScope naturalWornScope(naturalWornBody.get());
    USkinnedCreatureFieldAuditScope skinnedRatScope(skinnedRat);
    URigidCreatureFieldAuditScope rigidWalkerScope(rigidWalker);
    geometry.Paint(width, height, viewDuration);
  }
  world.RecordFirstRenderedRequiredRing();
  ItemWorldVisualQa->RecordWorldItems(worldItems);
  if (legacyLoose)
    ItemWorldVisualQa->RecordLegacyLooseAudit(*legacyLoose);
  if (heldLegacyCarrier)
    ItemWorldVisualQa->RecordLegacyHeldCarrierAudit(*heldLegacyCarrier);
  if (legacyPhysicalCargo)
    ItemWorldVisualQa->RecordLegacyPhysicalCargoAudit(*legacyPhysicalCargo);
  if (naturalWornBody)
    ItemWorldVisualQa->RecordNaturalWornBodyAudit(*naturalWornBody);
  if (skinnedRat)
    ItemWorldVisualQa->RecordSkinnedRatAudit(*skinnedRat);
  if (rigidWalker)
    ItemWorldVisualQa->RecordRigidWalkerAudit(*rigidWalker);
}

bool CaptureWorldVisualQa(UWorld &world, UApplication &app,
                          int width, int height)
{
  return ItemWorldVisualQa && ItemWorldVisualQa->Capture(world, app, width, height);
}

} // namespace native_qa

void UApplication::RunOwnershipUiQa(const std::string &path)
{
  auto *CharacterSheetScreen = Overlays.CharacterSheet();
  auto *PaletteScreen = Overlays.Palette();
  if (!World || !GameSession || !CharacterSheetScreen || !PaletteScreen)
    throw std::runtime_error("Ownership UI fixture unavailable");
  auto *actor = World->GetControlledCreature();
  auto &inv = actor->GetInventory();
  auto savedInv = inv;
  const auto savedMode = World->GetGameMode();
  auto &physics = World->GetItemSystem();
  const auto position = actor->GetBodyOrigin();
  const auto savedInventoryKey = Ui.InventoryKey;
  const auto savedPaletteKey = Ui.PaletteKey;
  Ui.InventoryKey = "e";
  Ui.PaletteKey = "b";
  nlohmann::json report = {{"checks", nlohmann::json::array()}};
  auto check = [&](const std::string &name, bool ok)
  { report["checks"].push_back({{"name", name}, {"passed", ok}}); };
  auto click = [&](GuiRect bounds, GuiMouseButton button = GuiMouseButton::Left)
  {
    const int x = bounds.X + bounds.W / 2, y = bounds.Y + bounds.H / 2;
    const int physical = button == GuiMouseButton::Right
                             ? GLFW_MOUSE_BUTTON_RIGHT
                             : GLFW_MOUSE_BUTTON_LEFT;
    InputRouter.RouteMouseButton(*this, physical, true, x, y, 0);
    InputRouter.RouteMouseButton(*this, physical, false, x, y, 0);
  };
  for (auto mode : {WorldGameMode::Creative, WorldGameMode::Survival})
  {
    physics.Clear();
    World->SetGameMode(mode);
    inv = UCreatureInventory{};
    inv.SetItemDefinitions(World->GetItemDefinitionStorage());
    inv.SetCreative(mode == WorldGameMode::Creative);
    GameSession->CancelDrag();
    Overlays.SetOpen(OverlayId::Palette, false);
    Overlays.SetOpen(OverlayId::CharacterSheet, false);
    PaletteScreen->SetVisible(false);
    CharacterSheetScreen->SetVisible(false);
    InputRouter.RouteKey(*this, GLFW_KEY_E, GLFW_PRESS, 0);
    check(mode == WorldGameMode::Creative ? "E opens Creative catalog"
                                          : "E opens Survival backpack",
          mode == WorldGameMode::Creative
              ? Overlays.IsOpen(OverlayId::Palette) &&
                    !Overlays.IsOpen(OverlayId::CharacterSheet)
              : Overlays.IsOpen(OverlayId::CharacterSheet) &&
                    !Overlays.IsOpen(OverlayId::Palette));
    if (mode == WorldGameMode::Creative)
    {
      for (int frame = 0; frame < 24; ++frame)
        PaletteScreen->Update(0);
      check("large Creative block catalog finishes progressive grid loading",
            PaletteScreen->IsGridComplete() &&
                PaletteScreen->GetGridEntryCount() > 256);
      IconSource->ClearBlockIconCache();
      PaletteScreen->InvalidateGrid();
      PaletteScreen->Update(0);
      const auto iconsBefore = PaletteScreen->GetGridIconCount();
      PaletteScreen->Update(0);
      check("cold catalog icons appear while the background queue is pending",
            PaletteScreen->GetGridIconCount() > iconsBefore &&
                IconSource->PendingBlockIcons() > 0);
      const int gridX = PaletteScreen->GetViewportWidth() * 2 / 5;
      const int gridY = PaletteScreen->GetViewportHeight() * 11 / 20;
      SlotAddress firstPage, nextPage, restoredPage;
      const bool firstPicked =
          PaletteScreen->PickGridSlot(gridX, gridY, firstPage);
      InputRouter.RouteScroll(*this, 0, -20, gridX, gridY);
      PaletteScreen->Update(0);
      const bool nextPicked =
          PaletteScreen->PickGridSlot(gridX, gridY, nextPage);
      InputRouter.RouteScroll(*this, 0, 20, gridX, gridY);
      PaletteScreen->Update(0);
      check("catalog scrolling exposes new slots and restores the first page",
            firstPicked && nextPicked &&
                firstPage.entryId != nextPage.entryId &&
                PaletteScreen->PickGridSlot(gridX, gridY, restoredPage) &&
                restoredPage.entryId == firstPage.entryId);
    }
    InputRouter.RouteKey(*this, GLFW_KEY_B, GLFW_PRESS, 0);
    check("B respects mode and keeps a single player window",
          mode == WorldGameMode::Creative
              ? Overlays.IsOpen(OverlayId::Palette) &&
                    !Overlays.IsOpen(OverlayId::CharacterSheet)
              : !Overlays.IsOpen(OverlayId::Palette) &&
                    Overlays.IsOpen(OverlayId::CharacterSheet));
    Ui.InventoryKey = "i";
    Overlays.SetOpen(OverlayId::Palette, false);
    Overlays.SetOpen(OverlayId::CharacterSheet, false);
    PaletteScreen->SetVisible(false);
    CharacterSheetScreen->SetVisible(false);
    InputRouter.RouteKey(*this, GLFW_KEY_I, GLFW_PRESS, 0);
    check("rebound inventory action works",
          Overlays.IsOpen(OverlayId::Palette) ||
              Overlays.IsOpen(OverlayId::CharacterSheet));
    Ui.InventoryKey = "e";
    OpenPlayerWindow(1);
    InventoryEntryRef tool;
    tool.empty = false;
    tool.kind = InventoryEntryKind::Item;
    tool.Id = "iron_pickaxe";
    tool.count = 1;
    tool.wear = .53f;
    inv.Insert(tool);
    inv.Move(0, 21);
    inv.SetActiveSlot(2, 1);
    CharacterSheetScreen->Update(0);
    const auto identity = inv.GetSlot(21).instanceId;
    std::this_thread::sleep_for(std::chrono::milliseconds(320));
    click(CharacterSheetScreen->GetMainSlotBounds());
    check("full hand click retains worn instance and starts cursor transfer",
          inv.GetSlot(21).instanceId == identity &&
              inv.GetSlot(21).wear == .53f && GameSession->IsDragging() &&
              physics.Count() == 0);
    click(CharacterSheetScreen->GetDropButtonBounds());
    nlohmann::json bodies;
    physics.Serialize(bodies);
    bool found = false;
    for (const auto &r : bodies["world_physical_v2"])
      if (r["instance"].get<uint64_t>() == identity)
        found = true;
    check("Drop click transfers the actual hand instance into the world",
          inv.GetSlot(21).empty && found && !GameSession->IsDragging());
    for (int i = 0; i < 100; ++i)
      physics.Tick(*World, 1.f / 60);
    check("clicked Drop stays in world after pickup delay",
          inv.GetSlot(21).empty && physics.Count() == 1);
    if (mode == WorldGameMode::Creative)
    {
      auto ref = tool;
      ref.form = InventoryEntryForm::CatalogReference;
      ref.wear = 0;
      ref.instanceId = 0;
      inv.AssignToHotbar(2, 1, ref);
      CharacterSheetScreen->Update(0);
      const auto count = physics.Count();
      click(CharacterSheetScreen->GetDeleteButtonBounds());
      check("explicit delete removes only a catalog assignment",
            inv.GetSlot(21).empty && physics.Count() == count);
      inv.Insert(tool);
      inv.SetActiveSlot(0, 0);
      CharacterSheetScreen->Update(0);
      click(CharacterSheetScreen->GetDeleteButtonBounds());
      check("delete assignment cannot destroy a finite item",
            !inv.GetSlot(0).empty);
    }
  }
  physics.Clear();
  World->SetGameMode(WorldGameMode::Creative);
  inv = UCreatureInventory{};
  inv.SetItemDefinitions(World->GetItemDefinitionStorage());
  inv.SetCreative(true);
  const auto camera = World->GetCurrentUserCamera();
  const auto node =
      WorldPosToBlock(camera->GetPosition() + camera->GetFront() * 2.f);
  const auto previous = World->GetBlockWorld().GetBlock(node);
  World->ReplaceBlockAt(node, "stone");
  Overlays.SetOpen(OverlayId::Palette, false);
  Overlays.SetOpen(OverlayId::CharacterSheet, false);
  PaletteScreen->SetVisible(false);
  CharacterSheetScreen->SetVisible(false);
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_MIDDLE, true, 0, 0, 0);
  const auto *picked = inv.GetActiveEntryRef();
  check("middle button picks a catalog block without mining",
        picked && picked->IsCatalogReference() && picked->Id == "stone" &&
            World->GetBlockWorld().GetBlock(node) != BLOCK_AIR);
  const auto savedDropKey = Ui.DropKey;
  Ui.DropKey = "q";
  inv.SetActiveSlot(1, 2);
  InputRouter.RouteScroll(*this, 0, -1, 0, 0);
  check("wheel stays on the active hotbar row",
        inv.GetActiveBarIndex() == 1 && inv.GetActiveSlotIndex() == 3);
  InputRouter.RouteKey(*this, GLFW_KEY_ESCAPE, GLFW_PRESS, 0);
  InputRouter.RouteKey(*this, GLFW_KEY_E, GLFW_PRESS, 0);
  InputRouter.RouteScroll(*this, 0, 1, 0, 0);
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_MIDDLE, true, 0, 0, 0);
  InputRouter.RouteKey(*this, GLFW_KEY_F8, GLFW_PRESS, GLFW_MOD_CONTROL);
  check("Esc opens the menu at once and keeps the session",
        State == AppState::MainMenu && HasWorldSession());
  check("the menu blocks the item lab shortcut",
        !Overlays.IsOpen(OverlayId::ItemLab));
  check("the menu blocks inventory, wheel and pick block",
        !Overlays.IsOpen(OverlayId::Palette) &&
            !Overlays.IsOpen(OverlayId::CharacterSheet) &&
            inv.GetActiveBarIndex() == 1 && inv.GetActiveSlotIndex() == 3 &&
            inv.GetSlot(13).empty);
  InputRouter.RouteKey(*this, GLFW_KEY_ESCAPE, GLFW_PRESS, 0);
  check("Esc in the menu resumes gameplay", State == AppState::InGame);
  inv = UCreatureInventory{};
  inv.SetItemDefinitions(World->GetItemDefinitionStorage());
  World->SetGameMode(WorldGameMode::Survival);
  const bool oldDebugTools = Ui.DebugTools;
  Ui.DebugTools = false;
  InputRouter.RouteKey(*this, GLFW_KEY_F8, GLFW_PRESS, GLFW_MOD_CONTROL);
  check("survival blocks the item lab shortcut without debug tools",
        !Overlays.IsOpen(OverlayId::ItemLab));
  Ui.DebugTools = oldDebugTools;
  inv.Insert({InventoryEntryKind::Item, "apple", 2, false});
  inv.SetActiveSlot(0, 0);
  InputRouter.RouteKey(*this, GLFW_KEY_Q, GLFW_PRESS, 0);
  check("Q drops exactly one item",
        inv.Count(InventoryEntryKind::Item, "apple") == 1 &&
            physics.Count() == 1);
  Ui.DropKey = savedDropKey;
  World->GetBlockWorld().SetBlock(node, previous);
  physics.Clear();
  World->SetGameMode(savedMode);
  inv = savedInv;
  actor->SetBodyOrigin(position);
  Ui.InventoryKey = savedInventoryKey;
  Ui.PaletteKey = savedPaletteKey;
  GameSession->CancelDrag();
  OpenPlayerWindow(0);
  report["passed"] = true;
  for (const auto &c : report["checks"])
    if (!c["passed"].get<bool>())
      report["passed"] = false;
  std::ofstream out(path);
  out << report.dump(2) << '\n';
}

void UApplication::RunPlayerWindowQa(const std::string &path)
{
  auto *PlayerWindowScreen = Overlays.PlayerWindow();
  auto *CharacterSheetScreen = Overlays.CharacterSheet();
  auto *PaletteScreen = Overlays.Palette();
  const auto originalMode = World->GetGameMode();
  const auto originalScale = GuiContext->GetMetrics().Scale;
  const auto originalWidth = PlayerWindowScreen->GetViewportWidth();
  const auto originalHeight = PlayerWindowScreen->GetViewportHeight();
  auto originalInventory = World->GetControlledCreature()->GetInventory();
  auto &qaInventory = World->GetControlledCreature()->GetInventory();
  qaInventory = UCreatureInventory{};
  qaInventory.SetItemDefinitions(World->GetItemDefinitionStorage());
  qaInventory.SetCreative(true);
  InventoryEntryRef qaTool;
  qaTool.empty = false;
  qaTool.kind = InventoryEntryKind::Item;
  qaTool.Id = "iron_pickaxe";
  qaTool.count = 1;
  qaTool.wear = .27f;
  qaInventory.Insert(qaTool);
  auto qaBlock = qaTool;
  qaBlock.kind = InventoryEntryKind::Block;
  qaBlock.Id = "stone";
  qaBlock.count = 64;
  qaBlock.wear = 0;
  qaInventory.Insert(qaBlock);
  auto qaFood = qaTool;
  qaFood.Id = "apple";
  qaFood.count = 3;
  qaFood.wear = 0;
  qaInventory.Insert(qaFood);
  qaBlock.form = InventoryEntryForm::CatalogReference;
  qaBlock.count = 1;
  qaInventory.AssignToHotbar(3, 9, qaBlock);
  nlohmann::json report = {{"checks", nlohmann::json::array()},
                           {"layouts", nlohmann::json::array()}};
  auto equal = [](GuiRect a, GuiRect b)
  { return a.X == b.X && a.Y == b.Y && a.W == b.W && a.H == b.H; };
  auto check = [&](const std::string &name, bool ok)
  { report["checks"].push_back({{"name", name}, {"passed", ok}}); };
  auto click = [&](GuiRect b)
  {
    InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, true,
                                 b.X + b.W / 2, b.Y + b.H / 2, 0);
    InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, false,
                                 b.X + b.W / 2, b.Y + b.H / 2, 0);
  };
  for (auto mode : {WorldGameMode::Creative, WorldGameMode::Survival})
  {
    GameSession->SyncToWorldGameMode(mode);
    for (auto size : {std::pair<int, int>{1280, 720}, {1920, 1080}})
      for (float scale : {.75f, 1.f, 1.5f, 2.f})
      {
        GuiContext->ApplyUiScale(scale);
        PlayerWindowScreen->OnMetricsChanged(GuiContext->GetMetrics());
        PlayerWindowScreen->OnViewportChanged(size.first, size.second);
        OpenPlayerWindow(0);
        PlayerWindowScreen->Update(0);
        const auto reference = PlayerWindowScreen->GetLayout();
        auto *root = GetPlayerWindowRoot();
        for (int section : {4, 0, 1, 2, 3, 0})
        {
          click(PlayerWindowScreen->GetTabBounds(section));
          if (Overlays.IsOpen(OverlayId::CharacterSheet))
            CharacterSheetScreen->Update(0);
          if (Overlays.IsOpen(OverlayId::Palette))
            PaletteScreen->Update(0);
          PlayerWindowScreen->Update(0);
          const auto current = PlayerWindowScreen->GetLayout();
          const int expected =
              section == 4 && mode == WorldGameMode::Survival ? 0 : section;
          bool ok = GetPlayerWindowRoot() == root &&
                    PlayerWindowScreen->GetSection() == expected &&
                    equal(reference.Window, current.Window) &&
                    equal(reference.Tabs, current.Tabs) &&
                    equal(reference.Preview, current.Preview) &&
                    equal(reference.Content, current.Content) &&
                    equal(reference.Footer, current.Footer) &&
                    current.Window.X >= 0 && current.Window.Y >= 0 &&
                    current.Window.X + current.Window.W <= size.first &&
                    current.Window.Y + current.Window.H <= size.second;
          if (mode == WorldGameMode::Creative && (section == 0 || section == 4))
          {
            if (section == 4)
              PaletteScreen->RenderPreview();
            const auto imagePath =
                std::filesystem::path(path + ".frames") /
                (std::to_string(size.first) + "x" +
                 std::to_string(size.second) + "_" +
                 std::to_string(int(scale * 100)) +
                 (section == 4 ? "_catalog.png" : "_backpack.png"));
            ok = CapturePlayerWindow(*GuiContext, *root, size.first,
                                     size.second, imagePath) &&
                 ok;
          }
          report["layouts"].push_back(
              {{"mode",
                mode == WorldGameMode::Creative ? "creative" : "survival"},
               {"width", size.first},
               {"height", size.second},
               {"scale", scale},
               {"section", section},
               {"passed", ok},
               {"window",
                {current.Window.X, current.Window.Y, current.Window.W,
                 current.Window.H}}});
        }
      }
  }
  GameSession->SyncToWorldGameMode(WorldGameMode::Creative);
  GuiContext->ApplyUiScale(1.f);
  PlayerWindowScreen->OnMetricsChanged(GuiContext->GetMetrics());
  PlayerWindowScreen->OnViewportChanged(1280, 720);
  OpenPlayerWindow(0);
  CharacterSheetScreen->Update(0);
  qaInventory.SetActiveSlot(2, 3);
  CharacterSheetScreen->Update(0);
  PlayerWindowScreen->Update(0);
  const auto toolIdentity = qaInventory.GetSlot(0).instanceId;
  const auto from = CharacterSheetScreen->GetBackpackSlotBounds(0);
  const auto to = PlayerWindowScreen->GetHotbarBounds(3);
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, true,
                               from.X + from.W / 2, from.Y + from.H / 2, 0);
  InputRouter.RouteMouseMove(*this, to.X + to.W / 2, to.Y + to.H / 2, 0);
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, false,
                               to.X + to.W / 2, to.Y + to.H / 2, 0);
  check("shared footer transfers worn instances into the active inventory row",
        qaInventory.GetSlot(0).empty &&
            qaInventory.GetSlot(23).instanceId == toolIdentity &&
            qaInventory.GetSlot(23).wear == .27f);
  click(PlayerWindowScreen->GetHotbarBounds(4));
  check("shared footer selects within the active inventory row",
        qaInventory.GetActiveBarIndex() == 2 &&
            qaInventory.GetActiveSlotIndex() == 4);
  click(CharacterSheetScreen->GetSearchBounds());
  for (char c : std::string("stone"))
    InputRouter.RouteChar(*this, unsigned(c));
  const auto backpackState = CharacterSheetScreen->GetSectionStateKey();
  click(PlayerWindowScreen->GetTabBounds(4));
  PaletteScreen->OpenWithMainTab(0);
  for (int i = 0; i < 4; ++i)
    PaletteScreen->Update(0);
  const auto catalogArea = PlayerWindowScreen->GetLayout().Content;
  const auto unscrolled = PaletteScreen->GetSectionStateKey();
  InputRouter.RouteScroll(*this, 0, -5, catalogArea.X + catalogArea.W / 2,
                          catalogArea.Y + catalogArea.H / 2);
  PaletteScreen->Update(0);
  const auto scrolled = PaletteScreen->GetSectionStateKey();
  click(PlayerWindowScreen->GetTabBounds(0));
  click(PlayerWindowScreen->GetTabBounds(4));
  PaletteScreen->Update(0);
  check("nonzero catalog scroll survives backpack roundtrip",
        scrolled != unscrolled &&
            PaletteScreen->GetSectionStateKey() == scrolled);
  PaletteScreen->OpenWithMainTab(4);
  for (int i = 0; i < 4; ++i)
    PaletteScreen->Update(0);
  const auto gridArea = PlayerWindowScreen->GetLayout().Content;
  const auto &theme = GuiContext->GetTheme();
  const int searchH = std::max(GuiContext->GetMetrics().Dp(26),
                               theme.FontSizeBody + theme.Padding * 2);
  const int hintH = gridArea.W >= GuiContext->GetMetrics().Dp(650)
                        ? theme.FontSizeBody + theme.Padding
                        : 0;
  const int gridY = gridArea.Y + theme.Padding * 3 + theme.TabBarHeight * 2 +
                    searchH + theme.Padding / 2 + hintH + theme.Padding / 2 +
                    theme.Padding;
  click({gridArea.X + theme.Padding, gridY, theme.HotbarSlotSize,
         theme.HotbarSlotSize});
  PaletteScreen->Update(0);
  const auto beforeRotation = PaletteScreen->GetSectionStateKey();
  const auto previewBounds = PaletteScreen->GetPreviewBounds();
  const int previewX = previewBounds.X + previewBounds.W / 2;
  const int previewY = previewBounds.Y + previewBounds.H / 2;
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, true, previewX,
                               previewY, 0);
  InputRouter.RouteMouseMove(*this, previewX + 30, previewY + 12, 0);
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, false,
                               previewX + 30, previewY + 12, 0);
  check("catalog selection and preview rotation use the shared input tree",
        PaletteScreen->GetSectionStateKey() != beforeRotation);
  const auto catalogState = PaletteScreen->GetSectionStateKey();
  click(PlayerWindowScreen->GetTabBounds(0));
  CharacterSheetScreen->Update(0);
  check("backpack search and section state survive catalog roundtrip",
        CharacterSheetScreen->GetSectionStateKey() == backpackState);
  click(PlayerWindowScreen->GetTabBounds(4));
  PaletteScreen->Update(0);
  check("catalog category selection and scroll survive backpack roundtrip",
        PaletteScreen->GetSectionStateKey() == catalogState &&
            PaletteScreen->GetActiveMainTab() == 4);
  click(PlayerWindowScreen->GetTabBounds(3));
  CharacterSheetScreen->Update(0);
  const auto area = PlayerWindowScreen->GetLayout().Content;
  const int pad = GuiContext->GetMetrics().Dp(8),
            line = GuiContext->GetMetrics().Dp(24);
  click({area.X + pad, area.Y + pad, area.W - pad * 2, line + pad / 2});
  CharacterSheetScreen->Update(0);
  const auto appearanceState = CharacterSheetScreen->GetSectionStateKey();
  click(PlayerWindowScreen->GetTabBounds(4));
  click(PlayerWindowScreen->GetTabBounds(3));
  CharacterSheetScreen->Update(0);
  check("unapplied appearance draft survives catalog roundtrip",
        CharacterSheetScreen->GetSectionStateKey() == appearanceState);
  // Cancel the draft through the same button as the player.
  click({area.X + pad, area.Y + pad + 5 * (line + pad), area.W - pad * 2,
         line + pad / 2});
  OpenPlayerWindow(0);
  click(CharacterSheetScreen->GetSearchBounds());
  InputRouter.RouteKey(*this, GLFW_KEY_A, GLFW_PRESS, GLFW_MOD_CONTROL);
  InputRouter.RouteKey(*this, GLFW_KEY_BACKSPACE, GLFW_PRESS, 0);
  if (std::getenv("CUBA_PALETTE_GRID_QA"))
  {
    GameSession->SyncToWorldGameMode(WorldGameMode::Creative);
    OpenPlayerWindow(4);
    PaletteScreen->OpenWithMainTab(0);
    IconSource->ClearBlockIconCache();
    PaletteScreen->Update(0);
    const auto first = InspectPaletteGridStorage();
    const auto beforeIcons = PaletteScreen->GetGridIconCount();
    PaletteScreen->Update(0);
    const auto next = InspectPaletteGridStorage();
    const auto afterIcons = PaletteScreen->GetGridIconCount();
    const auto pending = IconSource->PendingBlockIcons();
    for (int frame = 0; frame < 24 && !PaletteScreen->IsGridComplete(); ++frame)
      PaletteScreen->Update(0);
    const auto complete = InspectPaletteGridStorage();
    auto row = [](const PaletteGridStorage &storage)
    {
      return nlohmann::json{{"supported", storage.supported},
                            {"rows", storage.rows},
                            {"widgets", storage.widgets},
                            {"complete", storage.complete},
                            {"callbacks", storage.callbacks},
                            {"callback_bytes", storage.callback_bytes},
                            {"requested", storage.requested}};
    };
    report["palette_grid"] = {
        {"first", row(first)},         {"next", row(next)},
        {"complete", row(complete)},   {"before_icons", beforeIcons},
        {"after_icons", afterIcons},   {"pending_icons", pending}};
    check("catalog publishes complete bounded batches with shared rows",
          first.supported && next.supported && complete.supported &&
              first.widgets == 256 && first.rows > first.widgets &&
              next.widgets > first.widgets &&
              next.widgets <= first.widgets + 256 && complete.complete &&
              complete.rows == complete.widgets &&
              complete.callbacks == complete.widgets * 2 &&
              !complete.callback_bytes);
    check("visible catalog icons progress while background work remains queued",
          afterIcons > beforeIcons && pending > 0);
    const int gridX = PaletteScreen->GetViewportWidth() * 2 / 5;
    const int gridY = PaletteScreen->GetViewportHeight() * 11 / 20;
    SlotAddress held;
    const bool picked = PaletteScreen->PickGridSlot(gridX, gridY, held);
    const bool pressed = InputRouter.RouteMouseButton(
        *this, GLFW_MOUSE_BUTTON_LEFT, true, gridX, gridY, 0);
    const bool captured = Overlays.HasAnyCapture();
    EnterInGameInputState();
    const bool released =
        !Overlays.HasAnyCapture() && !Overlays.GetPressedWidget();
    OpenPlayerWindow(4);
    PaletteScreen->OpenWithMainTab(4);
    PaletteScreen->Update(0);
    const auto afterReset = InspectPaletteGridStorage();
    InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, false, gridX,
                                 gridY, 0);
    check("resetting gameplay input retires the held catalog slot before "
          "publishing another tab",
          picked && pressed && captured && released && afterReset.supported &&
              afterReset.current && afterReset.kind == ContentKind::Item);
  }
  GameSession->CancelDrag();
  GameSession->SyncToWorldGameMode(originalMode);
  World->GetControlledCreature()->GetInventory() = originalInventory;
  GuiContext->ApplyUiScale(originalScale);
  PlayerWindowScreen->OnMetricsChanged(GuiContext->GetMetrics());
  PlayerWindowScreen->OnViewportChanged(originalWidth, originalHeight);
  OpenPlayerWindow(0);
  report["passed"] = true;
  for (const auto *rows : {"checks", "layouts"})
    for (const auto &entry : report[rows])
      if (!entry["passed"].get<bool>())
        report["passed"] = false;
  std::ofstream out(path);
  out << report.dump(2) << '\n';
}

void UApplication::RunItemLabQa(const std::string &path)
{
  nlohmann::json before;
  World->GetControlledCreature()->GetInventory().SerializeToJson(before);
  InputRouter.RouteKey(*this, GLFW_KEY_F8, GLFW_PRESS, GLFW_MOD_CONTROL);
  auto *ItemLabScreen = Overlays.ItemLab();
  if (!ItemLabScreen)
    throw std::runtime_error("Item Lab did not open");
  nlohmann::json report = {{"passed", true},
                           {"checks", nlohmann::json::array()}};
  auto check = [&](const std::string &name, bool ok)
  {
    report["checks"].push_back({{"name", name}, {"passed", ok}});
    if (!ok)
      report["passed"] = false;
  };
  int displayWidth = 0, displayHeight = 0;
  glfwGetFramebufferSize(Window, &displayWidth, &displayHeight);
  ItemLabScreen->OnViewportChanged(displayWidth, displayHeight);
  ItemLabScreen->Update(0);
  report["display"] = {{"width", displayWidth},
                       {"height", displayHeight},
                       {"scale", Ui.UiScaleUser},
                       {"effective_scale", GetUiScale()}};
  check("catalog includes every item",
        ItemLabScreen->GetItemCount() ==
            Core->GetItemDefinitionStorage()->ListCatalogIds().size());
  for (const auto &id : Core->GetItemDefinitionStorage()->ListCatalogIds())
  {
    ItemLabScreen->SelectItem(id);
    ItemLabScreen->Update(0);
    check("published preview " + id, ItemLabScreen->GetPreviewTexture(0) != 0);
  }
  ItemLabScreen->SelectItem("bucket");
  ItemLabScreen->Update(0);
  const auto bucketModel =
      IUPlatformPaths::Current().AssetRoot() / "models/items/bucket/model.gltf";
  const auto archive =
      bucketModel.parent_path() / "_itemgen_reference/model.gltf";
  check("archived reference selected when available",
        ItemLabScreen->UsesArchivedReference() ==
            std::filesystem::is_regular_file(archive));
  if (ItemLabScreen->UsesArchivedReference())
  {
    check("reference differs from current candidate",
          ItemLabScreen->GetReferencePath() !=
              ItemLabScreen->GetCandidatePath());
    report["archived_reference"] =
        ItemLabScreen->GetReferencePath().generic_string();
    report["candidate"] = ItemLabScreen->GetCandidatePath().generic_string();
    report["staged_candidate"] = ItemLabScreen->UsesStagedCandidate();
  }
  for (int mode = 0; mode < 7; ++mode)
  {
    ItemLabScreen->SetMode(mode);
    ItemLabScreen->Update(0);
    check("candidate inspection mode " + std::to_string(mode),
          ItemLabScreen->HasCandidate());
    check("capture inspection mode " + std::to_string(mode),
          CapturePlayerWindow(*GuiContext, *ItemLabScreen->GetRoot(),
                              ItemLabScreen->GetViewportWidth(),
                              ItemLabScreen->GetViewportHeight(),
                              std::filesystem::path(path + ".frames") /
                                  ("mode_" + std::to_string(mode) + ".png")));
  }
  auto click = [&](const GuiRect &b)
  {
    for (bool pressed : {true, false})
      InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, pressed,
                                   b.X + b.W / 2, b.Y + b.H / 2, 0);
  };
  click(ItemLabScreen->GetStateControlBounds(2));
  ItemLabScreen->Update(0);
  check("independent fill click does not activate use",
        ItemLabScreen->VisualInputs(1).HasWater &&
            ItemLabScreen->VisualInputs(1).UsePhase == 0 &&
            ItemLabScreen->GetPosePreset() == -1);
  click(ItemLabScreen->GetStateControlBounds(1));
  ItemLabScreen->Update(0);
  check("unsupported bucket use control cannot change state",
        ItemLabScreen->VisualInputs(1).UsePhase == 0);
  ItemLabScreen->SelectItem("waterskin");
  ItemLabScreen->Update(0);
  click(ItemLabScreen->GetStateControlBounds(1));
  ItemLabScreen->Update(0);
  check("independent use click preserves fill",
        ItemLabScreen->VisualInputs(1).HasWater &&
            ItemLabScreen->VisualInputs(1).UsePhase == .25f);
  click(ItemLabScreen->GetMotionBounds());
  click(ItemLabScreen->GetMotionBounds());
  ItemLabScreen->Update(.5);
  check("playing character motion does not animate item state",
        ItemLabScreen->VisualInputs(1).HasWater &&
            ItemLabScreen->VisualInputs(1).UsePhase == .25f);
  click(ItemLabScreen->GetMotionBounds());
  ItemLabScreen->SelectItem("bucket");
  ItemLabScreen->Update(0);
  const auto exports =
      IUPlatformPaths::Current().AssetRoot() / "item_lab_exports";
  const auto exportReport = exports / "bucket-6.json";
  std::filesystem::remove(exportReport);
  for (const auto &suffix : {"-reference.png", "-candidate.png"})
    std::filesystem::remove(exports / (std::string("bucket-6") + suffix));
  click(ItemLabScreen->GetExportBounds());
  check("export writes fresh report",
        std::filesystem::is_regular_file(exportReport));
  if (std::filesystem::is_regular_file(exportReport))
  {
    std::ifstream file(exportReport);
    const auto exported = nlohmann::json::parse(file);
    check("export includes exact resource costs and authoritative contacts",
          exported.value("schema_version", 0) == 5 &&
              exported.at("pose") == "Custom" &&
              exported.at("state_controls").at("fill") == 1.f &&
              exported.at("state_controls").at("use") == .25f &&
              exported.at("panels").size() == 2 &&
              exported.at("panels")[1]
                      .at("geometry_buffer_bytes")
                      .get<uint64_t>() > 0 &&
              exported.at("panels")[1].at("rgba8_mip_bytes").get<uint64_t>() >
                  0 &&
              exported.at("panels")[1].at("contacts").contains("right") &&
              exported.at("panels")[1].at("physical").contains("size"));
  }
  for (const auto &suffix : {"-reference.png", "-candidate.png"})
    check(std::string("export image ") + suffix,
          std::filesystem::is_regular_file(exports /
                                           (std::string("bucket-6") + suffix)));
  const auto revision = UItemDefinitionStorage::ContentRevision();
  click(ItemLabScreen->GetReloadBounds());
  ItemLabScreen->Update(0);
  check("reload invalidates gameplay visual caches",
        UItemDefinitionStorage::ContentRevision() > revision &&
            ItemLabScreen->HasCandidate());
  check("reload preserves independent custom container state",
        ItemLabScreen->VisualInputs(1).HasWater &&
            ItemLabScreen->VisualInputs(1).UsePhase == .25f &&
            ItemLabScreen->GetPosePreset() == -1);
  ItemLabScreen->SetPosePreset(0);
  ItemLabScreen->SetMode(0);
  for (int pose = 0; pose < 3; ++pose)
  {
    ItemLabScreen->SetPosePreset(pose);
    ItemLabScreen->Update(0);
    check("state preview " + std::to_string(pose),
          ItemLabScreen->HasCandidate());
    check("state capture " + std::to_string(pose),
          CapturePlayerWindow(*GuiContext, *ItemLabScreen->GetRoot(),
                              ItemLabScreen->GetViewportWidth(),
                              ItemLabScreen->GetViewportHeight(),
                              std::filesystem::path(path + ".frames") /
                                  ("pose_" + std::to_string(pose) + ".png")));
  }
  RunItemLabSceneQa(*ItemLabScreen, *GuiContext,
                    std::filesystem::path(path + ".frames"), report);
  RunItemLabDiagnosticsQa(
      *ItemLabScreen, *GuiContext,
      Core->GetItemDefinitionStorage()->ListCatalogIds(),
      std::filesystem::path(path + ".frames") / "diagnostics", report);
  if (const char *art = std::getenv("CUBA_ITEM_LAB_ART_QA");
      art && std::string(art) == "1")
    RunItemLabArtQa(*ItemLabScreen,
                    Core->GetItemDefinitionStorage()->ListCatalogIds(),
                    std::filesystem::path(path + ".frames") / "art", report);
  ItemLabScreen->SetPosePreset(0);
  click(ItemLabScreen->GetPoseBounds());
  check("pointer switches state preset", ItemLabScreen->GetPosePreset() == 1);
  ItemLabScreen->SetPosePreset(0);
  const float scale = GuiContext->GetUiScale();
  const int originalWidth = ItemLabScreen->GetViewportWidth();
  const int originalHeight = ItemLabScreen->GetViewportHeight();
  for (auto size : {glm::ivec2(1280, 720), glm::ivec2(1920, 1080)})
    for (float uiScale : {1.f, 1.5f, 2.f})
    {
      GuiContext->ApplyUiScale(uiScale);
      ItemLabScreen->OnViewportChanged(size.x, size.y);
      ItemLabScreen->Update(0);
      const std::string label = std::to_string(size.x) + "x" +
                                std::to_string(size.y) + "_" +
                                std::to_string(int(uiScale * 100));
      check("layout " + label, ItemLabScreen->LayoutValid());
      check("capture " + label,
            CapturePlayerWindow(
                *GuiContext, *ItemLabScreen->GetRoot(), size.x, size.y,
                std::filesystem::path(path + ".frames") / (label + ".png")));
    }
  GuiContext->ApplyUiScale(scale);
  ItemLabScreen->OnViewportChanged(originalWidth, originalHeight);
  const auto button = ItemLabScreen->GetModeBounds();
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, true,
                               button.X + button.W / 2, button.Y + button.H / 2,
                               0);
  InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, false,
                               button.X + button.W / 2, button.Y + button.H / 2,
                               0);
  check("pointer switches inspection mode", ItemLabScreen->GetMode() == 1);
  InputRouter.RouteKey(*this, GLFW_KEY_ESCAPE, GLFW_PRESS, 0);
  check("Escape closes studio",
        !Overlays.IsOpen(OverlayId::ItemLab) &&
            GuiContext->GetScreen() == nullptr);
  nlohmann::json after;
  World->GetControlledCreature()->GetInventory().SerializeToJson(after);
  check("studio preserves player property", before == after);
  std::ofstream out(path);
  out << report.dump(2) << '\n';
}

void UApplication::RunInventoryIconsQa(const std::string &path)
{
  auto *PlayerWindowScreen = Overlays.PlayerWindow();
  auto *CharacterSheetScreen = Overlays.CharacterSheet();
  const auto originalMode = World->GetGameMode();
  auto &inventory = World->GetControlledCreature()->GetInventory();
  const auto originalInventory = inventory;
  const auto originalScale = GuiContext->GetMetrics().Scale;
  const auto originalWidth = PlayerWindowScreen->GetViewportWidth();
  const auto originalHeight = PlayerWindowScreen->GetViewportHeight();
  GameSession->SyncToWorldGameMode(WorldGameMode::Creative);
  GuiContext->ApplyUiScale(1.f);
  PlayerWindowScreen->OnMetricsChanged(GuiContext->GetMetrics());
  PlayerWindowScreen->OnViewportChanged(1280, 720);
  OpenPlayerWindow(0);
  nlohmann::json report = {{"checks", nlohmann::json::array()},
                           {"counts", nlohmann::json::object()}};
  auto expectedIcon = [&](InventoryEntryKind kind,
                          const std::string &id) -> unsigned
  {
    switch (kind)
    {
    case InventoryEntryKind::Block:
      return IconSource->GetBlockIconTexture(id);
    case InventoryEntryKind::Item:
      return IconSource->GetItemIconTexture(id);
    case InventoryEntryKind::Object:
      return IconSource->GetObjectIconTexture(id);
    case InventoryEntryKind::UCreature:
      return IconSource->GetCreatureIconTexture(id);
    case InventoryEntryKind::Skin:
      return IconSource->GetSkinIconTexture(id);
    }
    return 0;
  };
  auto reset = [&]
  {
    inventory = UCreatureInventory{};
    inventory.SetItemDefinitions(World->GetItemDefinitionStorage());
    inventory.SetCreative(true);
    inventory.SetActiveSlot(0, 0);
  };
  auto entry = [](InventoryEntryKind kind, const std::string &id)
  {
    InventoryEntryRef e;
    e.empty = false;
    e.kind = kind;
    e.Id = id;
    e.count = 1;
    e.form = InventoryEntryForm::CatalogReference;
    return e;
  };
  auto verify = [&](InventoryEntryKind kind, const std::string &id, size_t slot,
                    const std::string &location)
  {
    auto expected = expectedIcon(kind, id);
    IconSource->WarmupItemIcons(8);
    if (!expected)
      expected = expectedIcon(kind, id);
    CharacterSheetScreen->Update(0);
    PlayerWindowScreen->Update(0);
    const auto actual = CharacterSheetScreen->GetBackpackIconTexture(slot);
    const auto footer = PlayerWindowScreen->GetHotbarIconTexture(
        inventory.GetActiveSlotIndex());
    const bool ok = expected != 0 && actual == expected &&
                    (location == "recovery" || footer == expected);
    report["checks"].push_back({{"kind", int(kind)},
                                {"id", id},
                                {"location", location},
                                {"expected", expected},
                                {"backpack", actual},
                                {"footer", footer},
                                {"passed", ok}});
    return ok;
  };
  const auto &catalog = GameSession->GetContentCatalog();
  for (auto kind : {ContentKind::Object, ContentKind::UCreature,
                    ContentKind::Skin, ContentKind::Item})
  {
    const auto inventoryKind =
        kind == ContentKind::Object      ? InventoryEntryKind::Object
        : kind == ContentKind::UCreature ? InventoryEntryKind::UCreature
        : kind == ContentKind::Item      ? InventoryEntryKind::Item
                                         : InventoryEntryKind::Skin;
    const std::string label = kind == ContentKind::Object      ? "objects"
                              : kind == ContentKind::UCreature ? "creatures"
                              : kind == ContentKind::Item      ? "items"
                                                               : "skins";
    std::set<std::string> ids;
    for (const auto &type : catalog.GetTypeIds(kind))
      for (const auto &e : catalog.GetEntries(kind, type))
        ids.insert(e.Id);
    report["counts"][label] = ids.size();
    if (kind == ContentKind::Item)
    {
      const auto expected = World->GetItemDefinitionStorage()->ListCatalogIds();
      report["items_catalog_complete"] =
          (ids == std::set<std::string>(expected.begin(), expected.end()));
    }
    size_t index = 0;
    for (const auto &id : ids)
    {
      const size_t slot = index % 40;
      if (slot == 0)
        reset();
      inventory.AssignToHotbar(slot / 10, slot % 10, entry(inventoryKind, id));
      inventory.SetActiveSlot(slot / 10, slot % 10);
      verify(inventoryKind, id, slot, "backpack");
      ++index;
      if (index % 40 == 0 || index == ids.size())
      {
        const auto imagePath =
            std::filesystem::path(path + ".frames") /
            (label + "_" + std::to_string((index - 1) / 40) + ".png");
        if (!CapturePlayerWindow(*GuiContext, *GetPlayerWindowRoot(), 1280, 720,
                                 imagePath))
          throw std::runtime_error("Cannot capture inventory icon page");
      }
    }
  }
  reset();
  for (const char *id : {"bucket", "waterskin"})
  {
    reset();
    const auto *def = World->GetItemDefinitionStorage()->Get(id);
    const auto asset =
        def ? FindItemSurfaceAsset(IUPlatformPaths::Current().AssetRoot() /
                                       def->ModelPath,
                                   UItemDefinitionStorage::ContentRevision())
            : nullptr;
    int maximum = 0;
    if (asset)
      for (const auto &binding : asset->Bindings)
        if (binding.Channel == ItemVisualChannel::FillUnits)
          maximum = std::max(maximum, int(std::ceil(binding.Maximum)));
    report["container_state_support"][id] = maximum > 0;
    if (std::string(id) == "bucket")
      report["container_state_supported"] = maximum > 0;
    if (maximum <= 0)
      continue;
    auto container = entry(InventoryEntryKind::Item, id);
    container.form = InventoryEntryForm::FiniteStack;
    inventory.AssignToHotbar(0, 0, container);
    inventory.SetActiveSlot(0, 0);
    unsigned restIcon = 0;
    std::set<unsigned> filledIcons;
    int step = 0;
    const std::vector<int> sequence =
        maximum > 1 ? std::vector<int>{0, maximum / 2, maximum, 0}
                    : std::vector<int>{0, maximum, 0};
    for (int units : sequence)
    {
      auto *current = inventory.GetSlotMutable(0);
      current->contentsUnits = units;
      current->contentsId = units ? "water" : "";
      auto expected = IconSource->GetEntryIcon(*current);
      IconSource->WarmupItemIcons(8);
      expected = IconSource->GetEntryIcon(*current);
      CharacterSheetScreen->Update(0);
      PlayerWindowScreen->Update(0);
      const auto actual = CharacterSheetScreen->GetBackpackIconTexture(0);
      const auto footer = PlayerWindowScreen->GetHotbarIconTexture(0);
      if (step == 0)
        restIcon = expected;
      const bool correctState =
          units == 0
              ? expected == restIcon
              : expected != restIcon && filledIcons.insert(expected).second;
      report["checks"].push_back(
          {{"id", id},
           {"location", "contents-state"},
           {"units", units},
           {"expected", expected},
           {"backpack", actual},
           {"footer", footer},
           {"passed", expected != 0 && actual == expected &&
                          footer == expected && correctState}});
      if (!CapturePlayerWindow(
              *GuiContext, *GetPlayerWindowRoot(), 1280, 720,
              std::filesystem::path(path + ".frames") /
                  (std::string(id) + "_fill_" + std::to_string(step) + ".png")))
        throw std::runtime_error("Cannot capture stateful inventory icon");
      ++step;
    }
  }
  reset();
  auto sample = [&](ContentKind kind) -> std::string
  {
    for (const auto &type : catalog.GetTypeIds(kind))
    {
      const auto entries = catalog.GetEntries(kind, type);
      if (!entries.empty())
        return entries.front().Id;
    }
    throw std::runtime_error(
        "Inventory icon QA requires a catalog sample for kind " +
        std::to_string(int(kind)));
  };
  const std::vector<InventoryEntryRef> mixed = {
      entry(InventoryEntryKind::Block, "stone"),
      entry(InventoryEntryKind::Item, "iron_pickaxe"),
      entry(InventoryEntryKind::UCreature, "dolphin"),
      entry(InventoryEntryKind::Object, sample(ContentKind::Object)),
      entry(InventoryEntryKind::Skin, sample(ContentKind::Skin)),
      entry(InventoryEntryKind::Item, "bucket")};
  for (size_t i = 0; i < mixed.size(); ++i)
  {
    inventory.AssignToHotbar(0, i, mixed[i]);
    inventory.SetActiveSlot(0, i);
    verify(mixed[i].kind, mixed[i].Id, i, "mixed");
  }
  if (!CapturePlayerWindow(*GuiContext, *GetPlayerWindowRoot(), 1280, 720,
                           std::filesystem::path(path + ".frames") /
                               "mixed_dolphin.png"))
    throw std::runtime_error("Cannot capture mixed inventory");
  nlohmann::json state;
  inventory.SerializeToJson(state);
  state["creative_recovery"] = nlohmann::json::array();
  for (size_t i = 0; i < mixed.size(); ++i)
    state["creative_recovery"].push_back(state["creative_slots"][i]);
  inventory.DeserializeFromJson(state);
  CharacterSheetScreen->Update(0);
  const auto recovery = CharacterSheetScreen->GetRecoveryButtonBounds();
  auto clickRecovery = [&]
  {
    InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, true,
                                 recovery.X + recovery.W / 2,
                                 recovery.Y + recovery.H / 2, 0);
    InputRouter.RouteMouseButton(*this, GLFW_MOUSE_BUTTON_LEFT, false,
                                 recovery.X + recovery.W / 2,
                                 recovery.Y + recovery.H / 2, 0);
  };
  clickRecovery();
  for (size_t i = 0; i < mixed.size(); ++i)
    verify(mixed[i].kind, mixed[i].Id, i, "recovery");
  if (!CapturePlayerWindow(*GuiContext, *GetPlayerWindowRoot(), 1280, 720,
                           std::filesystem::path(path + ".frames") /
                               "recovery.png"))
    throw std::runtime_error("Cannot capture inventory recovery");
  clickRecovery();
  GameSession->SyncToWorldGameMode(originalMode);
  inventory = originalInventory;
  GuiContext->ApplyUiScale(originalScale);
  PlayerWindowScreen->OnMetricsChanged(GuiContext->GetMetrics());
  PlayerWindowScreen->OnViewportChanged(originalWidth, originalHeight);
  OpenPlayerWindow(0);
  report["passed"] = report.value("items_catalog_complete", false);
  for (const auto &row : report["checks"])
    if (!row["passed"].get<bool>())
      report["passed"] = false;
  std::ofstream out(path);
  out << report.dump(2) << '\n';
}

void UApplication::UpdateNativeItemsQa(double dt)
{
  struct NativeItemsQaEnv
  {
    const char *ItemWorldVisualQa{nullptr};
    const char *ItemPerfQa{nullptr};
    const char *ItemPerfScene{nullptr};
    const char *ItemPresentationQa{nullptr};
    const char *ItemFieldConsumerQa{nullptr};
    const char *ItemLabPreviewGpuQa{nullptr};
    const char *ItemLabQa{nullptr};
    const char *ItemLabDisplayQa{nullptr};
    const char *PlayerWindowQa{nullptr};
    const char *InventoryIconsQa{nullptr};
    const char *ItemsInventoryQa{nullptr};
    const char *ItemsCarryVisualQa{nullptr};
    const char *OwnershipCatalogVisualQa{nullptr};
    const char *PlayerAppearanceUiQa{nullptr};
    bool AnyEnabled{false};
  };
  static const NativeItemsQaEnv qaEnv = []()
  {
    NativeItemsQaEnv e;
    e.ItemWorldVisualQa = std::getenv("CUBA_ITEM_WORLD_VISUAL_QA");
    e.ItemPerfQa = std::getenv("CUBA_ITEM_PERF_QA");
    e.ItemPerfScene = std::getenv("CUBA_ITEM_PERF_SCENE");
    e.ItemPresentationQa = std::getenv("CUBA_ITEM_PRESENTATION_QA");
    e.ItemFieldConsumerQa = std::getenv("CUBA_ITEM_FIELD_CONSUMER_QA");
    e.ItemLabPreviewGpuQa = std::getenv("CUBA_ITEM_LAB_PREVIEW_GPU_QA");
    e.ItemLabQa = std::getenv("CUBA_ITEM_LAB_QA");
    e.ItemLabDisplayQa = std::getenv("CUBA_ITEM_LAB_DISPLAY_QA");
    e.PlayerWindowQa = std::getenv("CUBA_PLAYER_WINDOW_QA");
    e.InventoryIconsQa = std::getenv("CUBA_INVENTORY_ICONS_QA");
    e.ItemsInventoryQa = std::getenv("CUBA_ITEMS_INVENTORY_QA");
    e.ItemsCarryVisualQa = std::getenv("CUBA_ITEMS_CARRY_VISUAL_QA");
    e.OwnershipCatalogVisualQa = std::getenv("CUBA_OWNERSHIP_CATALOG_VISUAL_QA");
    e.PlayerAppearanceUiQa = std::getenv("CUBA_PLAYER_APPEARANCE_UI_QA");
    e.AnyEnabled =
        e.ItemWorldVisualQa != nullptr || e.ItemPerfQa != nullptr ||
        e.ItemPresentationQa != nullptr ||
        (e.ItemFieldConsumerQa != nullptr && *e.ItemFieldConsumerQa) ||
        (e.ItemLabPreviewGpuQa != nullptr && *e.ItemLabPreviewGpuQa) ||
        e.ItemLabQa != nullptr ||
        (e.PlayerWindowQa != nullptr && *e.PlayerWindowQa) ||
        e.ItemsInventoryQa != nullptr || e.ItemsCarryVisualQa != nullptr ||
        e.OwnershipCatalogVisualQa != nullptr ||
        e.PlayerAppearanceUiQa != nullptr;
    return e;
  }();
  if (!qaEnv.AnyEnabled)
    return;

  if (World && World->GetControlledCreature())
    if (const char *path = qaEnv.ItemWorldVisualQa)
    {
      if (!ItemWorldVisualQa)
      {
        std::ifstream input(std::filesystem::path(path).parent_path() /
                            "request.json");
        nlohmann::json request;
        input >> request;
        ItemWorldVisualQa = std::make_unique<UItemWorldVisualQa>(*World, path);
        glfwSetWindowSize(Window, request.at("width"), request.at("height"));
        ItemWorldVisualQa->RecordFramebufferProfile("resize-request");
        ApplyLiveUiScale(request.at("scale").get<float>());
        Ui.ShowPerformance = false;
        if (Geometry)
          Geometry->SetShowPerformance(false);
        MinimalOverlayForBench = false;
      }
      ItemWorldVisualQa->Update(*World);
    }

  if (World && World->GetControlledCreature() && IconSource)
    if (const char *path = qaEnv.ItemPerfQa)
    {
      if (!ItemPerformanceQa)
      {
        const char *scene = qaEnv.ItemPerfScene;
        ItemPerformanceQa = std::make_unique<UItemPerformanceQa>(
            *World, path, scene ? scene : "drops");
        glfwSetWindowSize(Window, 1920, 1080);
        Ui.UiScaleUser = 1.f;
        MinimalOverlayForBench =
            !ItemPerformanceQa->IsCatalog() && !ItemPerformanceQa->IsFp();
      }
      ItemPerformanceQa->Update(*World);
      if (ItemPerformanceQa->NeedsCatalog())
      {
        UItemDefinitionStorage::NotifyVisualAssetsChanged();
        ClearItemSurfaceAssets();
        ItemGltfTextureCache::Instance().Clear();
        IconSource->ClearItemIconCache();
        ItemPerformanceQa->BeginCatalog();
        for (const auto &id : ItemPerformanceQa->GetIds())
          IconSource->GetItemIconTexture(id);
        OpenPlayerWindow(4);
        if (auto *palette = Overlays.Palette())
          palette->OpenWithMainTab(4);
      }
      if (ItemPerformanceQa->CatalogActive())
      {
        IconSource->WarmupItemIcons(2);
        bool ready = true;
        for (const auto &id : ItemPerformanceQa->GetIds())
          ready = IconSource->GetItemIconTexture(id) != 0 && ready;
        ItemPerformanceQa->SetCatalogReady(ready &&
                                           !IconSource->PendingItemIcons());
      }
    }
  static bool itemPresentationDone = false;
  if (!itemPresentationDone && World && World->GetControlledCreature() &&
      CreaturePreviewRenderer)
    if (const char *path = qaEnv.ItemPresentationQa)
    {
      itemPresentationDone = true;
      nlohmann::json before, after;
      World->GetControlledCreature()->GetInventory().SerializeToJson(before);
      RunItemPresentationQa(path, Core->GetItemDefinitionStorage(),
                            *CreaturePreviewRenderer, ShaderManager,
                            FpViewmodel.GetRenderer());
      World->GetControlledCreature()->GetInventory().SerializeToJson(after);
      std::ifstream input(path);
      nlohmann::json report;
      input >> report;
      input.close();
      report["inventory_unchanged"] = before == after;
      report["passed"] = report.value("passed", false) && before == after;
      std::ofstream output(path);
      output << report.dump(2) << '\n';
    }
  static bool itemFieldQaDone = false;
  if (!itemFieldQaDone && State == AppState::InGame && World &&
      World->GetControlledCreature() && CreaturePreviewRenderer)
    if (const char *path = qaEnv.ItemFieldConsumerQa; path && *path)
    {
      itemFieldQaDone = true;
      RunItemFieldConsumerQa(
          path, *World, Core->GetItemDefinitionStorage(),
          *CreaturePreviewRenderer, ShaderManager, FpViewmodel.GetRenderer(),
          [&] {
            return FpViewmodel.ComputeFpItemLight(
                *World, *World->GetControlledCreature());
          });
    }
  static bool itemLabQaDone = false;
  static bool itemLabPreviewGpuQaDone = false;
  if (!itemLabPreviewGpuQaDone && State == AppState::InGame && World &&
      World->GetControlledCreature())
    if (const char *path = qaEnv.ItemLabPreviewGpuQa; path && *path)
    {
      itemLabPreviewGpuQaDone = true;
      RunItemLabPreviewGpuQa(*this, path, FpViewmodel.GetRenderer(),
                             Core->GetItemDefinitionStorage().get());
    }
  if (!itemLabQaDone && World && World->GetControlledCreature())
    if (const char *path = qaEnv.ItemLabQa)
    {
      if (const char *display = qaEnv.ItemLabDisplayQa)
      {
        static bool configured = false;
        static std::chrono::steady_clock::time_point ready;
        if (!configured)
        {
          std::ifstream input(display);
          nlohmann::json request;
          input >> request;
          glfwSetWindowSize(Window, request.at("width"), request.at("height"));
          ApplyLiveUiScale(request.at("scale").get<float>());
          ready =
              std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
          configured = true;
          return;
        }
        if (std::chrono::steady_clock::now() < ready)
          return;
      }
      itemLabQaDone = true;
      RunItemLabQa(path);
    }
  static bool playerWindowQaDone = false;
  if (!playerWindowQaDone && Overlays.PlayerWindow() && World &&
      World->GetControlledCreature())
    if (const char *path = qaEnv.PlayerWindowQa; path && *path)
    {
      playerWindowQaDone = true;
      RunPlayerWindowQa(path);
      if (const char *iconsPath = qaEnv.InventoryIconsQa;
          iconsPath && *iconsPath)
        RunInventoryIconsQa(iconsPath);
      EnterInGameInputState();
    }
  static bool itemsQaDone = false;
  if (!itemsQaDone && World && World->GetControlledCreature())
    if (const char *path = qaEnv.ItemsInventoryQa)
    {
      itemsQaDone = true;
      RunItemsInventoryQa(*World, path);
      RunOwnershipQa(*World, *GameSession,
                     std::string(path) + ".ownership.json");
      GameSession->SyncToWorldGameMode(World->GetGameMode());
      if (auto *sheet = Overlays.CharacterSheet())
      {
        sheet->RunInventoryQa(std::string(path) + ".ui.json");
        RunOwnershipUiQa(std::string(path) + ".ownership-ui.json");
        RunPlayerWindowQa(std::string(path) + ".player-window.json");
        RunInventoryIconsQa(std::string(path) + ".icons.json");
        Overlays.SetOpen(OverlayId::CharacterSheet, true);
        sheet->SetSection(0);
        sheet->SetVisible(true);
        SyncCursorVisibility();
      }
    }
  if (itemsQaDone && World && qaEnv.ItemsCarryVisualQa)
  {
    static float visualTime = 0;
    visualTime += float(dt);
    Overlays.SetOpen(OverlayId::CharacterSheet, false);
    if (auto *sheet = Overlays.CharacterSheet())
      sheet->SetVisible(false);
    MinimalOverlayForBench = false;
    TickItemsCarryVisualQa(*World, visualTime);
  }
  else if (itemsQaDone && Overlays.CharacterSheet() &&
           !qaEnv.OwnershipCatalogVisualQa && qaEnv.ItemsInventoryQa)
  {
    static float qaTime = 0;
    qaTime += float(dt);
    Overlays.CharacterSheet()->SetSection(std::min(3, int(qaTime / 6.f)));
  }
  if (itemsQaDone && World && qaEnv.OwnershipCatalogVisualQa)
  {
    static float clock = 0;
    static int last = -1;
    clock += float(dt);
    const int phase = std::min(5, int(clock / 6.f));
    if (phase != last)
    {
      if (last < 0)
      {
        GameSession->SyncToWorldGameMode(WorldGameMode::Creative);
        auto &inv = World->GetControlledCreature()->GetInventory();
        for (const char *id :
             {"iron_pickaxe", "bucket", "apple", "iron_ingot", "wood_sword"})
        {
          InventoryEntryRef e;
          e.empty = false;
          e.kind = InventoryEntryKind::Item;
          e.Id = id;
          e.count = 1;
          inv.Insert(e);
        }
        InventoryEntryRef ref;
        ref.empty = false;
        ref.kind = InventoryEntryKind::Block;
        ref.Id = "stone";
        ref.count = 1;
        ref.form = InventoryEntryForm::CatalogReference;
        inv.AssignToHotbar(3, 9, ref);
      }
      if (phase < 2)
      {
        OpenPlayerWindow(4);
        if (auto *palette = Overlays.Palette())
          palette->OpenWithMainTab(phase == 0 ? 0 : 4);
      }
      else
        OpenPlayerWindow(phase - 2);
      last = phase;
    }
  }
  static bool appearanceUiQaDone = false;
  if (!appearanceUiQaDone && Overlays.CharacterSheet() && World &&
      World->GetControlledCreature())
  {
    if (const char *path = qaEnv.PlayerAppearanceUiQa)
    {
      appearanceUiQaDone = true;
      Overlays.SetOpen(OverlayId::CharacterSheet, true);
      Overlays.CharacterSheet()->RunAppearanceQa(path);
      SyncCursorVisibility();
    }
  }
}

void UApplication::RecordItemPerformanceFrame(double wallMs, double swapMs)
{
  if (ItemPerformanceQa && World && Geometry)
  {
    ItemPerformanceQa->Record(*World, Geometry->GetCreatureRenderStats(),
                              LastFramebufferWidth, LastFramebufferHeight,
                              wallMs, swapMs);
    if (ItemPerformanceQa->IsDone())
      RequestQuit();
  }
}

} // namespace cutum
