#include "App/LegacyConfigAdapter.h"
#include "App/Settings/AppSettingsSnapshot.h"
#include "App/Settings/UiSettings.h"
#include "Content/IUContentCatalog.h"
#include "Game/GameSession.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Interfaces/IUAnvilViewModel.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUChestViewModel.h"
#include "Gui/Interfaces/IUConsoleSession.h"
#include "Gui/Interfaces/IUCraftingViewModel.h"
#include "Gui/Interfaces/IUDeathActions.h"
#include "Gui/Interfaces/IUGuiGameActions.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUGuiMenuHost.h"
#include "Gui/Interfaces/IUGuiRenderer.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Interfaces/IUNpcInteractionViewModel.h"
#include "Gui/Interfaces/IUPaletteSession.h"
#include "Gui/Interfaces/IUPlayerWindowSession.h"
#include "Gui/Interfaces/IUWorldGenPaletteViewModel.h"
#include "Gui/Screens/AnvilScreen.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/ChestScreen.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/CraftingScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/DeathScreen.h"
#include "Gui/Screens/HudOverlayExtras.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/LoadWorldScreen.h"
#include "Gui/Screens/MainMenuScreen.h"
#include "Gui/Screens/NewWorldScreen.h"
#include "Gui/Screens/NpcInteractionScreen.h"
#include "Gui/Screens/PlayerWindowScreen.h"
#include "Gui/Screens/SettingsScreen.h"
#include "Gui/Screens/WorldGenPaletteScreen.h"
#include "Gui/Screens/WorldProgressScreen.h"
#include "Gui/Screens/WorldResourcePacksScreen.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckList.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiDialogFrame.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/HudVitalsWidget.h"
#include "Items/ItemDefinition.h"
#include "ResourcePacks/ResourcePackResolver.h"
#include "Test/TestSupport.h"

#include <array>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace
{

using namespace cutum;

class UMockGuiRenderer final : public IUGuiRenderer
{
public:
  int BeginFrameCount{0};
  int EndFrameCount{0};
  int FilledRectCount{0};
  int BorderRectCount{0};
  int TexturedRectCount{0};
  int ClipPushCount{0};
  int ClipPopCount{0};
  std::vector<std::string> DrawnTexts;
  int WindowWidth{1280};
  int WindowHeight{720};
  float TextScale{1.f};

  void ResetCounters()
  {
    BeginFrameCount = 0;
    EndFrameCount = 0;
    FilledRectCount = 0;
    BorderRectCount = 0;
    TexturedRectCount = 0;
    ClipPushCount = 0;
    ClipPopCount = 0;
    DrawnTexts.clear();
  }

  void BeginFrame(int windowWidth, int windowHeight) override
  {
    WindowWidth = windowWidth;
    WindowHeight = windowHeight;
    ++BeginFrameCount;
  }
  void EndFrame() override { ++EndFrameCount; }

  void DrawFilledRect(const GuiRect &, const glm::vec4 &) override
  {
    ++FilledRectCount;
  }
  void DrawBorderRect(const GuiRect &, const glm::vec4 &, int) override
  {
    ++BorderRectCount;
  }
  void DrawTexturedRect(const GuiRect &, GLuint, const glm::vec4 &) override
  {
    ++TexturedRectCount;
  }
  void DrawText(const std::string &text, int, int, const glm::vec3 &) override
  {
    if (!text.empty())
      DrawnTexts.push_back(text);
  }
  void DrawTextCenteredInRect(const GuiRect &, const std::string &text,
                              const glm::vec3 &) override
  {
    if (!text.empty())
      DrawnTexts.push_back(text);
  }
  int MeasureTextWidth(const std::string &text) const override
  {
    return static_cast<int>(text.size()) * 8;
  }
  int MeasureTextHeight(const std::string &) const override { return 16; }

  void PushClipRect(const GuiRect &) override { ++ClipPushCount; }
  void PopClipRect() override { ++ClipPopCount; }

  int GetWindowWidth() const override { return WindowWidth; }
  int GetWindowHeight() const override { return WindowHeight; }
  void SetTextScale(float scale) override { TextScale = scale; }
  float GetTextScale() const override { return TextScale; }

  bool ContainsDrawnText(const std::string &needle) const
  {
    for (const auto &line : DrawnTexts)
    {
      if (line.find(needle) != std::string::npos)
        return true;
    }
    return false;
  }
};

class UFakeIconSource final : public IUGuiIconSource
{
public:
  GLuint GetBlockIconTexture(const std::string &) override { return 11; }
  GLuint GetBlockIconTextureIfCached(const std::string &) const override
  {
    return 11;
  }
  void QueueBlockIcon(const std::string &) override {}
  void WarmupBlockIcons(size_t) override {}
  size_t PendingBlockIcons() const override { return 0; }
  GLuint GetObjectIconTexture(const std::string &) override { return 12; }
  GLuint GetObjectIconTextureIfCached(const std::string &) const override
  {
    return 12;
  }
  GLuint GetItemIconTexture(const std::string &) override { return 13; }
  void WarmupItemIcons(size_t) override {}
  size_t PendingItemIcons() const override { return 0; }
  GLuint GetCreatureIconTexture(const std::string &) override { return 14; }
  GLuint GetSkinIconTexture(const std::string &) override { return 15; }
};

class UFakeDeathActions final : public IUDeathActions
{
public:
  int RespawnCount{0};
  int SpectateCount{0};
  int MenuCount{0};

  void RespawnPlayerFromDeathScreen() override { ++RespawnCount; }
  void SpectateFromDeathScreen() override { ++SpectateCount; }
  void ScheduleReturnFromDeathScreen() override { ++MenuCount; }
};

class UFakeAnvilViewModel final : public IUAnvilViewModel
{
public:
  bool WorldActive{true};
  InventoryEntryRef ActiveEntry;
  ItemDefinition Def;
  int RepairCalls{0};
  std::string RepairResult{"Repaired"};

  UFakeAnvilViewModel()
  {
    ActiveEntry.empty = false;
    ActiveEntry.kind = InventoryEntryKind::Item;
    ActiveEntry.Id = "iron_pickaxe";
    ActiveEntry.wear = 0.6f;
    ActiveEntry.instanceId = 77;
    Def.Id = "iron_pickaxe";
    Def.DisplayName = "Iron Pickaxe";
    Def.Repair.Materials = {"iron_ingot"};
    Def.Repair.Amount = 0.35f;
  }

  bool HasActiveWorld() const override { return WorldActive; }
  AnvilActiveItemSnapshot QueryActiveItem() const override
  {
    AnvilActiveItemSnapshot out;
    if (!WorldActive)
    {
      out.Display = AnvilActiveItemSnapshot::State::NoWorld;
      return out;
    }
    out.Display = AnvilActiveItemSnapshot::State::Item;
    out.Entry = &ActiveEntry;
    out.Definition = &Def;
    out.DefinitionsToken = &Def;
    out.DefinitionsRevision = 1;
    return out;
  }
  AnvilRepairTarget CaptureRepairTarget() const override
  {
    AnvilRepairTarget t;
    t.Actor = 1;
    t.Instance = ActiveEntry.instanceId;
    t.Row = 0;
    t.Slot = 0;
    t.Valid = WorldActive;
    return t;
  }
  std::string ExecuteRepair(const AnvilRepairTarget &) override
  {
    ++RepairCalls;
    ActiveEntry.wear = 0.25f;
    return RepairResult;
  }
};

class UFakeCraftingViewModel final : public IUCraftingViewModel
{
public:
  bool WorldActive{true};
  bool ActorPresent{true};
  bool AllowCraft{true};
  int TryCraftCalls{0};

  bool HasActiveWorld() const override { return WorldActive; }
  bool HasControlledActor() const override { return ActorPresent; }
  uint64_t GetControlledActorId() const override { return 42; }
  bool IsControlledActorCreative() const override { return true; }
  bool IsItemId(const std::string &) const override { return true; }
  bool CanCraftBatch(const URecipeRegistry &, const RecipeDefinition &, int,
                     std::string *reasonOut) const override
  {
    if (!AllowCraft && reasonOut)
      *reasonOut = "Missing ingredients";
    return AllowCraft;
  }
  bool TryCraftBatch(const URecipeRegistry &, const RecipeDefinition &, int,
                     std::string *reasonOut) override
  {
    ++TryCraftCalls;
    if (!AllowCraft && reasonOut)
      *reasonOut = "Missing ingredients";
    return AllowCraft;
  }
};

class UFakeConsoleSession final : public IUConsoleSession
{
public:
  std::vector<std::string> Log;
  UConsoleCommandHistory History;
  std::vector<std::string> ExecutedLines;

  CommandResult Execute(const std::vector<std::string> &) override
  {
    return {true, "ok"};
  }
  void AddChatLine(const std::string &line) override { Log.push_back(line); }
  const std::vector<std::string> &GetChatLog() const override { return Log; }
  UConsoleCommandHistory &GetCommandHistory() override { return History; }
  const UConsoleCommandHistory &GetCommandHistory() const override
  {
    return History;
  }
  CommandResult ExecuteCommandLine(const std::string &line) override
  {
    ExecutedLines.push_back(line);
    return {true, "ran:" + line};
  }
};

class UFakeHudViewModel final : public IUHudViewModel
{
public:
  size_t Bars{2};
  size_t SelectedSlot{0};
  size_t Signature{123};
  WorldGameMode Mode{WorldGameMode::Survival};
  bool Submerged{true};
  float Armor{8.f};
  bool WellFed{true};
  bool WithEffect{true};
  std::string WorldName{"TestWorld"};

  size_t GetBarCount() const override { return Bars; }
  size_t GetInventorySignature() const override { return Signature; }
  std::array<HotbarSlotView, 10> GetBarSlots(size_t barIndex) const override
  {
    std::array<HotbarSlotView, 10> slots{};
    if (barIndex == 0)
    {
      slots[0].Id = "stone";
      slots[0].label = "Stone";
      slots[0].selected = SelectedSlot == 0;
      slots[0].CountLabel = "16";
      slots[1].Id = "oak_log";
      slots[1].label = "Oak Log";
      slots[1].selected = SelectedSlot == 1;
      slots[1].CountLabel = "8";
    }
    return slots;
  }
  size_t GetSelectedSlot(size_t) const override { return SelectedSlot; }
  void SelectSlot(size_t, size_t slotIndex) override
  {
    SelectedSlot = slotIndex;
  }
  bool AssignSlot(size_t, size_t, const InventoryEntryRef &) override
  {
    return true;
  }
  void BeginPendingAssignment(const InventoryEntryRef &) override {}
  bool HasPendingAssignment() const override { return false; }
  bool ApplyPendingAssignment(size_t, size_t) override { return false; }
  void ClearPendingAssignment() override {}
  size_t GetActiveHotbarRow() const override { return 0; }
  WorldGameMode GetWorldGameMode() const override { return Mode; }
  InventoryEntryRef GetHotbarEntryRef(size_t, size_t) const override
  {
    return {};
  }
  void BeginDragFromSlot(const SlotAddress &, const InventoryEntryRef &) override
  {
  }
  std::optional<CreatureVitals> GetControlledVitals() const override
  {
    CreatureVitals v;
    v.health = 80.f;
    v.maxHealth = 100.f;
    v.satiety = 70.f;
    v.maxSatiety = 100.f;
    v.thirst = 60.f;
    v.maxThirst = 100.f;
    v.fatigue = 50.f;
    v.maxFatigue = 100.f;
    v.breath = 40.f;
    v.maxBreath = 100.f;
    v.armor = Armor;
    return v;
  }
  bool IsControlledHeadSubmerged() const override { return Submerged; }
  HudVitalsStatusSnapshot QueryHudVitalsStatus() const override
  {
    HudVitalsStatusSnapshot out;
    out.WellFedRegen = WellFed;
    std::snprintf(out.PlayerName.data(), out.PlayerName.size(), "Hero");
    if (WithEffect)
    {
      out.EffectCount = 1;
      std::snprintf(out.Effects[0].Id.data(), out.Effects[0].Id.size(), "bleed");
      out.Effects[0].RemainingSec = 6.f;
      out.Effects[0].Stacks = 2;
      out.Effects[0].Harmful = true;
    }
    return out;
  }
  HudDebugSnapshot QueryHudDebugInfo() const override
  {
    HudDebugSnapshot snap;
    snap.HasWorld = true;
    // Construct a long non-SSO temporary to guard against dangling views.
    snap.WorldName =
        std::string("worlds/") + WorldName + "_56732052d3f5423b9d9298470f3ae17c";
    snap.HasCamera = true;
    snap.CoordX = 12;
    snap.CoordY = 64;
    snap.CoordZ = -8;
    return snap;
  }
  HudCarryPrompt QueryHudCarryPrompt() const override
  {
    HudCarryPrompt prompt;
    prompt.Feedback = "Carry test hint";
    return prompt;
  }
  const ItemDefinition *GetHudItemDefinition(const std::string &) const override
  {
    return nullptr;
  }
};

class UFakeWorldGenViewModel final : public IUWorldGenPaletteViewModel
{
public:
  WorldGenSets Sets{BuildDefaultWorldGenSets()};
  int SaveCount{0};

  bool HasWorld() const override { return true; }
  const WorldGenSets &GetWorldGenSets() const override { return Sets; }
  WorldGenSets &GetWorldGenSetsMutable() override { return Sets; }
  void SetWorldGenSets(WorldGenSets sets) override { Sets = std::move(sets); }
  void SaveWorldGenSetsToDisk() override { ++SaveCount; }
};

class UFakeCatalog final : public IUContentCatalog
{
public:
  std::vector<std::string> GetTypeIds(ContentKind) const override
  {
    return {"default"};
  }
  std::string GetTypeDisplayName(const std::string &) const override
  {
    return "Default";
  }
  std::vector<CatalogEntry> GetEntries(ContentKind,
                                       const std::string &) const override
  {
    return {{"oak_tree", "Oak Tree"}, {"stone", "Stone"}};
  }
};

void TestDeathScreenWithMockRenderer(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  expect(ctx.InitializeWithExternalRenderer(&renderer),
         "UGuiContext initializes with mock IUGuiRenderer");

  UFakeDeathActions actions;
  UDeathScreen screen(actions);
  screen.OnAttach(ctx);
  screen.Build(ctx);
  screen.OnViewportChanged(1280, 720);
  screen.SetCause("Fell from cliff");
  screen.SetVisible(true);

  ctx.RenderOverlay(*screen.GetRoot(), 1280, 720, false);
  expect(renderer.BeginFrameCount == 1 && renderer.EndFrameCount == 1 &&
             renderer.ClipPushCount == renderer.ClipPopCount,
         "DeathScreen renders balanced frame and clip stack");
  expect(renderer.ContainsDrawnText("You Died") &&
             renderer.ContainsDrawnText("Fell from cliff"),
         "DeathScreen draws title and cause via mock renderer");

  const auto &children = screen.GetRoot()->GetChildren();
  expect(children.size() == 5, "DeathScreen builds 5 child widgets");
  static_cast<UGuiButton &>(*children[2]).Activate();
  static_cast<UGuiButton &>(*children[3]).Activate();
  screen.SetHardcore(true);
  static_cast<UGuiButton &>(*children[4]).Activate();
  expect(actions.RespawnCount == 1 && actions.SpectateCount == 1 &&
             actions.MenuCount == 1,
         "DeathScreen invokes IUDeathActions callbacks without UApplication");
}

void TestAnvilScreenWithMockRenderer(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);

  UFakeAnvilViewModel vm;
  UFakeIconSource icons;
  UAnvilScreen screen(&vm, &icons);
  screen.OnAttach(ctx);
  screen.Build(ctx);
  screen.OnViewportChanged(1280, 720);
  screen.SetVisible(true);

  ctx.RenderOverlay(*screen.GetRoot(), 1280, 720, false);
  expect(renderer.ContainsDrawnText("Anvil") &&
             renderer.ContainsDrawnText("Iron Pickaxe") &&
             renderer.ContainsDrawnText("Durability: 40%") &&
             renderer.ContainsDrawnText("After repair: 75%"),
         "AnvilScreen displays active item name and durability from "
         "IUAnvilViewModel");
  expect(renderer.TexturedRectCount >= 1,
         "AnvilScreen renders item icon texture via mock renderer");

  auto &repairBtn =
      static_cast<UGuiButton &>(*screen.GetRoot()->GetChildren()[4]);
  repairBtn.Activate();
  expect(vm.RepairCalls == 1, "AnvilScreen triggers repair on IUAnvilViewModel");
  const auto storage = screen.InspectOwnedStorage(ctx, &vm, &icons);
  expect(storage.widgets == 6,
         "AnvilScreen storage inspection validates decoupled view-model");
}

void TestCraftingScreenWithMockRenderer(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);

  UFakeCraftingViewModel vm;
  UFakeIconSource icons;
  UCraftingScreen screen(&vm, &icons);
  screen.OnAttach(ctx);
  screen.Build(ctx);
  screen.OnViewportChanged(1280, 720);
  screen.SetVisible(true);
  screen.Update(0.016);

  ctx.RenderOverlay(*screen.GetRoot(), 1280, 720, false);
  expect(renderer.ContainsDrawnText("Crafting") && renderer.FilledRectCount > 0,
         "CraftingScreen renders via mock IUGuiRenderer without UWorld");
}

void TestConsoleScreenWithMockRenderer(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);

  UFakeConsoleSession session;
  UConsoleScreen screen(&session);
  screen.OnAttach(ctx);
  screen.Build(ctx);
  screen.OnViewportChanged(1280, 720);
  screen.SetVisible(true);

  auto &input = static_cast<UGuiTextInput &>(*screen.GetRoot()->GetChildren()[1]);
  input.SetText("/help");
  screen.SubmitCommand();
  screen.Update(0.016);
  ctx.RenderOverlay(*screen.GetRoot(), 1280, 720, false);

  expect(session.ExecutedLines.size() == 1 && session.ExecutedLines[0] == "/help",
         "ConsoleScreen executes slash commands through IUConsoleSession");
  expect(session.Log.size() == 2 && session.Log[1] == "ran:/help",
         "ConsoleScreen appends command output to IUConsoleSession log");
  expect(renderer.ContainsDrawnText("ran:/help"),
         "ConsoleScreen draws borrowed session log via mock renderer");

  const std::string russianMsg =
      "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "
      "\xD0\xBC\xD0\xB8\xD1\x80"; // Привет мир
  input.SetText(russianMsg);
  screen.SubmitCommand();
  expect(session.ExecutedLines.size() == 1,
         "Plain chat message does not invoke command execution");
  expect(session.Log.size() == 3 &&
             session.Log.back() == "<Player> " + russianMsg,
         "Plain UTF-8 message appends as player chat");

  // F1 help overlay & bottom hint render cleanly via mock renderer.
  renderer.ResetCounters();
  UiSettings ui;
  HudOverlayExtras::RenderBottomF1Hint(ctx, 1280, 720, 0);
  expect(renderer.ContainsDrawnText("Press F1 for help"),
         "Bottom F1 hint renders English prompt");
  renderer.ResetCounters();
  HudOverlayExtras::RenderControlsHelpOverlay(ctx, &ui, true, 1280, 720);
  expect(renderer.ContainsDrawnText("Controls") &&
             renderer.ContainsDrawnText("Press F1 or Esc to close"),
         "Controls help overlay renders header and dismiss hint");
}

void TestHudAndWorldGenScreensWithMockRenderer(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);

  UFakeHudViewModel hudVm;
  UFakeIconSource icons;
  UInGameHudScreen hud(&hudVm, &ctx.GetTheme(), &icons);
  hud.OnAttach(ctx);
  hud.Build(ctx);
  hud.OnViewportChanged(1280, 720);
  hud.Update(0.016);
  hud.SyncSlotIcons();
  ctx.RenderOverlay(*hud.GetRoot(), 1280, 720, false);

  expect(renderer.ContainsDrawnText("TestWorld") &&
             renderer.ContainsDrawnText("X 12  Y 64  Z -8") &&
             renderer.ContainsDrawnText("Carry test hint") &&
             renderer.ContainsDrawnText("Breath"),
         "InGameHudScreen renders world info, coords, breath, and carry hint "
         "from IUHudViewModel");

  renderer.ResetCounters();
  UFakeWorldGenViewModel wgVm;
  UFakeCatalog catalog;
  UWorldGenPaletteScreen wg(&wgVm, &catalog, &icons, nullptr);
  wg.OnAttach(ctx);
  wg.Build(ctx);
  wg.OnViewportChanged(1280, 720);
  wg.SetVisible(true);
  wg.Update(0.016);
  ctx.RenderOverlay(*wg.GetRoot(), 1280, 720, false);
  expect(renderer.ContainsDrawnText("Objects") &&
             renderer.ContainsDrawnText("Terrain") &&
             renderer.ContainsDrawnText("Ores"),
         "WorldGenPaletteScreen renders tabs via mock IUGuiRenderer without "
         "UWorld");
}

void TestDeathScreenScalingAndLocalization(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);
  UFakeDeathActions actions;
  UDeathScreen screen(actions);
  screen.OnAttach(ctx);
  screen.Build(ctx);

  for (float scale : {0.75f, 1.0f, 1.5f, 2.0f})
  {
    ctx.ApplyUiScale(scale);
    screen.OnMetricsChanged(ctx.GetMetrics());
    screen.OnViewportChanged(1280, 720);
    screen.SetHardcore(false);
    screen.SetCauseWithCoords("Fell from a high place", 15, 72, -33);
    screen.SetVisible(true);

    const GuiRect panel = screen.GetRoot()->GetBounds();
    const auto &kids = screen.GetRoot()->GetChildren();
    const GuiRect title = kids[0]->GetBounds();
    const GuiRect cause = kids[1]->GetBounds();
    const GuiRect respawn = kids[2]->GetBounds();
    const GuiRect spectate = kids[3]->GetBounds();
    expect(panel.X >= 0 && panel.Y >= 0 && panel.X + panel.W <= 1280 &&
               panel.Y + panel.H <= 720,
           "DeathScreen panel stays inside viewport at all scales");
    expect(title.Y + title.H <= cause.Y && cause.Y + cause.H <= respawn.Y &&
               respawn.Y + respawn.H <= spectate.Y &&
               spectate.Y + spectate.H <= panel.Y + panel.H,
           "DeathScreen children do not overlap or clip at any UI scale");
  }

  ctx.ApplyUiScale(1.0f);
  ctx.SetLanguage(UiLanguage::Russian);
  screen.Build(ctx);
  screen.OnViewportChanged(1280, 720);
  screen.SetCauseWithCoords("Drowned", 4, 58, 19);
  screen.SetVisible(true);
  renderer.ResetCounters();
  ctx.RenderOverlay(*screen.GetRoot(), 1280, 720, false);
  expect(renderer.ContainsDrawnText(u8"Вы погибли") &&
             renderer.ContainsDrawnText(u8"Утопление") &&
             renderer.ContainsDrawnText(u8"Место смерти"),
         "DeathScreen renders Russian title, cause, and death coordinates");
}

void TestSurvivalHudLayoutsStylesAndBanner(cutum::test::Expectations &expect)
{
  // Settings string conversion round-trip + fallback defaults.
  for (HudVitalsLayout layout :
       {HudVitalsLayout::BottomCenter, HudVitalsLayout::TopLeft,
        HudVitalsLayout::BottomDock})
  {
    expect(HudVitalsLayoutFromString(HudVitalsLayoutToString(layout)) == layout,
           "HudVitalsLayout string conversion round-trips");
  }
  for (HudVitalsStyle style :
       {HudVitalsStyle::Bars, HudVitalsStyle::Segments,
        HudVitalsStyle::UnitFrame, HudVitalsStyle::Numeric})
  {
    expect(HudVitalsStyleFromString(HudVitalsStyleToString(style)) == style,
           "HudVitalsStyle string conversion round-trips");
  }
  expect(HudVitalsLayoutFromString("unknown") == HudVitalsLayout::BottomCenter &&
             HudVitalsStyleFromString("unknown") == HudVitalsStyle::Segments,
         "Unknown HUD settings fall back to bottom segmented defaults");
  const UiSettings defaultUi;
  expect(defaultUi.VitalsLayout == HudVitalsLayout::BottomCenter &&
             defaultUi.VitalsStyle == HudVitalsStyle::Segments,
         "UiSettings defaults to BottomCenter + Segments");

  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);
  UFakeHudViewModel hudVm;
  hudVm.Bars = 4;
  UFakeIconSource icons;
  UInGameHudScreen hud(&hudVm, &ctx.GetTheme(), &icons);
  hud.OnAttach(ctx);
  hud.Build(ctx);
  hud.OnViewportChanged(1600, 900);

  for (HudVitalsLayout layout :
       {HudVitalsLayout::BottomCenter, HudVitalsLayout::TopLeft,
        HudVitalsLayout::BottomDock})
  {
    for (HudVitalsStyle style :
         {HudVitalsStyle::Bars, HudVitalsStyle::Segments,
          HudVitalsStyle::UnitFrame, HudVitalsStyle::Numeric})
    {
      hud.SetHudSettings(layout, style, true);
      hud.Update(0.016);
      hud.SyncSlotIcons();
      renderer.ResetCounters();
      ctx.RenderOverlay(*hud.GetRoot(), 1600, 900, false);

      const UHudVitalsWidget *vitals = hud.GetVitalsWidgetForTest();
      expect(vitals && vitals->IsVisible(),
             "Survival vitals widget is visible across all layouts and styles");
      expect(renderer.ClipPushCount == renderer.ClipPopCount &&
                 renderer.FilledRectCount > 0,
             "HUD vitals render cleanly with balanced clip stack");
      const GuiRect hotbar = hud.GetHotbarRectForTest();
      const GuiRect cluster = vitals->GetClusterRect();
      expect(!cluster.Intersects(hotbar),
             "Vitals cluster never overlaps the primary hotbar");
      if (vitals->GetEffectiveLayout() == HudVitalsLayout::BottomDock)
      {
        expect(!vitals->GetRightWingRect().Intersects(hotbar),
               "BottomDock right wing never overlaps the primary hotbar");
      }
      const GuiRect carry = hud.GetCarryHintBoundsForTest();
      expect(carry.Y + carry.H <= hotbar.Y,
             "Carry hint stays strictly above primary hotbar");
      if (vitals->GetEffectiveLayout() == HudVitalsLayout::BottomCenter)
      {
        expect(carry.Y + carry.H <= cluster.Y,
               "Carry hint stays strictly above BottomCenter vitals");
      }
      const GuiRect coords = hud.GetCoordsBoundsForTest();
      const int secCols = 3;
      const int secLeft =
          1600 - ctx.GetTheme().HotbarSecondaryMarginRight -
          secCols * ctx.GetTheme().HotbarSlotSize -
          (secCols - 1) * ctx.GetTheme().HotbarSlotGap;
      expect(coords.X + coords.W <= secLeft,
             "Coordinates badge clears all secondary hotbar columns");
    }
  }

  // Narrow viewport falls back cleanly from BottomDock to BottomCenter.
  hud.SetHudSettings(HudVitalsLayout::BottomDock, HudVitalsStyle::Numeric, true);
  hud.OnViewportChanged(800, 600);
  hud.Update(0.016);
  expect(hud.GetVitalsWidgetForTest()->GetEffectiveLayout() ==
             HudVitalsLayout::BottomCenter,
         "BottomDock falls back to BottomCenter when viewport is narrow");

  // Transient active-slot banner fades out in FPS mode (InteractivePointer=false).
  hud.SetInteractivePointer(false);
  hud.SetPointerPosition(-1, -1);
  hudVm.SelectedSlot = 1;
  hudVm.Signature = 456;
  hud.Update(0.016);
  const auto &tip =
      static_cast<const UGuiLabel &>(*hud.GetRoot()->GetChildren()[40]);
  expect(tip.IsVisible() && tip.GetText() == "Oak Log",
         "Switching active slot shows transient single-line item banner");
  hud.Update(2.5);
  expect(!tip.IsVisible(),
         "Transient active-slot banner hides automatically after timeout");

  // ShowWorldMeta=false hides world name and version badges; Russian HUD labels work.
  ctx.SetLanguage(UiLanguage::Russian);
  hud.SetHudSettings(HudVitalsLayout::BottomCenter, HudVitalsStyle::Bars, false);
  hud.Update(0.016);
  renderer.ResetCounters();
  ctx.RenderOverlay(*hud.GetRoot(), 800, 600, false);
  expect(!renderer.ContainsDrawnText("TestWorld") &&
             renderer.ContainsDrawnText(u8"ОЗ") &&
             renderer.ContainsDrawnText(u8"Еда") &&
             renderer.ContainsDrawnText(u8"Вода") &&
             renderer.ContainsDrawnText(u8"Воздух") &&
             renderer.ContainsDrawnText(u8"Кровотечение"),
         "Russian HUD vitals render localized labels and respect ShowWorldMeta=false");

  renderer.ResetCounters();
  HudOverlayExtras::RenderBottomF1Hint(ctx, 1280, 720, 0);
  expect(renderer.ContainsDrawnText(u8"Нажмите F1 для справки"),
         "Bottom F1 hint renders localized Russian prompt");
}

void TestHudConfigPersistenceAndScreensUx(cutum::test::Expectations &expect)
{
  // LegacyConfigAdapter JSON round-trip for new HUD fields.
  UiSettings saved;
  saved.VitalsLayout = HudVitalsLayout::BottomDock;
  saved.VitalsStyle = HudVitalsStyle::Numeric;
  saved.ShowF1Hint = false;
  saved.ShowHudWorldMeta = false;
  nlohmann::json uiJson = nlohmann::json::object();
  WriteLegacyUiSettings(uiJson, saved);
  UiSettings loaded;
  ReadLegacyUiSettings(uiJson, loaded);
  expect(loaded.VitalsLayout == HudVitalsLayout::BottomDock &&
             loaded.VitalsStyle == HudVitalsStyle::Numeric &&
             !loaded.ShowF1Hint && !loaded.ShowHudWorldMeta,
         "UiSettings HUD fields round-trip through LegacyConfigAdapter JSON");

  // Backward compatibility: older config missing new keys keeps recommended defaults.
  UiSettings legacyLoaded;
  ReadLegacyUiSettings(nlohmann::json::object(), legacyLoaded);
  expect(legacyLoaded.VitalsLayout == HudVitalsLayout::BottomCenter &&
             legacyLoaded.VitalsStyle == HudVitalsStyle::Segments &&
             legacyLoaded.ShowF1Hint && legacyLoaded.ShowHudWorldMeta,
         "Missing HUD keys in legacy config keep bottom segmented defaults");

  // CraftingScreen: CraftableOnly checkbox, batch cycle, and Russian localization.
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);
  ctx.SetLanguage(UiLanguage::Russian);
  ctx.ApplyUiScale(1.25f);

  UFakeCraftingViewModel craftVm;
  craftVm.AllowCraft = false;
  UFakeIconSource icons;
  UCraftingScreen crafting(&craftVm, &icons);
  crafting.OnAttach(ctx);
  crafting.Build(ctx);
  crafting.OnViewportChanged(1280, 720);
  crafting.SetVisible(true);
  crafting.Update(0.016);
  renderer.ResetCounters();
  ctx.RenderOverlay(*crafting.GetRoot(), 1280, 720, false);
  expect(renderer.ContainsDrawnText(u8"Крафт") &&
             renderer.ContainsDrawnText(u8"Только доступные") &&
             renderer.ContainsDrawnText(u8"Партия: 1"),
         "CraftingScreen renders Russian title, filter checkbox, and batch button");

  // CreativePaletteScreen: cross-group search filtering & non-overlapping header controls.
  class UMultiGroupCatalog final : public IUContentCatalog
  {
  public:
    std::vector<std::string> GetTypeIds(ContentKind) const override
    {
      return {"stone_group", "wood_group"};
    }
    std::string GetTypeDisplayName(const std::string &id) const override
    {
      return id == "stone_group" ? "Stone" : "Wood";
    }
    std::vector<CatalogEntry> GetEntries(ContentKind,
                                         const std::string &type) const override
    {
      if (type == "stone_group")
        return {{"cobblestone", "Cobblestone"}, {"granite", "Granite"}};
      return {{"oak_plank", "Oak Plank"}, {"birch_log", "Birch Log"}};
    }
  } multiCatalog;

  class UMultiGroupSession final : public UGameSession
  {
  public:
    explicit UMultiGroupSession(const UMultiGroupCatalog &cat)
        : UGameSession(nullptr, nullptr), Cat(cat)
    {
    }
    const UMultiGroupCatalog &Cat;
    std::vector<InventoryEntryView> GetEntries(ContentKind kind,
                                               const std::string &typeId,
                                               InventoryMode) const override
    {
      std::vector<InventoryEntryView> out;
      for (const auto &entry : Cat.GetEntries(kind, typeId))
      {
        InventoryEntryView view;
        view.ref.empty = false;
        view.ref.kind = InventoryEntryKind::Block;
        view.ref.Id = entry.Id;
        view.label = entry.displayName;
        out.push_back(std::move(view));
      }
      return out;
    }
    bool HasEntries(ContentKind kind, const std::string &typeId,
                    InventoryMode) const override
    {
      return !Cat.GetEntries(kind, typeId).empty();
    }
  } multiSession(multiCatalog);

  UCreativePaletteScreen palette(&multiCatalog, &multiSession, &icons, nullptr);
  palette.OnAttach(ctx);
  palette.Build(ctx);
  palette.OnViewportChanged(1280, 720);
  palette.SetVisible(true);
  palette.Update(0.016);
  expect(palette.GetGridEntryCount() == 2,
         "CreativePaletteScreen shows active subtype entries when search is empty");

  palette.SetSearchQuery("birch");
  palette.Update(0.016);
  expect(palette.GetGridEntryCount() == 1,
         "CreativePaletteScreen search finds matching entry across all subtype groups");

  renderer.ResetCounters();
  ctx.RenderOverlay(*palette.GetRoot(), 1280, 720, false);
  expect(renderer.ContainsDrawnText(u8"Блоки") &&
             renderer.ContainsDrawnText(u8"Предметы"),
         "CreativePaletteScreen renders Russian main tabs");
}

class UFakeMenuHost final : public IUGuiMenuHost
{
public:
  AppSettingsSnapshot Snapshot{};
  ProceduralSettings ProcTemplate{};
  WorldViewSettings ViewSettings{};
  ThrowSettings Throw{};
  std::vector<std::string> Worlds{"World_Alpha", "World_Beta"};
  std::vector<InstalledPackInfo> Packs;
  ResourcePackSelection Selection;

  UFakeMenuHost()
  {
    InstalledPackInfo primary;
    primary.Id = "pack_core";
    primary.DisplayName = "Core Pack";
    primary.Resolution = 16;
    primary.Priority = 10;
    primary.Role = WorldgenRole::Primary;
    InstalledPackInfo extra;
    extra.Id = "pack_extra";
    extra.DisplayName = "Extra Pack";
    extra.Resolution = 16;
    extra.Priority = 20;
    extra.Role = WorldgenRole::Secondary;
    Packs = {primary, extra};
    Selection.Primary = {"pack_core"};
    Selection.WorldgenOwner = "pack_core";
    Snapshot.DefaultResourcePacks = Selection;
  }

  void ReturnToMainMenu() override {}
  void SaveIfNeededAndProceed(std::function<void()> proceed) override
  {
    if (proceed)
      proceed();
  }
  AppSettingsSnapshot LoadAppSettingsSnapshot() const override { return Snapshot; }
  ProceduralSettings LoadProceduralTemplate() const override { return ProcTemplate; }
  void SaveAppAndTemplateSettings(const AppSettingsSnapshot &app,
                                  const ProceduralSettings &proc) override
  {
    Snapshot = app;
    ProcTemplate = proc;
  }
  void CreateNewWorld(const NewWorldRequest &) override {}
  void LoadSelectedWorld(const std::string &) override {}
  void RefreshWorldList() override {}
  const std::vector<std::string> &GetWorldNames() const override { return Worlds; }
  std::vector<InstalledPackInfo> ListInstalledResourcePacks() const override
  {
    return Packs;
  }
  std::vector<std::string> GetDefaultEnabledResourcePacks() const override
  {
    return Selection.Primary;
  }
  ResourcePackSelection GetDefaultResourcePackSelection() const override
  {
    return Selection;
  }
  std::vector<std::string>
  PeekWorldResourcePacks(const std::string &) const override
  {
    return Selection.Primary;
  }
  ResourcePackSelection
  GetCurrentWorldResourcePackSelection() const override
  {
    return Selection;
  }
  bool ApplyResourcePacksToCurrentWorld(
      const ResourcePackSelection &sel) override
  {
    Selection = sel;
    return true;
  }
  WorldViewSettings GetCurrentWorldViewSettings() const override
  {
    return ViewSettings;
  }
  bool ApplyViewSettingsToCurrentWorld(const WorldViewSettings &view) override
  {
    ViewSettings = view;
    return true;
  }
  bool ApplyWorldSettings(const ResourcePackSelection &sel,
                          const WorldViewSettings &view) override
  {
    Selection = sel;
    ViewSettings = view;
    return true;
  }
  ThrowSettings GetCurrentThrowSettings() const override { return Throw; }
  bool ApplyThrowSettings(const ThrowSettings &t) override
  {
    Throw = t;
    return true;
  }
  void ApplyLiveUiScale(float) override {}
  void ApplyLiveAudioSettings(const AudioSettings &) override {}
};

class UFakeGameActions final : public IUGuiGameActions
{
public:
  bool Paused{true};
  void LoadLastWorld() override {}
  void ResumeGame() override {}
  void OpenLoadWorld() override {}
  void OpenNewWorld() override {}
  void QuitApplication() override {}
  void OpenSettings() override {}
  void OpenWorldSettings() override {}
  bool HasPausedSession() const override { return Paused; }
};

class UFakeCharacterStats final : public IUCharacterStatsViewModel
{
public:
  WorldGameMode Mode{WorldGameMode::Creative};
  CharacterStatsSnapshot GetCharacterStatsSnapshot() const override
  {
    CharacterStatsSnapshot s;
    s.valid = true;
    s.displayName = "Hero";
    s.typeId = "human";
    s.gameMode = Mode;
    s.difficulty = WorldDifficulty::Normal;
    s.recoveryCount = 2;
    return s;
  }
  WorldGameMode GetWorldGameMode() const override { return Mode; }
  WorldDifficulty GetWorldDifficulty() const override
  {
    return WorldDifficulty::Normal;
  }
};

class UFakePlayerSession final : public IUPlayerWindowSession
{
public:
  WorldGameMode Mode{WorldGameMode::Creative};
  size_t GetActiveHotbarRow() const override { return 0; }
  std::array<HotbarSlotView, 10> GetBarSlots(size_t) const override { return {}; }
  void SelectSlot(size_t, size_t) override {}
  bool ApplyPendingAssignment(size_t, size_t) override { return false; }
  InventoryEntryRef GetHotbarEntryRef(size_t, size_t) const override { return {}; }
  void BeginDragFromSlot(const SlotAddress &, const InventoryEntryRef &) override {}
  void OpenPlayerWindow(int) override {}
  std::string_view GetControlledDisplayName() const override { return "Hero"; }
  WorldGameMode GetWorldGameMode() const override { return Mode; }
};

bool RectIntersectsStrict(const GuiRect &a, const GuiRect &b)
{
  if (a.W <= 0 || a.H <= 0 || b.W <= 0 || b.H <= 0)
    return false;
  return a.X < b.X + b.W && a.X + a.W > b.X &&
         a.Y < b.Y + b.H && a.Y + a.H > b.Y;
}

bool ValidateWidgetTreeLayout(const UGuiWidget *node, const GuiTheme &theme,
                              std::string &errorOut)
{
  if (!node || !node->IsVisible())
    return true;

  if (const auto *input = dynamic_cast<const UGuiTextInput *>(node))
  {
    const GuiRect b = input->GetBounds();
    const GuiRect clip = b.Inset(theme.Padding);
    if (b.W <= 0 || b.H <= 0 || clip.H < theme.FontSizeBody)
    {
      errorOut = "UGuiTextInput vertical clip height (" +
                 std::to_string(clip.H) + ") smaller than FontSizeBody (" +
                 std::to_string(theme.FontSizeBody) + ")";
      return false;
    }
  }
  if (const auto *list = dynamic_cast<const UGuiScrollableListBase *>(node))
  {
    const int minRowH = theme.FontSizeBody + std::max(8, theme.Padding);
    if (list->GetRowHeight() < minRowH)
    {
      errorOut = "List RowHeight (" + std::to_string(list->GetRowHeight()) +
                 ") smaller than minimum (" + std::to_string(minRowH) + ")";
      return false;
    }
  }

  std::vector<const UGuiWidget *> children;
  if (const auto *scroll = dynamic_cast<const UGuiScrollView *>(node))
  {
    if (!ValidateWidgetTreeLayout(&scroll->Content(), theme, errorOut))
      return false;
  }
  for (const auto &c : node->GetChildren())
  {
    if (c && c->IsVisible())
    {
      children.push_back(c.get());
    }
  }
  for (size_t i = 0; i < children.size(); ++i)
  {
    const UGuiWidget *a = children[i];
    for (size_t j = i + 1; j < children.size(); ++j)
    {
      const UGuiWidget *b = children[j];
      if (a->GetZOrder() != b->GetZOrder())
        continue;
      if (RectIntersectsStrict(a->GetBounds(), b->GetBounds()))
      {
        const GuiRect ra = a->GetBounds();
        const GuiRect rb = b->GetBounds();
        errorOut = "Sibling overlap: [" + std::to_string(ra.X) + "," +
                   std::to_string(ra.Y) + " " + std::to_string(ra.W) + "x" +
                   std::to_string(ra.H) + "] vs [" + std::to_string(rb.X) + "," +
                   std::to_string(rb.Y) + " " + std::to_string(rb.W) + "x" +
                   std::to_string(rb.H) + "]";
        return false;
      }
    }
    if (!ValidateWidgetTreeLayout(a, theme, errorOut))
      return false;
  }
  return true;
}

template <typename Fn>
void VisitWidgets(UGuiWidget *node, const Fn &fn)
{
  if (!node)
    return;
  fn(node);
  if (auto *scroll = dynamic_cast<UGuiScrollView *>(node))
    VisitWidgets(&scroll->Content(), fn);
  for (const auto &c : node->GetChildren())
    VisitWidgets(c.get(), fn);
}

void TestWorldSettingsAndGlobalUiLayoutAudit(cutum::test::Expectations &expect)
{
  auto checkLayout = [&](const UGuiWidget *root, const GuiTheme &theme,
                         const std::string &label)
  {
    std::string err;
    const bool ok = ValidateWidgetTreeLayout(root, theme, err);
    const std::string msg =
        ok ? label : (label + " [" + err + "]");
    expect(ok, msg.c_str());
  };

  // 1) World settings ("UWorldResourcePacksScreen"): Tab 0 & Tab 1 across
  //    Perspective/Isometric, ThrowPreset Free/Custom, EN/RU, scales 0.75..2.0.
  for (UiLanguage lang : {UiLanguage::English, UiLanguage::Russian})
  {
    for (float scale : {0.75f, 1.0f, 1.25f, 1.5f, 2.0f})
    {
      for (const auto &[vw, vh] :
           std::array<std::pair<int, int>, 2>{{{800, 600}, {1280, 720}}})
      {
        for (bool iso : {false, true})
        {
          for (ThrowPreset throwPreset : {ThrowPreset::Free, ThrowPreset::Custom})
          {
            UMockGuiRenderer renderer;
            renderer.WindowWidth = vw;
            renderer.WindowHeight = vh;
            UGuiContext ctx;
            ctx.InitializeWithExternalRenderer(&renderer);
            ctx.SetLanguage(lang);
            ctx.ApplyUiScale(scale);

            UFakeMenuHost host;
            host.ViewSettings.Projection =
                iso ? WorldProjectionMode::OrthographicIsometric
                    : WorldProjectionMode::Perspective;
            host.Throw.preset = throwPreset;

            UWorldResourcePacksScreen screen(&host, [] {});
            screen.OnAttach(ctx);
            screen.Build(ctx);
            screen.OnViewportChanged(vw, vh);
            screen.Update(0.016);

            const std::string tag =
                "WorldResourcePacksScreen(" + std::to_string(vw) + "x" +
                std::to_string(vh) + " @" + std::to_string(scale) + ")";
            checkLayout(screen.GetRoot(), ctx.GetTheme(),
                        tag + " Tab 0 has no overlap or clipped input");

            // Switch to Tab 1 (Resource packs) and verify no overlap either.
            UGuiDialogFrame *frame = nullptr;
            VisitWidgets(screen.GetRoot(),
                         [&](UGuiWidget *w)
                         {
                           if (auto *f = dynamic_cast<UGuiDialogFrame *>(w))
                             frame = f;
                         });
            expect(frame != nullptr, "WorldResourcePacksScreen exposes DialogFrame");
            if (frame)
            {
              frame->SetActivePage(1);
              screen.Update(0.016);
              checkLayout(screen.GetRoot(), ctx.GetTheme(),
                          tag + " Tab 1 has no overlap");
            }
          }
        }
      }
    }
  }

  // 2) SettingsScreen: all 5 tabs across scales + verify NO "WoW"/"Doom"/"Heretic"
  //    tags in any HUD preset label (EN & RU) + default preset is Segments (Bottom).
  for (UiLanguage lang : {UiLanguage::English, UiLanguage::Russian})
  {
    UMockGuiRenderer renderer;
    UGuiContext ctx;
    ctx.InitializeWithExternalRenderer(&renderer);
    ctx.SetLanguage(lang);
    ctx.ApplyUiScale(1.25f);

    UFakeMenuHost host;
    USettingsScreen settings(&host);
    settings.OnAttach(ctx);
    settings.Build(ctx);
    settings.OnViewportChanged(1280, 720);
    settings.Update(0.016);

    UGuiDialogFrame *frame = nullptr;
    UGuiButton *presetBtn = nullptr;
    const std::string expectedDefault =
        lang == UiLanguage::Russian ? u8"Сегменты (внизу)" : "Segments (Bottom)";
    VisitWidgets(settings.GetRoot(),
                 [&](UGuiWidget *w)
                 {
                   if (auto *f = dynamic_cast<UGuiDialogFrame *>(w))
                     frame = f;
                   if (auto *b = dynamic_cast<UGuiButton *>(w))
                   {
                     if (b->GetLabel() == expectedDefault)
                       presetBtn = b;
                   }
                 });
    expect(presetBtn != nullptr,
           "SettingsScreen defaults HUD preset to Segments (Bottom)");
    if (presetBtn)
    {
      for (int step = 0; step < 6; ++step)
      {
        const std::string &lbl = presetBtn->GetLabel();
        const std::string msg =
            "HUD preset labels contain no game-name tags: " + lbl;
        expect(lbl.find("WoW") == std::string::npos &&
                   lbl.find("Doom") == std::string::npos &&
                   lbl.find("Heretic") == std::string::npos,
               msg.c_str());
        presetBtn->Activate();
      }
    }

    if (frame)
    {
      for (float scale : {0.75f, 1.0f, 1.5f, 2.0f})
      {
        ctx.ApplyUiScale(scale);
        settings.OnMetricsChanged(ctx.GetMetrics());
        settings.OnViewportChanged(1280, 720);
        for (int tab = 0; tab < 5; ++tab)
        {
          frame->SetActivePage(tab);
          settings.Update(0.016);
          checkLayout(settings.GetRoot(), ctx.GetTheme(),
                      "SettingsScreen tab " + std::to_string(tab) +
                          " @" + std::to_string(scale));
        }
      }
    }
  }

  // 3) Global layout audit across every remaining screen at scales 0.75..2.0
  //    and viewports 800x600 & 1280x720.
  for (float scale : {0.75f, 1.0f, 1.5f, 2.0f})
  {
    for (const auto &[vw, vh] :
         std::array<std::pair<int, int>, 2>{{{800, 600}, {1280, 720}}})
    {
      UMockGuiRenderer renderer;
      renderer.WindowWidth = vw;
      renderer.WindowHeight = vh;
      UGuiContext ctx;
      ctx.InitializeWithExternalRenderer(&renderer);
      ctx.SetLanguage(UiLanguage::Russian);
      ctx.ApplyUiScale(scale);
      const std::string suffix = " (" + std::to_string(vw) + "x" +
                                 std::to_string(vh) + " @" +
                                 std::to_string(scale) + ")";

      // NewWorldScreen
      {
        UFakeMenuHost host;
        UNewWorldScreen nw(&host);
        nw.OnAttach(ctx);
        nw.Build(ctx);
        nw.OnViewportChanged(vw, vh);
        UGuiDialogFrame *frame = nullptr;
        VisitWidgets(nw.GetRoot(),
                     [&](UGuiWidget *w)
                     {
                       if (auto *f = dynamic_cast<UGuiDialogFrame *>(w))
                         frame = f;
                     });
        if (frame)
        {
          for (int tab = 0; tab < 3; ++tab)
          {
            frame->SetActivePage(tab);
            nw.Update(0.016);
            checkLayout(nw.GetRoot(), ctx.GetTheme(),
                        "NewWorldScreen tab " + std::to_string(tab) + suffix);
          }
        }
      }

      // LoadWorldScreen
      {
        UFakeMenuHost host;
        ULoadWorldScreen lw(&host);
        lw.OnAttach(ctx);
        lw.Build(ctx);
        lw.OnViewportChanged(vw, vh);
        checkLayout(lw.GetRoot(), ctx.GetTheme(), "LoadWorldScreen" + suffix);
      }

      // MainMenuScreen (paused 6-button layout)
      {
        UFakeGameActions actions;
        actions.Paused = true;
        UMainMenuScreen menu(&actions);
        menu.OnAttach(ctx);
        menu.Build(ctx);
        menu.OnViewportChanged(vw, vh);
        checkLayout(menu.GetRoot(), ctx.GetTheme(), "MainMenuScreen" + suffix);
      }

      // ConsoleScreen
      {
        UFakeConsoleSession consoleSession;
        UConsoleScreen console(&consoleSession);
        console.OnAttach(ctx);
        console.Build(ctx);
        console.OnViewportChanged(vw, vh);
        console.SetVisible(true);
        checkLayout(console.GetRoot(), ctx.GetTheme(), "ConsoleScreen" + suffix);
      }

      // CharacterSheetScreen (standalone)
      {
        UFakeCharacterStats stats;
        UFakeIconSource icons;
        UCharacterSheetScreen sheet(&stats, nullptr, &icons);
        sheet.OnAttach(ctx);
        sheet.Build(ctx);
        sheet.OnViewportChanged(vw, vh);
        sheet.SetVisible(true);
        for (int sec : {0, 1, 2, 3})
        {
          sheet.SetSection(sec);
          checkLayout(sheet.GetRoot(), ctx.GetTheme(),
                      "CharacterSheetScreen section " + std::to_string(sec) +
                          suffix);
        }
      }

      // PlayerWindowScreen hosting CharacterSheetScreen & CreativePaletteScreen
      {
        UFakeCharacterStats stats;
        UFakePlayerSession playerSession;
        UFakeIconSource icons;
        UFakeCatalog catalog;
        UGameSession gameSession(nullptr, nullptr);

        UCharacterSheetScreen sheet(&stats, nullptr, &icons);
        sheet.OnAttach(ctx);
        sheet.Build(ctx);

        UCreativePaletteScreen palette(&catalog, &gameSession, &icons, nullptr);
        palette.OnAttach(ctx);
        palette.Build(ctx);

        UPlayerWindowScreen pw(&playerSession, &sheet, &palette, &icons);
        pw.OnAttach(ctx);
        pw.Build(ctx);
        pw.OnViewportChanged(vw, vh);
        for (int sec : {0, 1, 2, 3, 4})
        {
          pw.SelectSection(sec);
          pw.Update(0.016);
          checkLayout(pw.GetRoot(), ctx.GetTheme(),
                      "PlayerWindowScreen chrome section " + std::to_string(sec) +
                          suffix);
          if (sec == 4)
            checkLayout(palette.GetRoot(), ctx.GetTheme(),
                        "PlayerWindowScreen hosted palette" + suffix);
          else
            checkLayout(sheet.GetRoot(), ctx.GetTheme(),
                        "PlayerWindowScreen hosted sheet section " +
                            std::to_string(sec) + suffix);
        }
      }

      // Standalone CreativePaletteScreen & WorldGenPaletteScreen
      {
        UFakeIconSource icons;
        UFakeCatalog catalog;
        UGameSession gameSession(nullptr, nullptr);
        UCreativePaletteScreen palette(&catalog, &gameSession, &icons, nullptr);
        palette.OnAttach(ctx);
        palette.Build(ctx);
        palette.OnViewportChanged(vw, vh);
        palette.SetVisible(true);
        palette.Update(0.016);
        checkLayout(palette.GetRoot(), ctx.GetTheme(),
                    "CreativePaletteScreen standalone" + suffix);

        UFakeWorldGenViewModel wgVm;
        UWorldGenPaletteScreen wg(&wgVm, &catalog, &icons, nullptr);
        wg.OnAttach(ctx);
        wg.Build(ctx);
        wg.OnViewportChanged(vw, vh);
        wg.SetVisible(true);
        wg.Update(0.016);
        checkLayout(wg.GetRoot(), ctx.GetTheme(),
                    "WorldGenPaletteScreen" + suffix);
      }

      // CraftingScreen & AnvilScreen
      {
        UFakeCraftingViewModel craftVm;
        UFakeIconSource icons;
        UCraftingScreen crafting(&craftVm, &icons);
        crafting.OnAttach(ctx);
        crafting.Build(ctx);
        crafting.OnViewportChanged(vw, vh);
        crafting.SetVisible(true);
        crafting.Update(0.016);
        checkLayout(crafting.GetRoot(), ctx.GetTheme(), "CraftingScreen" + suffix);

        UFakeAnvilViewModel anvilVm;
        UAnvilScreen anvil(&anvilVm, &icons);
        anvil.OnAttach(ctx);
        anvil.Build(ctx);
        anvil.OnViewportChanged(vw, vh);
        anvil.SetVisible(true);
        anvil.Update(0.016);
        checkLayout(anvil.GetRoot(), ctx.GetTheme(), "AnvilScreen" + suffix);
      }

      // DeathScreen & WorldProgressScreen
      {
        UFakeDeathActions deathActions;
        UDeathScreen death(deathActions);
        death.OnAttach(ctx);
        death.Build(ctx);
        death.OnViewportChanged(vw, vh);
        death.SetCause("Long cause description for layout audit");
        death.SetVisible(true);
        checkLayout(death.GetRoot(), ctx.GetTheme(), "DeathScreen" + suffix);

        UWorldProgressScreen progress;
        progress.OnAttach(ctx);
        progress.Build(ctx);
        progress.OnViewportChanged(vw, vh);
        ProgressSnapshot snap;
        snap.kind = WorldOperationKind::Load;
        snap.phaseId = "load_world";
        snap.message = "Loading world";
        snap.active = false;
        snap.succeeded = false;
        snap.errorMessage = "Disk read error during world load";
        progress.SetFailureActions([] {}, [] {}, [] {}, [] {});
        progress.ApplySnapshot(snap);
        checkLayout(progress.GetRoot(), ctx.GetTheme(),
                    "WorldProgressScreen failed" + suffix);
      }
    }
  }
}

} // namespace

class UFakeChestViewModel final : public IUChestViewModel
{
public:
  bool Active{true};
  std::vector<ChestSlotView> Slots;
  int TakeSlotCalls{0};
  size_t LastTakenSlot{999};
  int DepositCalls{0};
  int TakeAllCalls{0};
  int CloseCalls{0};

  UFakeChestViewModel()
  {
    for (size_t i = 0; i < 8; ++i)
    {
      Slots.push_back({i, "item_" + std::to_string(i),
                       "ChestItem" + std::to_string(i), static_cast<int>(i + 1)});
    }
  }

  bool HasActiveChest() const override { return Active; }
  ChestScreenSnapshot QuerySnapshot() const override
  {
    ChestScreenSnapshot snap;
    snap.Valid = Active;
    snap.ChestPos = {10, 65, 20};
    snap.HeldItemName = "Bread";
    snap.CanDepositHeld = true;
    snap.NonEmptySlots = Slots;
    return snap;
  }
  std::string TakeSlot(size_t slotIndex, int) override
  {
    ++TakeSlotCalls;
    LastTakenSlot = slotIndex;
    return "Took item";
  }
  std::string DepositHeldItem() override
  {
    ++DepositCalls;
    return "Deposited Bread";
  }
  std::string TakeAll() override
  {
    ++TakeAllCalls;
    Slots.clear();
    return "Took all";
  }
  void RequestClose() override { ++CloseCalls; }
};

class UFakeNpcInteractionViewModel final : public IUNpcInteractionViewModel
{
public:
  bool Active{true};
  bool CombatAssist{true};
  int BuyCalls{0};
  size_t LastBuyIndex{999};
  int SellCalls{0};
  int RepairCalls{0};
  int GiftCalls{0};
  int RecruitCalls{0};
  int OrderCalls{0};
  int CombatToggleCalls{0};
  int CloseCalls{0};

  bool HasActiveTarget() const override { return Active; }
  NpcInteractionSnapshot QuerySnapshot() const override
  {
    NpcInteractionSnapshot snap;
    snap.Valid = Active;
    snap.NpcId = 55;
    snap.DisplayName = "Bram";
    snap.RoleId = "blacksmith";
    snap.FactionName = "Villagers";
    snap.Reputation = 20;
    snap.GreetingAndRumor = "Welcome to the forge!";
    snap.PlayerCoins = 30;
    snap.CanTrade = true;
    snap.CanRepair = true;
    snap.RepairCostCoins = 4;
    snap.IsPlayerCompanion = true;
    snap.CanRecruit = false;
    snap.CurrentOrder = CompanionOrder::Follow;
    snap.CombatAssist = CombatAssist;
    for (size_t i = 0; i < 6; ++i)
    {
      snap.Offers.push_back({i, "goods_" + std::to_string(i),
                             "Goods" + std::to_string(i), 5, 2, 10, 3});
    }
    return snap;
  }
  std::string BuyOffer(size_t offerIndex, int) override
  {
    ++BuyCalls;
    LastBuyIndex = offerIndex;
    return "Bought";
  }
  std::string SellOffer(size_t, int) override
  {
    ++SellCalls;
    return "Sold";
  }
  std::string RepairActiveItem() override
  {
    ++RepairCalls;
    return "Repaired";
  }
  std::string GiveHeldGift() override
  {
    ++GiftCalls;
    return "Gifted";
  }
  std::string RecruitCompanion() override
  {
    ++RecruitCalls;
    return "Recruited";
  }
  std::string SetCompanionOrder(CompanionOrder) override
  {
    ++OrderCalls;
    return "Order set";
  }
  std::string ToggleCombatAssist() override
  {
    ++CombatToggleCalls;
    CombatAssist = !CombatAssist;
    return CombatAssist ? "Assist ON" : "Assist OFF";
  }
  void RequestClose() override { ++CloseCalls; }
};

UGuiButton *FindButtonByLabel(UGuiWidget *root, const std::string &needle)
{
  if (!root)
    return nullptr;
  if (auto *btn = dynamic_cast<UGuiButton *>(root))
  {
    if (btn->IsVisible() && btn->GetLabel().find(needle) != std::string::npos)
      return btn;
  }
  for (const auto &child : root->GetChildren())
  {
    if (auto *found = FindButtonByLabel(child.get(), needle))
      return found;
  }
  return nullptr;
}

void TestChestAndNpcInteractionScreens(cutum::test::Expectations &expect)
{
  UMockGuiRenderer renderer;
  UGuiContext ctx;
  ctx.InitializeWithExternalRenderer(&renderer);

  // 1. UChestScreen pagination, Take, Deposit, Take All, Close & auto-close.
  {
    UFakeChestViewModel vm;
    UChestScreen chest(&vm);
    chest.OnAttach(ctx);
    chest.Build(ctx);
    chest.OnViewportChanged(1280, 720);
    chest.SetVisible(true);
    renderer.ResetCounters();
    ctx.RenderOverlay(*chest.GetRoot(), 1280, 720, false);
    expect(renderer.BeginFrameCount == 1 && renderer.EndFrameCount == 1 &&
               renderer.ContainsDrawnText("ChestItem0") &&
               !renderer.ContainsDrawnText("ChestItem6"),
           "ChestScreen page 1 shows first 6 slots");

    UGuiButton *nextBtn = FindButtonByLabel(chest.GetRoot(), "Next");
    expect(nextBtn != nullptr, "ChestScreen exposes Next page button");
    if (nextBtn)
      nextBtn->Activate();
    renderer.ResetCounters();
    ctx.RenderOverlay(*chest.GetRoot(), 1280, 720, false);
    expect(renderer.ContainsDrawnText("ChestItem6") &&
               renderer.ContainsDrawnText("ChestItem7"),
           "ChestScreen page 2 shows remaining slots 7..8");

    if (auto *takeBtn = FindButtonByLabel(chest.GetRoot(), "Take"))
      takeBtn->Activate();
    if (auto *depBtn = FindButtonByLabel(chest.GetRoot(), "Deposit"))
      depBtn->Activate();
    if (auto *allBtn = FindButtonByLabel(chest.GetRoot(), "Take All"))
      allBtn->Activate();
    if (auto *closeBtn = FindButtonByLabel(chest.GetRoot(), "Close"))
      closeBtn->Activate();
    expect(vm.TakeSlotCalls == 1 && vm.LastTakenSlot == 6 &&
               vm.DepositCalls == 1 && vm.TakeAllCalls == 1 &&
               vm.CloseCalls == 1,
           "ChestScreen routes page-offset Take, Deposit, Take All and Close");

    vm.Active = false;
    chest.Update(0.5);
    expect(vm.CloseCalls == 2,
           "ChestScreen auto-closes when active chest becomes invalid");
  }

  // 2. UNpcInteractionScreen offer pagination (>4 offers), Repair, CombatAssist.
  {
    UFakeNpcInteractionViewModel vm;
    UNpcInteractionScreen npc(&vm);
    npc.OnAttach(ctx);
    npc.Build(ctx);
    npc.OnViewportChanged(1280, 720);
    npc.SetVisible(true);
    renderer.ResetCounters();
    ctx.RenderOverlay(*npc.GetRoot(), 1280, 720, false);
    expect(renderer.ContainsDrawnText("Goods0") &&
               !renderer.ContainsDrawnText("Goods4"),
           "NpcInteractionScreen page 1 shows first 4 offers");

    UGuiButton *nextBtn = FindButtonByLabel(npc.GetRoot(), "Next");
    expect(nextBtn != nullptr, "NpcInteractionScreen exposes Next offer page button");
    if (nextBtn)
      nextBtn->Activate();
    renderer.ResetCounters();
    ctx.RenderOverlay(*npc.GetRoot(), 1280, 720, false);
    expect(renderer.ContainsDrawnText("Goods4") &&
               renderer.ContainsDrawnText("Goods5"),
           "NpcInteractionScreen page 2 shows offers 5..6");

    if (auto *buyBtn = FindButtonByLabel(npc.GetRoot(), "Buy"))
      buyBtn->Activate();
    if (auto *sellBtn = FindButtonByLabel(npc.GetRoot(), "Sell"))
      sellBtn->Activate();
    if (auto *repBtn = FindButtonByLabel(npc.GetRoot(), "Repair"))
      repBtn->Activate();
    if (auto *giftBtn = FindButtonByLabel(npc.GetRoot(), "Gift"))
      giftBtn->Activate();
    if (auto *combatBtn = FindButtonByLabel(npc.GetRoot(), "Combat"))
      combatBtn->Activate();
    if (auto *followBtn = FindButtonByLabel(npc.GetRoot(), "Follow"))
      followBtn->Activate();
    if (auto *closeBtn = FindButtonByLabel(npc.GetRoot(), "Close"))
      closeBtn->Activate();
    expect(vm.BuyCalls == 1 && vm.LastBuyIndex == 4 && vm.SellCalls == 1 &&
               vm.RepairCalls == 1 && vm.GiftCalls == 1 &&
               vm.CombatToggleCalls == 1 && vm.OrderCalls == 1 &&
               vm.CloseCalls == 1,
           "NpcInteractionScreen routes paged Buy/Sell, Repair, Gift, CombatAssist, Order and Close");

    vm.Active = false;
    npc.Update(0.5);
    expect(vm.CloseCalls == 2,
           "NpcInteractionScreen auto-closes when target becomes invalid");
  }
}

int main()
{
  cutum::test::Expectations expect;
  TestDeathScreenWithMockRenderer(expect);
  TestAnvilScreenWithMockRenderer(expect);
  TestCraftingScreenWithMockRenderer(expect);
  TestConsoleScreenWithMockRenderer(expect);
  TestHudAndWorldGenScreensWithMockRenderer(expect);
  TestDeathScreenScalingAndLocalization(expect);
  TestSurvivalHudLayoutsStylesAndBanner(expect);
  TestHudConfigPersistenceAndScreensUx(expect);
  TestWorldSettingsAndGlobalUiLayoutAudit(expect);
  TestChestAndNpcInteractionScreens(expect);
  return expect.failures == 0 ? 0 : 1;
}
