#include "App/Settings/UiSettings.h"
#include "Content/IUContentCatalog.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Interfaces/IUAnvilViewModel.h"
#include "Gui/Interfaces/IUConsoleSession.h"
#include "Gui/Interfaces/IUCraftingViewModel.h"
#include "Gui/Interfaces/IUDeathActions.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Interfaces/IUGuiRenderer.h"
#include "Gui/Interfaces/IUHudViewModel.h"
#include "Gui/Interfaces/IUWorldGenPaletteViewModel.h"
#include "Gui/Screens/AnvilScreen.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/CraftingScreen.h"
#include "Gui/Screens/DeathScreen.h"
#include "Gui/Screens/HudOverlayExtras.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/WorldGenPaletteScreen.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Items/ItemDefinition.h"
#include "Test/TestSupport.h"

#include <array>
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
  WorldGameMode Mode{WorldGameMode::Survival};
  bool Submerged{true};
  std::string WorldName{"TestWorld"};

  size_t GetBarCount() const override { return Bars; }
  size_t GetInventorySignature() const override { return 123; }
  std::array<HotbarSlotView, 10> GetBarSlots(size_t barIndex) const override
  {
    std::array<HotbarSlotView, 10> slots{};
    if (barIndex == 0)
    {
      slots[0].Id = "stone";
      slots[0].label = "Stone";
      slots[0].selected = SelectedSlot == 0;
      slots[0].CountLabel = "16";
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
    return v;
  }
  bool IsControlledHeadSubmerged() const override { return Submerged; }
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
             renderer.ContainsDrawnText("iron_pickaxe"),
         "AnvilScreen displays active item from IUAnvilViewModel");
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
  HudOverlayExtras::RenderControlsHelpOverlay(ctx, &ui, nullptr, 1280, 720);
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

} // namespace

int main()
{
  cutum::test::Expectations expect;
  TestDeathScreenWithMockRenderer(expect);
  TestAnvilScreenWithMockRenderer(expect);
  TestCraftingScreenWithMockRenderer(expect);
  TestConsoleScreenWithMockRenderer(expect);
  TestHudAndWorldGenScreensWithMockRenderer(expect);
  return expect.failures == 0 ? 0 : 1;
}
